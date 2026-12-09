/* Seam Pattern Desk: lay two seam edges on a desk, drag them together and
   match their notches. GTK 3 front end over the model in pattern.c. */
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <math.h>
#include <signal.h>
#include <string.h>

#include "pattern.h"
#include "store.h"

#define APP_TITLE "Seam Pattern Desk"

#define RULER_W 38.0
#define RULER_H 22.0
#define HIT_PX 9.0         /* how close a click must be to grab an edge */
#define SNAP_PX 12.0       /* notches closer than this pull together */
#define DRAG_START_PX 3.0  /* movement below this is a click, not a drag */
#define MIN_SCALE 0.4      /* px per mm */
#define MAX_SCALE 80.0
#define NOTCH_TICK_PX 20.0
#define NOTCH_DOT_PX 7.0
#define MATCH_RING_PX 13.0
#define UNDO_LIMIT 200
#define SAVE_DELAY_MS 400  /* quiet time after a move before the layout is written */

typedef enum { DRAG_NONE, DRAG_PIECE, DRAG_PAN } DragKind;

typedef struct {
    Vec off[PIECE_COUNT];
    gboolean flipped[PIECE_COUNT];
} Layout;

typedef struct {
    GtkWidget *name;
    GtkWidget *tag;
    GtkWidget *total, *before, *after;
} PiecePanel;

typedef struct {
    Pattern pat;
    gboolean loaded;
    char *path;
    char *load_error; /* why the pattern named at start-up could not be shown */

    int selected;
    int hover;

    double scale; /* px per mm */
    Vec origin;   /* desk position at the canvas's top-left corner */
    gboolean auto_fit; /* refit when the window is resized, until the user pans or zooms */
    int canvas_w, canvas_h;

    DragKind drag;
    guint drag_button;
    Vec press;
    Layout drag_layout;
    Vec drag_origin;
    gboolean drag_moved;
    gboolean drag_snapped;

    GArray *undo, *redo;

    SavedLayout saved; /* what the layout store holds for this pattern */
    guint save_timer;
    char *save_error;  /* why the last save failed, while that is still true */

    GtkWidget *window, *canvas, *hint;
    GtkWidget *btn_match, *btn_flip, *btn_reset, *btn_undo, *btn_redo;
    GtkWidget *btn_zoom_out, *btn_fit, *btn_zoom_in;
    PiecePanel panel[PIECE_COUNT];
    GtkWidget *match_status, *gap_x, *gap_y;
    GtkWidget *diff_caption, *diff_before, *diff_after, *diff_total;

    const char *cursor; /* name of the cursor currently shown over the desk */
    char *report_path;
} App;

static const double PIECE_RGB[PIECE_COUNT][3] = {
    { 0.114, 0.373, 0.651 }, /* blue */
    { 0.800, 0.318, 0.090 }, /* burnt orange */
};
static const char *PIECE_HEX[PIECE_COUNT] = { "#1d5fa6", "#cc5117" };
static const double MATCH_RGB[3] = { 0.102, 0.498, 0.271 };
static const double PAPER_RGB[3] = { 0.969, 0.957, 0.925 };

static void update_all(App *a);
static void update_hint(App *a);

/* ---- view ---------------------------------------------------------------- */

static Vec to_px(const App *a, Vec desk)
{
    return (Vec){ (desk.x - a->origin.x) * a->scale, (desk.y - a->origin.y) * a->scale };
}

static Vec to_desk(const App *a, double x, double y)
{
    return (Vec){ a->origin.x + x / a->scale, a->origin.y + y / a->scale };
}

static void fit_view(App *a)
{
    double w = gtk_widget_get_allocated_width(a->canvas);
    double h = gtk_widget_get_allocated_height(a->canvas);
    if (!a->loaded) {
        a->scale = 6.0;
        a->origin = (Vec){ -(RULER_W + 40.0) / a->scale, -(RULER_H + 40.0) / a->scale };
        return;
    }
    /* Room for the rulers and for the name labels above the edges. */
    double pad_l = RULER_W + 48.0, pad_t = RULER_H + 60.0, pad_r = 48.0, pad_b = 48.0;
    double aw = fmax(w - pad_l - pad_r, 60.0), ah = fmax(h - pad_t - pad_b, 60.0);
    Vec lo, hi;
    pattern_bounds(&a->pat, &lo, &hi);
    double bw = fmax(hi.x - lo.x, 1e-6), bh = fmax(hi.y - lo.y, 1e-6);
    a->scale = CLAMP(fmin(aw / bw, ah / bh), MIN_SCALE, MAX_SCALE);
    a->origin.x = lo.x - (pad_l + (aw - bw * a->scale) / 2.0) / a->scale;
    a->origin.y = lo.y - (pad_t + (ah - bh * a->scale) / 2.0) / a->scale;
}

static void zoom_at(App *a, double factor, double cx, double cy)
{
    double scale = CLAMP(a->scale * factor, MIN_SCALE, MAX_SCALE);
    Vec anchor = to_desk(a, cx, cy);
    a->scale = scale;
    a->origin = (Vec){ anchor.x - cx / scale, anchor.y - cy / scale };
    a->auto_fit = FALSE;
    update_all(a);
}

static void zoom_centre(App *a, double factor)
{
    zoom_at(a, factor, gtk_widget_get_allocated_width(a->canvas) / 2.0,
            gtk_widget_get_allocated_height(a->canvas) / 2.0);
}

static gboolean piece_in_view(const App *a, int i)
{
    Vec lo, hi;
    piece_bounds(&a->pat.piece[i], &lo, &hi);
    Vec a0 = to_px(a, lo), a1 = to_px(a, hi);
    return a0.x >= RULER_W && a0.y >= RULER_H &&
           a1.x <= gtk_widget_get_allocated_width(a->canvas) &&
           a1.y <= gtk_widget_get_allocated_height(a->canvas);
}

/* ---- layout history ------------------------------------------------------ */

static Layout get_layout(const App *a)
{
    Layout l;
    for (int i = 0; i < PIECE_COUNT; i++) {
        l.off[i] = a->pat.piece[i].offset;
        l.flipped[i] = a->pat.piece[i].flipped;
    }
    return l;
}

static void set_layout(App *a, Layout l)
{
    for (int i = 0; i < PIECE_COUNT; i++) {
        a->pat.piece[i].offset = l.off[i];
        a->pat.piece[i].flipped = l.flipped[i];
    }
}

static gboolean layout_equal(Layout x, Layout y)
{
    for (int i = 0; i < PIECE_COUNT; i++)
        if (x.off[i].x != y.off[i].x || x.off[i].y != y.off[i].y || x.flipped[i] != y.flipped[i])
            return FALSE;
    return TRUE;
}

/* Records `before` as an undo step if the layout has moved on from it. */
static void history_commit(App *a, Layout before)
{
    if (layout_equal(before, get_layout(a)))
        return;
    g_array_append_val(a->undo, before);
    if (a->undo->len > UNDO_LIMIT)
        g_array_remove_index(a->undo, 0);
    g_array_set_size(a->redo, 0);
}

static void history_step(App *a, GArray *from, GArray *to)
{
    if (!a->loaded || a->drag != DRAG_NONE || from->len == 0)
        return;
    Layout current = get_layout(a);
    Layout target = g_array_index(from, Layout, from->len - 1);
    g_array_set_size(from, from->len - 1);
    g_array_append_val(to, current);
    set_layout(a, target);
    update_all(a);
}

/* ---- remembering the layout ---------------------------------------------- */

static SavedLayout current_layout(const App *a)
{
    SavedLayout s;
    for (int i = 0; i < PIECE_COUNT; i++) {
        s.offset[i] = a->pat.piece[i].offset;
        s.flipped[i] = a->pat.piece[i].flipped;
    }
    s.selected = a->selected;
    return s;
}

static gboolean layout_is_saved(const App *a)
{
    SavedLayout now = current_layout(a);
    for (int i = 0; i < PIECE_COUNT; i++)
        if (now.offset[i].x != a->saved.offset[i].x || now.offset[i].y != a->saved.offset[i].y ||
            now.flipped[i] != a->saved.flipped[i])
            return FALSE;
    return now.selected == a->saved.selected;
}

/* Writes the layout out now if it has changed since it was last stored. */
static void flush_save(App *a)
{
    if (a->save_timer) {
        g_source_remove(a->save_timer);
        a->save_timer = 0;
    }
    if (!a->loaded || !a->path || layout_is_saved(a))
        return;

    GError *error = NULL;
    SavedLayout now = current_layout(a);
    if (store_save(a->path, &now, &error)) {
        g_clear_pointer(&a->save_error, g_free);
    } else {
        if (!a->save_error)
            g_printerr("seam-desk: could not save the layout: %s\n", error->message);
        g_free(a->save_error);
        a->save_error = g_strdup(error->message);
        g_clear_error(&error);
    }
    /* Either way, wait for the next move before trying again. */
    a->saved = now;
}

static gboolean on_save_timer(gpointer data)
{
    App *a = data;
    /* A drag in progress is not a position to keep yet. */
    if (a->drag == DRAG_PIECE)
        return G_SOURCE_CONTINUE;
    a->save_timer = 0;
    flush_save(a);
    update_hint(a);
    return G_SOURCE_REMOVE;
}

static void schedule_save(App *a)
{
    if (a->loaded && a->drag != DRAG_PIECE && !a->save_timer && !layout_is_saved(a))
        a->save_timer = g_timeout_add(SAVE_DELAY_MS, on_save_timer, a);
}

/* ---- actions ------------------------------------------------------------- */

static gboolean can_edit(const App *a)
{
    return a->loaded && a->drag == DRAG_NONE;
}

static void act_match(App *a)
{
    if (!can_edit(a))
        return;
    Layout before = get_layout(a);
    pattern_match_notches(&a->pat, a->selected);
    history_commit(a, before);
    update_all(a);
}

static void act_flip(App *a)
{
    if (!can_edit(a))
        return;
    Layout before = get_layout(a);
    pattern_flip(&a->pat, a->selected);
    history_commit(a, before);
    /* Turning over swings the edge to the other side of its notch; follow it
       if that takes it out of a view the user has not set up themselves. */
    if (a->auto_fit && !piece_in_view(a, a->selected))
        fit_view(a);
    update_all(a);
}

static void act_reset(App *a)
{
    if (!can_edit(a))
        return;
    Layout before = get_layout(a);
    pattern_default_layout(&a->pat);
    history_commit(a, before);
    a->auto_fit = TRUE;
    fit_view(a);
    update_all(a);
}

static void act_fit(App *a)
{
    a->auto_fit = TRUE;
    fit_view(a);
    update_all(a);
}

static void act_undo(App *a)
{
    history_step(a, a->undo, a->redo);
}

static void act_redo(App *a)
{
    history_step(a, a->redo, a->undo);
}

static void act_nudge(App *a, double dx, double dy)
{
    if (!can_edit(a))
        return;
    Layout before = get_layout(a);
    Piece *pc = &a->pat.piece[a->selected];
    pc->offset.x += dx;
    pc->offset.y += dy;
    /* Keep 0.1 mm steps from drifting into long binary fractions. */
    pc->offset.x = round(pc->offset.x * 1e6) / 1e6;
    pc->offset.y = round(pc->offset.y * 1e6) / 1e6;
    history_commit(a, before);
    update_all(a);
}

static void act_select(App *a, int piece)
{
    if (!can_edit(a) || piece == a->selected)
        return;
    a->selected = piece;
    update_all(a);
}

static void set_title(App *a)
{
    if (a->loaded && a->path) {
        char *base = g_path_get_basename(a->path);
        char *shown = g_filename_display_name(base);
        char *title = g_strdup_printf("%s \u2014 %s", shown, APP_TITLE);
        gtk_window_set_title(GTK_WINDOW(a->window), title);
        g_free(title);
        g_free(shown);
        g_free(base);
    } else {
        gtk_window_set_title(GTK_WINDOW(a->window), APP_TITLE);
    }
}

/* Replaces the desk contents with the pattern at `path`. On failure the desk
   is left as it was and *err explains why (caller frees). */
static gboolean load_pattern(App *a, const char *path, char **err)
{
    Pattern fresh;
    if (!pattern_load(path, &fresh, err))
        return FALSE;
    flush_save(a);
    if (a->loaded)
        pattern_free(&a->pat);
    a->pat = fresh;
    a->loaded = TRUE;
    g_free(a->path);
    a->path = g_strdup(path);
    g_clear_pointer(&a->load_error, g_free);
    g_clear_pointer(&a->save_error, g_free);
    a->selected = 0;
    /* Pick up where this pattern was left last time. */
    SavedLayout kept;
    if (store_load(path, &kept)) {
        for (int i = 0; i < PIECE_COUNT; i++) {
            a->pat.piece[i].offset = kept.offset[i];
            a->pat.piece[i].flipped = kept.flipped[i];
        }
        a->selected = kept.selected;
    }
    a->saved = current_layout(a);
    a->hover = -1;
    a->drag = DRAG_NONE;
    g_array_set_size(a->undo, 0);
    g_array_set_size(a->redo, 0);
    a->auto_fit = TRUE;
    fit_view(a);
    set_title(a);
    update_all(a);
    return TRUE;
}

static void act_open(App *a)
{
    if (a->drag != DRAG_NONE)
        return;
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        "Open pattern", GTK_WINDOW(a->window), GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileFilter *json = gtk_file_filter_new();
    gtk_file_filter_set_name(json, "Pattern files (*.json)");
    gtk_file_filter_add_pattern(json, "*.json");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), json);
    GtkFileFilter *any = gtk_file_filter_new();
    gtk_file_filter_set_name(any, "All files");
    gtk_file_filter_add_pattern(any, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), any);
    if (a->path) {
        char *dir = g_path_get_dirname(a->path);
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), dir);
        g_free(dir);
    }

    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        char *err = NULL;
        if (path && !load_pattern(a, path, &err)) {
            char *base = g_path_get_basename(path);
            char *shown = g_filename_display_name(base);
            GtkWidget *msg = gtk_message_dialog_new(
                GTK_WINDOW(a->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "Couldn\u2019t open \u201c%s\u201d", shown);
            gtk_message_dialog_format_secondary_text(
                GTK_MESSAGE_DIALOG(msg), "%s. The desk still shows the previous pattern.",
                err ? err : "The file could not be read");
            gtk_dialog_run(GTK_DIALOG(msg));
            gtk_widget_destroy(msg);
            g_free(shown);
            g_free(base);
        }
        free(err);
        g_free(path);
    }
    g_object_unref(dlg);
    gtk_widget_grab_focus(a->canvas);
}

/* ---- side panel and status ----------------------------------------------- */

static void set_mm(GtkWidget *label, double mm)
{
    char buf[48];
    /* Avoid printing "-0.0". */
    if (fabs(mm) < 0.05)
        mm = 0.0;
    g_snprintf(buf, sizeof buf, "%.1f mm", mm);
    gtk_label_set_text(GTK_LABEL(label), buf);
}

static void set_diff(GtkWidget *label, double mm)
{
    char buf[64];
    if (fabs(mm) < 0.05)
        g_snprintf(buf, sizeof buf, "same length");
    else
        g_snprintf(buf, sizeof buf, "%.1f mm %s", fabs(mm), mm > 0 ? "longer" : "shorter");
    gtk_label_set_text(GTK_LABEL(label), buf);
}

static void set_class(GtkWidget *w, const char *name, gboolean on)
{
    GtkStyleContext *sc = gtk_widget_get_style_context(w);
    if (on)
        gtk_style_context_add_class(sc, name);
    else
        gtk_style_context_remove_class(sc, name);
}

static void update_panel(App *a)
{
    static const char *const blank = "\u2013";
    gboolean matched = a->loaded && pattern_matched(&a->pat);

    for (int i = 0; i < PIECE_COUNT; i++) {
        PiecePanel *pp = &a->panel[i];
        if (!a->loaded) {
            char *markup = g_strdup_printf("<span foreground=\"%s\">\u25CF</span>  Edge %d",
                                           PIECE_HEX[i], i + 1);
            gtk_label_set_markup(GTK_LABEL(pp->name), markup);
            g_free(markup);
            gtk_label_set_text(GTK_LABEL(pp->tag), "");
            gtk_label_set_text(GTK_LABEL(pp->total), blank);
            gtk_label_set_text(GTK_LABEL(pp->before), blank);
            gtk_label_set_text(GTK_LABEL(pp->after), blank);
            continue;
        }
        const Piece *pc = &a->pat.piece[i];
        char *markup = g_markup_printf_escaped("<span foreground=\"%s\">\u25CF</span>  %s",
                                               PIECE_HEX[i], pc->name);
        gtk_label_set_markup(GTK_LABEL(pp->name), markup);
        gtk_widget_set_tooltip_text(pp->name, pc->name);
        g_free(markup);
        gtk_label_set_text(GTK_LABEL(pp->tag),
                           i == a->selected ? (pc->flipped ? "turned over \u00b7 selected" : "selected")
                                            : (pc->flipped ? "turned over" : ""));
        set_mm(pp->total, pc->len_total);
        set_mm(pp->before, pc->len_before);
        set_mm(pp->after, pc->len_after);
    }

    set_class(a->match_status, "match-ok", matched);
    if (!a->loaded) {
        gtk_label_set_text(GTK_LABEL(a->match_status), "No pattern on the desk");
        gtk_label_set_text(GTK_LABEL(a->gap_x), blank);
        gtk_label_set_text(GTK_LABEL(a->gap_y), blank);
        gtk_label_set_text(GTK_LABEL(a->diff_caption), "");
        gtk_label_set_text(GTK_LABEL(a->diff_before), blank);
        gtk_label_set_text(GTK_LABEL(a->diff_after), blank);
        gtk_label_set_text(GTK_LABEL(a->diff_total), blank);
        return;
    }

    Vec d = pattern_notch_delta(&a->pat);
    if (matched) {
        gtk_label_set_text(GTK_LABEL(a->match_status), "\u2713 Notches matched");
    } else {
        char buf[64];
        g_snprintf(buf, sizeof buf, "Notches %.1f mm apart", pattern_notch_gap(&a->pat));
        gtk_label_set_text(GTK_LABEL(a->match_status), buf);
    }
    set_mm(a->gap_x, fabs(d.x));
    set_mm(a->gap_y, fabs(d.y));

    const Piece *p0 = &a->pat.piece[0], *p1 = &a->pat.piece[1];
    char *caption = g_strdup_printf("%s compared with %s", p1->name, p0->name);
    gtk_label_set_text(GTK_LABEL(a->diff_caption), caption);
    g_free(caption);
    set_diff(a->diff_before, p1->len_before - p0->len_before);
    set_diff(a->diff_after, p1->len_after - p0->len_after);
    set_diff(a->diff_total, p1->len_total - p0->len_total);
}

static void update_hint(App *a)
{
    const char *text;
    char *problem = NULL;
    if (!a->loaded)
        text = "Open a pattern file to lay its two edges on the desk.";
    else if (a->save_error && a->drag == DRAG_NONE)
        text = problem = g_strdup_printf(
            "This layout could not be saved, so reopening will not restore it: %s", a->save_error);
    else if (a->drag == DRAG_PIECE && a->drag_snapped)
        text = "Notches matched \u2014 release to leave the edge here.";
    else if (a->drag == DRAG_PIECE)
        text = "Bring the notches together and they snap. Hold Ctrl to place freely, Esc to cancel.";
    else if (pattern_matched(&a->pat))
        text = "Notches matched. Compare the seam lengths on each side of the notch in the panel.";
    else
        text = "Drag an edge towards the other; the notches snap together when they meet. "
               "Arrow keys nudge 1 mm (Shift: 0.1 mm).";
    gtk_label_set_text(GTK_LABEL(a->hint), text);
    gtk_widget_set_tooltip_text(a->hint, text);
    g_free(problem);
}

static void write_report(App *a)
{
    if (!a->report_path)
        return;
    GString *s = g_string_new(NULL);
    char num[G_ASCII_DTOSTR_BUF_SIZE];
    int cx = 0, cy = 0, ox = 0, oy = 0;
    gtk_widget_translate_coordinates(a->canvas, a->window, 0, 0, &cx, &cy);
    if (gtk_widget_get_window(a->window))
        gdk_window_get_origin(gtk_widget_get_window(a->window), &ox, &oy);

    g_string_append_printf(s, "loaded=%d\n", a->loaded);
    g_string_append_printf(s, "canvas=%d,%d,%d,%d\n", ox + cx, oy + cy,
                           gtk_widget_get_allocated_width(a->canvas),
                           gtk_widget_get_allocated_height(a->canvas));
    g_string_append_printf(s, "scale=%s\n", g_ascii_formatd(num, sizeof num, "%.4f", a->scale));
    g_string_append_printf(s, "undo=%u\nredo=%u\n", a->undo->len, a->redo->len);
    if (a->loaded) {
        g_string_append_printf(s, "selected=%d\n", a->selected);
        g_string_append_printf(s, "dragging=%d\n", a->drag == DRAG_PIECE);
        g_string_append_printf(s, "matched=%d\n", pattern_matched(&a->pat));
        g_string_append_printf(
            s, "notch_gap=%s\n",
            g_ascii_formatd(num, sizeof num, "%.3f", pattern_notch_gap(&a->pat)));
        for (int i = 0; i < PIECE_COUNT; i++) {
            const Piece *pc = &a->pat.piece[i];
            Vec n = to_px(a, piece_notch(pc));
            g_string_append_printf(s, "piece%d.offset=%s", i,
                                   g_ascii_formatd(num, sizeof num, "%.3f", pc->offset.x));
            g_string_append_printf(s, ",%s\n",
                                   g_ascii_formatd(num, sizeof num, "%.3f", pc->offset.y));
            g_string_append_printf(s, "piece%d.notch_screen=%d,%d\n", i,
                                   ox + cx + (int)lround(n.x), oy + cy + (int)lround(n.y));
            Vec first = to_px(a, piece_point(pc, 0)), last = to_px(a, piece_point(pc, pc->n - 1));
            g_string_append_printf(s, "piece%d.flipped=%d\n", i, pc->flipped);
            g_string_append_printf(s, "piece%d.ends_screen=%d,%d,%d,%d\n", i,
                                   ox + cx + (int)lround(first.x), oy + cy + (int)lround(first.y),
                                   ox + cx + (int)lround(last.x), oy + cy + (int)lround(last.y));
        }
    }
    g_file_set_contents_full(a->report_path, s->str, (gssize)s->len,
                             G_FILE_SET_CONTENTS_CONSISTENT, 0644, NULL);
    g_string_free(s, TRUE);
}

static void update_all(App *a)
{
    gboolean idle = a->loaded && a->drag == DRAG_NONE;
    gtk_widget_set_sensitive(a->btn_match, idle && !pattern_matched(&a->pat));
    gtk_widget_set_sensitive(a->btn_flip, idle);
    gtk_widget_set_sensitive(a->btn_reset, idle);
    gtk_widget_set_sensitive(a->btn_undo, idle && a->undo->len > 0);
    gtk_widget_set_sensitive(a->btn_redo, idle && a->redo->len > 0);
    gtk_widget_set_sensitive(a->btn_fit, a->loaded);
    gtk_widget_set_sensitive(a->btn_zoom_out, a->loaded && a->scale > MIN_SCALE);
    gtk_widget_set_sensitive(a->btn_zoom_in, a->loaded && a->scale < MAX_SCALE);
    update_panel(a);
    update_hint(a);
    gtk_widget_queue_draw(a->canvas);
    write_report(a);
    schedule_save(a);
}

/* ---- drawing ------------------------------------------------------------- */

static void set_rgb(cairo_t *cr, const double *rgb, double alpha)
{
    cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha);
}

static PangoLayout *text_layout(App *a, const char *text, double size_factor, gboolean bold)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(a->canvas, text);
    PangoContext *ctx = gtk_widget_get_pango_context(a->canvas);
    PangoFontDescription *fd = pango_font_description_copy(pango_context_get_font_description(ctx));
    int size = pango_font_description_get_size(fd);
    if (size > 0) {
        if (pango_font_description_get_size_is_absolute(fd))
            pango_font_description_set_absolute_size(fd, size * size_factor);
        else
            pango_font_description_set_size(fd, (int)(size * size_factor));
    }
    if (bold)
        pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    return layout;
}

/* Draws the layout with its top-left corner at (x, y) and leaves no stray
   current point behind for the next shape to connect to. */
static void show_text(cairo_t *cr, PangoLayout *layout, double x, double y)
{
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
    cairo_new_path(cr);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* Grid spacing in mm: `minor` lines at least 7 px apart, `major` at least 48. */
static void grid_steps(double scale, double *minor, double *major)
{
    static const double steps[] = { 1, 5, 10, 50, 100, 500, 1000, 5000, 10000 };
    int n = G_N_ELEMENTS(steps), i = 0, j;
    while (i < n - 2 && steps[i] * scale < 7.0)
        i++;
    j = i + 1;
    while (j < n - 1 && steps[j] * scale < 48.0)
        j++;
    *minor = steps[i];
    *major = steps[j];
}

static void draw_grid(App *a, cairo_t *cr, double w, double h)
{
    double minor, major;
    grid_steps(a->scale, &minor, &major);
    Vec lo = to_desk(a, 0, 0), hi = to_desk(a, w, h);

    cairo_set_line_width(cr, 1.0);
    for (int pass = 0; pass < 2; pass++) {
        double step = pass ? major : minor;
        cairo_set_source_rgba(cr, 0.24, 0.31, 0.43, pass ? 0.17 : 0.07);
        for (double k = ceil(lo.x / step); k * step <= hi.x; k++) {
            double x = floor((k * step - a->origin.x) * a->scale) + 0.5;
            cairo_move_to(cr, x, 0);
            cairo_line_to(cr, x, h);
        }
        for (double k = ceil(lo.y / step); k * step <= hi.y; k++) {
            double y = floor((k * step - a->origin.y) * a->scale) + 0.5;
            cairo_move_to(cr, 0, y);
            cairo_line_to(cr, w, y);
        }
        cairo_stroke(cr);
    }
}

static void draw_rulers(App *a, cairo_t *cr, double w, double h)
{
    double minor, major;
    grid_steps(a->scale, &minor, &major);
    Vec lo = to_desk(a, 0, 0), hi = to_desk(a, w, h);

    cairo_set_source_rgb(cr, 0.918, 0.902, 0.855);
    cairo_rectangle(cr, 0, 0, w, RULER_H);
    cairo_rectangle(cr, 0, RULER_H, RULER_W, h - RULER_H);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, 0.47, 0.45, 0.40);

    /* Top ruler */
    cairo_save(cr);
    cairo_rectangle(cr, RULER_W, 0, w - RULER_W, RULER_H);
    cairo_clip(cr);
    for (double k = ceil(lo.x / minor); k * minor <= hi.x; k++) {
        double x = floor((k * minor - a->origin.x) * a->scale) + 0.5;
        cairo_move_to(cr, x, RULER_H - 3);
        cairo_line_to(cr, x, RULER_H);
    }
    for (double k = ceil(lo.x / major); k * major <= hi.x; k++) {
        double x = floor((k * major - a->origin.x) * a->scale) + 0.5;
        cairo_move_to(cr, x, RULER_H - 8);
        cairo_line_to(cr, x, RULER_H);
    }
    cairo_stroke(cr);
    for (double k = floor(lo.x / major); k * major <= hi.x; k++) {
        char buf[32];
        g_snprintf(buf, sizeof buf, "%g", k * major == 0 ? 0.0 : k * major);
        double x = floor((k * major - a->origin.x) * a->scale);
        /* A label cut off by the corner would read as a different number. */
        if (x < RULER_W)
            continue;
        PangoLayout *pl = text_layout(a, buf, 0.78, FALSE);
        show_text(cr, pl, x + 4, 1);
        g_object_unref(pl);
    }
    cairo_restore(cr);

    /* Left ruler */
    cairo_save(cr);
    cairo_rectangle(cr, 0, RULER_H, RULER_W, h - RULER_H);
    cairo_clip(cr);
    for (double k = ceil(lo.y / minor); k * minor <= hi.y; k++) {
        double y = floor((k * minor - a->origin.y) * a->scale) + 0.5;
        cairo_move_to(cr, RULER_W - 3, y);
        cairo_line_to(cr, RULER_W, y);
    }
    for (double k = ceil(lo.y / major); k * major <= hi.y; k++) {
        double y = floor((k * major - a->origin.y) * a->scale) + 0.5;
        cairo_move_to(cr, RULER_W - 8, y);
        cairo_line_to(cr, RULER_W, y);
    }
    cairo_stroke(cr);
    for (double k = floor(lo.y / major); k * major <= hi.y; k++) {
        char buf[32];
        int tw, th;
        double y = floor((k * major - a->origin.y) * a->scale);
        if (y < RULER_H)
            continue;
        g_snprintf(buf, sizeof buf, "%g", k * major == 0 ? 0.0 : k * major);
        PangoLayout *pl = text_layout(a, buf, 0.78, FALSE);
        pango_layout_get_pixel_size(pl, &tw, &th);
        show_text(cr, pl, RULER_W - 10 - tw, y + 2);
        g_object_unref(pl);
    }
    cairo_restore(cr);

    /* Corner and inner borders */
    cairo_set_source_rgb(cr, 0.918, 0.902, 0.855);
    cairo_rectangle(cr, 0, 0, RULER_W, RULER_H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.47, 0.45, 0.40);
    PangoLayout *pl = text_layout(a, "mm", 0.78, FALSE);
    int tw, th;
    pango_layout_get_pixel_size(pl, &tw, &th);
    show_text(cr, pl, (RULER_W - tw) / 2.0, (RULER_H - th) / 2.0);
    g_object_unref(pl);

    cairo_set_source_rgba(cr, 0.47, 0.45, 0.40, 0.55);
    cairo_move_to(cr, 0, RULER_H + 0.5);
    cairo_line_to(cr, w, RULER_H + 0.5);
    cairo_move_to(cr, RULER_W + 0.5, 0);
    cairo_line_to(cr, RULER_W + 0.5, h);
    cairo_stroke(cr);
}

static void draw_edge(App *a, cairo_t *cr, int i)
{
    const Piece *pc = &a->pat.piece[i];
    const double *rgb = PIECE_RGB[i];
    gboolean selected = i == a->selected, hover = i == a->hover;

    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(cr);
    for (int k = 0; k < pc->n; k++) {
        Vec p = to_px(a, piece_point(pc, k));
        if (k)
            cairo_line_to(cr, p.x, p.y);
        else
            cairo_move_to(cr, p.x, p.y);
    }
    if (selected || hover) {
        set_rgb(cr, rgb, (selected ? 0.17 : 0.0) + (hover ? 0.11 : 0.0));
        cairo_set_line_width(cr, 12.0);
        cairo_stroke_preserve(cr);
    }
    set_rgb(cr, rgb, 1.0);
    cairo_set_line_width(cr, selected ? 3.0 : 2.4);
    cairo_stroke(cr);

    /* Short bars across both ends so the seam ends can be compared. */
    cairo_set_line_width(cr, 2.0);
    for (int end = 0; end < 2; end++) {
        Vec p = to_px(a, piece_point(pc, end ? pc->n - 1 : 0));
        Vec t = piece_end_direction(pc, end);
        cairo_move_to(cr, p.x + t.y * 6.0, p.y - t.x * 6.0);
        cairo_line_to(cr, p.x - t.y * 6.0, p.y + t.x * 6.0);
    }
    cairo_stroke(cr);
}

/* Notch mark: half a dot and a tick square to the edge. The two pieces' marks
   lie on opposite sides of the edge, so when the notches meet the halves make
   one two-coloured dot and the ticks one straight line, and neither mark can
   hide the other. Drawn after both edges so no line covers them either. */
static void draw_notch(App *a, cairo_t *cr, int i)
{
    const Piece *pc = &a->pat.piece[i];
    const double *rgb = PIECE_RGB[i];
    Vec np = to_px(a, piece_notch(pc));
    Vec tick = pattern_notch_tick(&a->pat, i);
    double dx = tick.x, dy = tick.y;
    double facing = atan2(dy, dx);

    /* Where the two dots overlap, split the circle evenly between them, so
       neither covers the other however the two edges cross. */
    Vec op = to_px(a, piece_notch(&a->pat.piece[1 - i]));
    if (hypot(op.x - np.x, op.y - np.y) < 2 * NOTCH_DOT_PX) {
        Vec other = pattern_notch_tick(&a->pat, 1 - i);
        facing = atan2(dy - other.y, dx - other.x);
    }

    /* A paper-coloured edging keeps the tick clear of whatever it crosses. */
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    set_rgb(cr, PAPER_RGB, 0.9);
    cairo_set_line_width(cr, 5.6);
    cairo_move_to(cr, np.x + dx * NOTCH_DOT_PX, np.y + dy * NOTCH_DOT_PX);
    cairo_line_to(cr, np.x + dx * NOTCH_TICK_PX, np.y + dy * NOTCH_TICK_PX);
    cairo_stroke(cr);

    cairo_arc(cr, np.x, np.y, NOTCH_DOT_PX, facing - G_PI / 2, facing + G_PI / 2);
    cairo_close_path(cr);
    set_rgb(cr, rgb, 1.0);
    cairo_fill(cr);
    cairo_arc(cr, np.x, np.y, NOTCH_DOT_PX, facing - G_PI / 2, facing + G_PI / 2);
    set_rgb(cr, PAPER_RGB, 1.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_width(cr, 1.4);
    cairo_stroke(cr);

    set_rgb(cr, rgb, 1.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 2.8);
    cairo_move_to(cr, np.x + dx * (NOTCH_DOT_PX - 1.0), np.y + dy * (NOTCH_DOT_PX - 1.0));
    cairo_line_to(cr, np.x + dx * NOTCH_TICK_PX, np.y + dy * NOTCH_TICK_PX);
    cairo_stroke(cr);
}

static void draw_names(App *a, cairo_t *cr)
{
    GdkRectangle first = { 0, 0, 0, 0 };
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &a->pat.piece[i];
        char *label = pc->flipped ? g_strdup_printf("%s (turned over)", pc->name) : g_strdup(pc->name);
        PangoLayout *pl = text_layout(a, label, 1.0, i == a->selected);
        g_free(label);
        int tw, th;
        pango_layout_set_width(pl, 260 * PANGO_SCALE);
        pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
        pango_layout_get_pixel_size(pl, &tw, &th);

        Vec p = to_px(a, piece_point(pc, 0));
        GdkRectangle r = { (int)p.x - 2, (int)(p.y - th - 14), tw + 4, th };
        if (i == 0) {
            first = r;
        } else if (gdk_rectangle_intersect(&first, &r, NULL)) {
            /* The edges overlap: name this one at its far end instead. */
            Vec q = to_px(a, piece_point(pc, pc->n - 1));
            r.x = (int)q.x - 2;
            r.y = (int)q.y + 14;
        }
        set_rgb(cr, PAPER_RGB, 0.85);
        rounded_rect(cr, r.x - 4, r.y - 1, r.width + 8, r.height + 2, 4);
        cairo_fill(cr);
        set_rgb(cr, PIECE_RGB[i], 1.0);
        show_text(cr, pl, r.x + 2, r.y);
        g_object_unref(pl);
    }
}

/* Dashed line between the notches with the distance still to close. */
static void draw_gap(App *a, cairo_t *cr)
{
    static const double dash[] = { 5.0, 4.0 };
    Vec p0 = to_px(a, piece_notch(&a->pat.piece[0]));
    Vec p1 = to_px(a, piece_notch(&a->pat.piece[1]));
    double len = hypot(p1.x - p0.x, p1.y - p0.y);

    cairo_save(cr);
    cairo_set_dash(cr, dash, 2, 0);
    cairo_set_line_width(cr, 1.3);
    cairo_set_source_rgba(cr, 0.25, 0.25, 0.25, 0.75);
    cairo_move_to(cr, p0.x, p0.y);
    cairo_line_to(cr, p1.x, p1.y);
    cairo_stroke(cr);
    cairo_restore(cr);

    if (len < 90.0)
        return;
    char buf[48];
    g_snprintf(buf, sizeof buf, "%.1f mm", pattern_notch_gap(&a->pat));
    PangoLayout *pl = text_layout(a, buf, 0.9, FALSE);
    int tw, th;
    pango_layout_get_pixel_size(pl, &tw, &th);
    double cx = (p0.x + p1.x) / 2.0, cy = (p0.y + p1.y) / 2.0;
    set_rgb(cr, PAPER_RGB, 0.95);
    rounded_rect(cr, cx - tw / 2.0 - 6, cy - th / 2.0 - 2, tw + 12, th + 4, (th + 4) / 2.0);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.25, 0.25, 0.25, 0.35);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.2, 0.2, 0.2);
    show_text(cr, pl, cx - tw / 2.0, cy - th / 2.0);
    g_object_unref(pl);
}

/* Ring round the matched notches; goes underneath the notch marks. */
static void draw_match_ring(App *a, cairo_t *cr)
{
    Vec p = to_px(a, piece_notch(&a->pat.piece[1]));
    set_rgb(cr, MATCH_RGB, 1.0);
    cairo_set_line_width(cr, 2.6);
    cairo_new_path(cr);
    cairo_arc(cr, p.x, p.y, MATCH_RING_PX, 0, 2 * G_PI);
    cairo_stroke(cr);
}

/* Badge beyond the second piece's tick, on whichever side that points. */
static void draw_match_badge(App *a, cairo_t *cr)
{
    Vec p = to_px(a, piece_notch(&a->pat.piece[1]));
    Vec tick = pattern_notch_tick(&a->pat, 1);
    Vec n = { -tick.x, -tick.y };

    set_rgb(cr, MATCH_RGB, 1.0);
    PangoLayout *pl = text_layout(a, "\u2713 Notches matched", 0.9, TRUE);
    int tw, th;
    pango_layout_get_pixel_size(pl, &tw, &th);
    double reach = NOTCH_TICK_PX + 12.0;
    double ax = p.x - n.x * reach, ay = p.y - n.y * reach;
    double bw = tw + 16, bh = th + 6;
    double bx = -n.x >= 0 ? ax : ax - bw;
    double by = ay - bh / 2.0 + (-n.y) * bh / 2.0;
    rounded_rect(cr, bx, by, bw, bh, bh / 2.0);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    show_text(cr, pl, bx + 8, by + 3);
    g_object_unref(pl);
}

static void draw_empty(App *a, cairo_t *cr, double w, double h)
{
    const char *head = a->load_error ? "Couldn\u2019t open the pattern" : "No pattern on the desk";
    const char *body = a->load_error ? a->load_error
                                     : "Open a pattern file with two edges to lay them out.";
    double cx = RULER_W + (w - RULER_W) / 2.0, cy = RULER_H + (h - RULER_H) / 2.0;
    int tw, th, bw, bh;

    PangoLayout *pl = text_layout(a, head, 1.3, TRUE);
    pango_layout_get_pixel_size(pl, &tw, &th);
    PangoLayout *pb = text_layout(a, body, 1.0, FALSE);
    pango_layout_set_width(pb, (int)fmax(w - RULER_W - 80, 120) * PANGO_SCALE);
    pango_layout_set_alignment(pb, PANGO_ALIGN_CENTER);
    pango_layout_set_wrap(pb, PANGO_WRAP_WORD_CHAR);
    pango_layout_get_pixel_size(pb, &bw, &bh);

    cairo_set_source_rgb(cr, 0.25, 0.24, 0.22);
    show_text(cr, pl, cx - tw / 2.0, cy - (th + 8 + bh) / 2.0);
    cairo_set_source_rgb(cr, 0.40, 0.38, 0.35);
    show_text(cr, pb, cx - fmax(w - RULER_W - 80, 120) / 2.0, cy - (th + 8 + bh) / 2.0 + th + 8);
    g_object_unref(pl);
    g_object_unref(pb);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    App *a = data;
    double w = gtk_widget_get_allocated_width(widget);
    double h = gtk_widget_get_allocated_height(widget);

    set_rgb(cr, PAPER_RGB, 1.0);
    cairo_paint(cr);
    draw_grid(a, cr, w, h);

    if (a->loaded) {
        gboolean matched = pattern_matched(&a->pat);
        if (!matched)
            draw_gap(a, cr);
        /* Selected piece last so it stays on top where the edges overlap. */
        draw_edge(a, cr, 1 - a->selected);
        draw_edge(a, cr, a->selected);
        draw_names(a, cr);
        /* Both notch marks go above everything else on the desk, so the edge
           lying on top never hides the other edge's notch. */
        if (matched)
            draw_match_ring(a, cr);
        draw_notch(a, cr, 1 - a->selected);
        draw_notch(a, cr, a->selected);
        if (matched)
            draw_match_badge(a, cr);
    } else {
        draw_empty(a, cr, w, h);
    }
    draw_rulers(a, cr, w, h);
    return FALSE;
}

/* ---- pointer and keyboard ------------------------------------------------ */

/* Which edge is under the pointer, or -1. Where the edges lie on top of each
   other the selected one wins, so it can be pulled away again. */
static int pick(const App *a, double x, double y)
{
    if (!a->loaded || x < RULER_W || y < RULER_H)
        return -1;
    Vec desk = to_desk(a, x, y);
    double d[PIECE_COUNT];
    for (int i = 0; i < PIECE_COUNT; i++)
        d[i] = piece_distance(&a->pat.piece[i], desk) * a->scale;
    gboolean in0 = d[0] <= HIT_PX, in1 = d[1] <= HIT_PX;
    if (in0 && in1)
        return fabs(d[0] - d[1]) < 3.0 ? a->selected : (d[0] < d[1] ? 0 : 1);
    return in0 ? 0 : in1 ? 1 : -1;
}

static void set_cursor(App *a, const char *name)
{
    GdkWindow *win = gtk_widget_get_window(a->canvas);
    if (!win || name == a->cursor)
        return;
    a->cursor = name;
    GdkCursor *cursor = name ? gdk_cursor_new_from_name(gdk_window_get_display(win), name) : NULL;
    gdk_window_set_cursor(win, cursor);
    g_clear_object(&cursor);
}

static void update_hover(App *a, double x, double y)
{
    int hit = pick(a, x, y);
    set_cursor(a, hit >= 0 ? "grab" : NULL);
    if (hit != a->hover) {
        a->hover = hit;
        gtk_widget_queue_draw(a->canvas);
    }
}

static void end_drag(App *a, gboolean keep, double x, double y);

static gboolean on_press(GtkWidget *widget, GdkEventButton *e, gpointer data)
{
    App *a = data;
    gtk_widget_grab_focus(widget);
    if (e->type != GDK_BUTTON_PRESS || !a->loaded)
        return TRUE;
    if (a->drag != DRAG_NONE) {
        if (e->button != a->drag_button)
            return TRUE;
        /* The same button going down again means its release never arrived. */
        end_drag(a, TRUE, e->x, e->y);
    }

    int hit = e->button == GDK_BUTTON_PRIMARY ? pick(a, e->x, e->y) : -1;
    if (hit >= 0) {
        a->selected = hit;
        a->hover = hit;
        a->drag = DRAG_PIECE;
        a->drag_layout = get_layout(a);
        set_cursor(a, "grabbing");
    } else if (e->button == GDK_BUTTON_PRIMARY || e->button == GDK_BUTTON_MIDDLE) {
        a->drag = DRAG_PAN;
        a->drag_origin = a->origin;
        set_cursor(a, "all-scroll");
    } else {
        return TRUE;
    }
    a->drag_button = e->button;
    a->press = (Vec){ e->x, e->y };
    a->drag_moved = FALSE;
    a->drag_snapped = FALSE;
    update_all(a);
    return TRUE;
}

static gboolean on_motion(GtkWidget *widget, GdkEventMotion *e, gpointer data)
{
    App *a = data;
    (void)widget;
    if (a->drag == DRAG_NONE) {
        update_hover(a, e->x, e->y);
        return TRUE;
    }

    double dx = e->x - a->press.x, dy = e->y - a->press.y;
    if (!a->drag_moved && hypot(dx, dy) < DRAG_START_PX)
        return TRUE;
    a->drag_moved = TRUE;

    if (a->drag == DRAG_PAN) {
        a->origin = (Vec){ a->drag_origin.x - dx / a->scale, a->drag_origin.y - dy / a->scale };
        a->auto_fit = FALSE;
    } else {
        Vec start = a->drag_layout.off[a->selected];
        Vec want = { start.x + dx / a->scale, start.y + dy / a->scale };
        bool snapped = false;
        if (!(e->state & GDK_CONTROL_MASK))
            want = pattern_snap(&a->pat, a->selected, want, SNAP_PX / a->scale, &snapped);
        a->pat.piece[a->selected].offset = want;
        a->drag_snapped = snapped;
    }
    update_all(a);
    return TRUE;
}

static void end_drag(App *a, gboolean keep, double x, double y)
{
    if (a->drag == DRAG_PIECE) {
        if (keep)
            history_commit(a, a->drag_layout);
        else
            set_layout(a, a->drag_layout);
    } else if (a->drag == DRAG_PAN && !keep) {
        a->origin = a->drag_origin;
    }
    a->drag = DRAG_NONE;
    a->drag_snapped = FALSE;
    a->hover = -1;
    update_hover(a, x, y);
    update_all(a);
}

static gboolean on_release(GtkWidget *widget, GdkEventButton *e, gpointer data)
{
    App *a = data;
    (void)widget;
    if (a->drag != DRAG_NONE && e->button == a->drag_button)
        end_drag(a, TRUE, e->x, e->y);
    return TRUE;
}

static gboolean on_grab_broken(GtkWidget *widget, GdkEventGrabBroken *e, gpointer data)
{
    App *a = data;
    (void)widget;
    (void)e;
    if (a->drag != DRAG_NONE)
        end_drag(a, TRUE, -1, -1);
    return FALSE;
}

static gboolean on_leave(GtkWidget *widget, GdkEventCrossing *e, gpointer data)
{
    App *a = data;
    (void)widget;
    (void)e;
    if (a->drag == DRAG_NONE && a->hover != -1) {
        a->hover = -1;
        gtk_widget_queue_draw(a->canvas);
    }
    return FALSE;
}

static gboolean on_scroll(GtkWidget *widget, GdkEventScroll *e, gpointer data)
{
    App *a = data;
    (void)widget;
    if (!a->loaded || a->drag != DRAG_NONE)
        return TRUE;
    double dx = 0, dy = 0;
    if (e->direction == GDK_SCROLL_UP)
        dy = -1;
    else if (e->direction == GDK_SCROLL_DOWN)
        dy = 1;
    else if (e->direction == GDK_SCROLL_SMOOTH)
        gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy);
    if (dy != 0)
        zoom_at(a, exp(-CLAMP(dy, -4.0, 4.0) * 0.16), e->x, e->y);
    return TRUE;
}

static void on_size_allocate(GtkWidget *widget, GdkRectangle *alloc, gpointer data)
{
    App *a = data;
    (void)widget;
    /* Labels changing in the panel re-run allocation too; only a real change
       of size may move the view, or an edge would slide while being dragged. */
    if (alloc->width == a->canvas_w && alloc->height == a->canvas_h)
        return;
    a->canvas_w = alloc->width;
    a->canvas_h = alloc->height;
    if (a->auto_fit && a->drag == DRAG_NONE)
        fit_view(a);
    write_report(a);
}

/* The report carries screen positions, which change when the window moves. */
static gboolean on_window_placed(GtkWidget *widget, GdkEvent *e, gpointer data)
{
    (void)widget;
    (void)e;
    write_report(data);
    return FALSE;
}

static gboolean on_key(GtkWidget *widget, GdkEventKey *e, gpointer data)
{
    App *a = data;
    guint mods = e->state & gtk_accelerator_get_default_mod_mask();
    gboolean ctrl = mods == GDK_CONTROL_MASK;
    gboolean ctrl_shift = mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK);
    gboolean plain = mods == 0, shift = mods == GDK_SHIFT_MASK;
    guint key = gdk_keyval_to_lower(e->keyval);

    if (ctrl && key == GDK_KEY_o) {
        act_open(a);
        return TRUE;
    }
    if (ctrl && (key == GDK_KEY_q || key == GDK_KEY_w)) {
        gtk_widget_destroy(a->window);
        return TRUE;
    }
    if (ctrl && key == GDK_KEY_z) {
        act_undo(a);
        return TRUE;
    }
    if ((ctrl_shift && key == GDK_KEY_z) || (ctrl && key == GDK_KEY_y)) {
        act_redo(a);
        return TRUE;
    }

    /* The remaining keys belong to the desk, not to a focused button. */
    if (gtk_window_get_focus(GTK_WINDOW(widget)) != a->canvas)
        return FALSE;

    if (key == GDK_KEY_Escape && a->drag != DRAG_NONE) {
        end_drag(a, FALSE, -1, -1);
        return TRUE;
    }
    if (plain || shift) {
        double step = shift ? 0.1 : 1.0;
        switch (key) {
        case GDK_KEY_Left:
        case GDK_KEY_KP_Left:
            act_nudge(a, -step, 0);
            return TRUE;
        case GDK_KEY_Right:
        case GDK_KEY_KP_Right:
            act_nudge(a, step, 0);
            return TRUE;
        case GDK_KEY_Up:
        case GDK_KEY_KP_Up:
            act_nudge(a, 0, -step);
            return TRUE;
        case GDK_KEY_Down:
        case GDK_KEY_KP_Down:
            act_nudge(a, 0, step);
            return TRUE;
        case GDK_KEY_plus:
        case GDK_KEY_equal:
        case GDK_KEY_KP_Add:
            if (a->loaded && a->drag == DRAG_NONE)
                zoom_centre(a, 1.25);
            return TRUE;
        case GDK_KEY_minus:
        case GDK_KEY_KP_Subtract:
            if (a->loaded && a->drag == DRAG_NONE)
                zoom_centre(a, 1 / 1.25);
            return TRUE;
        }
    }
    if (plain) {
        switch (key) {
        case GDK_KEY_1:
        case GDK_KEY_KP_1:
            act_select(a, 0);
            return TRUE;
        case GDK_KEY_2:
        case GDK_KEY_KP_2:
            act_select(a, 1);
            return TRUE;
        case GDK_KEY_m:
            act_match(a);
            return TRUE;
        case GDK_KEY_h:
            act_flip(a);
            return TRUE;
        case GDK_KEY_r:
            act_reset(a);
            return TRUE;
        case GDK_KEY_f:
        case GDK_KEY_0:
        case GDK_KEY_KP_0:
            if (a->loaded && a->drag == DRAG_NONE)
                act_fit(a);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---- window -------------------------------------------------------------- */

static void on_match_clicked(GtkButton *b, gpointer data) { (void)b; act_match(data); }
static void on_flip_clicked(GtkButton *b, gpointer data) { (void)b; act_flip(data); }
static void on_reset_clicked(GtkButton *b, gpointer data) { (void)b; act_reset(data); }
static void on_undo_clicked(GtkButton *b, gpointer data) { (void)b; act_undo(data); }
static void on_redo_clicked(GtkButton *b, gpointer data) { (void)b; act_redo(data); }
static void on_open_clicked(GtkButton *b, gpointer data) { (void)b; act_open(data); }
static void on_fit_clicked(GtkButton *b, gpointer data) { (void)b; act_fit(data); }
static void on_zoom_in_clicked(GtkButton *b, gpointer data) { (void)b; zoom_centre(data, 1.25); }
static void on_zoom_out_clicked(GtkButton *b, gpointer data) { (void)b; zoom_centre(data, 1 / 1.25); }

static void on_destroy(GtkWidget *widget, gpointer data)
{
    (void)widget;
    flush_save(data);
    gtk_main_quit();
}

/* Being asked to stop from outside closes the desk the normal way, so the
   layout is still saved. */
static gboolean on_stop_signal(gpointer data)
{
    App *a = data;
    gtk_widget_destroy(a->window);
    return G_SOURCE_REMOVE;
}

static GtkWidget *tool_button(App *a, GtkWidget *bar, const char *label, const char *tooltip,
                              GCallback cb)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_set_tooltip_text(b, tooltip);
    /* Clicking a button must not take the arrow keys away from the desk. */
    gtk_widget_set_focus_on_click(b, FALSE);
    g_signal_connect(b, "clicked", cb, a);
    gtk_box_pack_start(GTK_BOX(bar), b, FALSE, FALSE, 0);
    return b;
}

static GtkWidget *plain_label(const char *text, const char *css_class, double xalign)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), (gfloat)xalign);
    if (css_class)
        gtk_style_context_add_class(gtk_widget_get_style_context(l), css_class);
    return l;
}

static GtkWidget *value_row(GtkWidget *grid, int row, const char *caption)
{
    GtkWidget *cap = plain_label(caption, "dim", 0.0);
    GtkWidget *val = plain_label("", "value", 1.0);
    gtk_widget_set_hexpand(val, TRUE);
    gtk_grid_attach(GTK_GRID(grid), cap, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), val, 1, row, 1, 1);
    return val;
}

static GtkWidget *section_grid(GtkWidget *panel)
{
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_box_pack_start(GTK_BOX(panel), grid, FALSE, FALSE, 0);
    return grid;
}

static void section_title(GtkWidget *panel, const char *text, gboolean first)
{
    GtkWidget *l = plain_label(text, "section-title", 0.0);
    gtk_widget_set_margin_top(l, first ? 0 : 18);
    gtk_widget_set_margin_bottom(l, 6);
    gtk_box_pack_start(GTK_BOX(panel), l, FALSE, FALSE, 0);
}

static GtkWidget *build_panel(App *a)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(panel), "desk-panel");
    gtk_widget_set_size_request(panel, 290, -1);

    section_title(panel, "EDGES", TRUE);
    for (int i = 0; i < PIECE_COUNT; i++) {
        PiecePanel *pp = &a->panel[i];
        GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_top(head, i ? 12 : 0);
        gtk_widget_set_margin_bottom(head, 4);
        pp->name = plain_label("", "piece-name", 0.0);
        gtk_label_set_ellipsize(GTK_LABEL(pp->name), PANGO_ELLIPSIZE_END);
        pp->tag = plain_label("", "dim", 1.0);
        gtk_box_pack_start(GTK_BOX(head), pp->name, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(head), pp->tag, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(panel), head, FALSE, FALSE, 0);

        GtkWidget *grid = section_grid(panel);
        pp->total = value_row(grid, 0, "Seam length");
        pp->before = value_row(grid, 1, "Start to notch");
        pp->after = value_row(grid, 2, "Notch to end");
    }

    section_title(panel, "NOTCH MATCH", FALSE);
    a->match_status = plain_label("", "match-status", 0.0);
    gtk_widget_set_margin_bottom(a->match_status, 4);
    gtk_box_pack_start(GTK_BOX(panel), a->match_status, FALSE, FALSE, 0);
    GtkWidget *grid = section_grid(panel);
    a->gap_x = value_row(grid, 0, "Apart sideways");
    a->gap_y = value_row(grid, 1, "Apart up and down");

    section_title(panel, "SEAM LENGTH DIFFERENCE", FALSE);
    a->diff_caption = plain_label("", "dim", 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(a->diff_caption), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(a->diff_caption), 30);
    gtk_widget_set_margin_bottom(a->diff_caption, 4);
    gtk_box_pack_start(GTK_BOX(panel), a->diff_caption, FALSE, FALSE, 0);
    grid = section_grid(panel);
    a->diff_before = value_row(grid, 0, "Start to notch");
    a->diff_after = value_row(grid, 1, "Notch to end");
    a->diff_total = value_row(grid, 2, "Whole seam");

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), panel);
    /* The value labels expand inside the panel; that must not make the panel
       itself compete with the desk for width. */
    gtk_widget_set_hexpand(scroll, FALSE);
    return scroll;
}

static void build_window(App *a)
{
    static const char css[] =
        ".desk-toolbar { padding: 6px 8px; }"
        ".desk-panel { padding: 16px 16px 16px 16px; }"
        ".desk-panel .section-title { font-weight: bold; font-size: 0.82em; opacity: 0.6;"
        "  letter-spacing: 0.06em; }"
        ".desk-panel .piece-name { font-weight: bold; }"
        ".desk-panel .dim { opacity: 0.68; }"
        ".desk-panel .value { font-feature-settings: \"tnum\"; }"
        ".desk-panel .match-status { font-weight: bold; }"
        ".desk-panel .match-ok { color: #1a7f45; }"
        ".desk-hint { padding: 6px 12px; opacity: 0.78; }";
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);

    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(a->window), 1120, 720);
    g_signal_connect(a->window, "destroy", G_CALLBACK(on_destroy), a);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(on_key), a);
    g_signal_connect(a->window, "configure-event", G_CALLBACK(on_window_placed), a);
    g_signal_connect(a->window, "map-event", G_CALLBACK(on_window_placed), a);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(a->window), root);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "desk-toolbar");
    gtk_box_pack_start(GTK_BOX(root), bar, FALSE, FALSE, 0);
    tool_button(a, bar, "Open\u2026", "Open a pattern file (Ctrl+O)", G_CALLBACK(on_open_clicked));
    gtk_box_pack_start(GTK_BOX(bar), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    a->btn_match = tool_button(a, bar, "Match notches",
                               "Move the selected edge so its notch sits on the other notch (M)",
                               G_CALLBACK(on_match_clicked));
    gtk_style_context_add_class(gtk_widget_get_style_context(a->btn_match), "suggested-action");
    a->btn_flip = tool_button(a, bar, "Flip edge",
                              "Turn the selected edge over, left to right, and bring its notch "
                              "onto the other notch (H)",
                              G_CALLBACK(on_flip_clicked));
    a->btn_reset = tool_button(a, bar, "Reset layout",
                               "Lay the edges side by side again, neither turned over (R)",
                               G_CALLBACK(on_reset_clicked));
    a->btn_undo = tool_button(a, bar, "Undo", "Undo the last move (Ctrl+Z)",
                              G_CALLBACK(on_undo_clicked));
    a->btn_redo = tool_button(a, bar, "Redo", "Redo the move (Ctrl+Shift+Z)",
                              G_CALLBACK(on_redo_clicked));

    GtkWidget *zoom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(zoom), "linked");
    gtk_box_pack_end(GTK_BOX(bar), zoom, FALSE, FALSE, 0);
    a->btn_zoom_out = tool_button(a, zoom, "\u2212", "Zoom out (\u2212)", G_CALLBACK(on_zoom_out_clicked));
    a->btn_fit = tool_button(a, zoom, "Fit", "Show both edges (F)", G_CALLBACK(on_fit_clicked));
    a->btn_zoom_in = tool_button(a, zoom, "+", "Zoom in (+)", G_CALLBACK(on_zoom_in_clicked));

    gtk_box_pack_start(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(body), left, TRUE, TRUE, 0);

    a->canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(a->canvas, 380, 300);
    gtk_widget_set_can_focus(a->canvas, TRUE);
    gtk_widget_add_events(a->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                         GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK |
                                         GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(a->canvas, "draw", G_CALLBACK(on_draw), a);
    g_signal_connect(a->canvas, "button-press-event", G_CALLBACK(on_press), a);
    g_signal_connect(a->canvas, "button-release-event", G_CALLBACK(on_release), a);
    g_signal_connect(a->canvas, "motion-notify-event", G_CALLBACK(on_motion), a);
    g_signal_connect(a->canvas, "grab-broken-event", G_CALLBACK(on_grab_broken), a);
    g_signal_connect(a->canvas, "leave-notify-event", G_CALLBACK(on_leave), a);
    g_signal_connect(a->canvas, "scroll-event", G_CALLBACK(on_scroll), a);
    g_signal_connect(a->canvas, "size-allocate", G_CALLBACK(on_size_allocate), a);
    gtk_box_pack_start(GTK_BOX(left), a->canvas, TRUE, TRUE, 0);

    gtk_box_pack_start(GTK_BOX(left), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    a->hint = plain_label("", "desk-hint", 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(a->hint), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(left), a->hint, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(body), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), build_panel(a), FALSE, FALSE, 0);
}

/* The bundled pocket pattern, looked for from the working directory and then
   next to the build directory. */
static char *default_pattern_path(void)
{
    const char *rel = "fixtures/pocket.json";
    if (g_file_test(rel, G_FILE_TEST_IS_REGULAR))
        return g_strdup(rel);
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe)
        return NULL;
    char *dir = g_path_get_dirname(exe);
    char *candidate = g_build_filename(dir, "..", rel, NULL);
    g_free(dir);
    g_free(exe);
    if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR))
        return candidate;
    g_free(candidate);
    return NULL;
}

int main(int argc, char **argv)
{
    App *a = g_new0(App, 1);
    gchar **files = NULL;
    GOptionEntry entries[] = {
        { "report", 0, 0, G_OPTION_ARG_FILENAME, &a->report_path,
          "Write the desk state to FILE whenever it changes (for scripted checks)", "FILE" },
        { G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &files, NULL, NULL },
        { NULL, 0, 0, 0, NULL, NULL, NULL },
    };
    GError *error = NULL;
    if (!gtk_init_with_args(&argc, &argv, "[PATTERN.json]", entries, NULL, &error)) {
        g_printerr("seam-desk: %s\n", error ? error->message : "could not open a display");
        return 1;
    }
    if (files && g_strv_length(files) > 1) {
        g_printerr("seam-desk: give at most one pattern file\n");
        return 2;
    }

    a->undo = g_array_new(FALSE, FALSE, sizeof(Layout));
    a->redo = g_array_new(FALSE, FALSE, sizeof(Layout));
    a->hover = -1;
    a->auto_fit = TRUE;
    a->scale = 6.0;
    build_window(a);
    set_title(a);

    char *path = files && files[0] ? g_strdup(files[0]) : default_pattern_path();
    if (path) {
        char *err = NULL;
        if (!load_pattern(a, path, &err)) {
            char *shown = g_filename_display_name(path);
            a->load_error = g_strdup_printf("%s: %s", shown, err ? err : "could not be read");
            g_printerr("seam-desk: %s\n", a->load_error);
            g_free(shown);
        }
        free(err);
        g_free(path);
    }
    g_strfreev(files);

    fit_view(a);
    update_all(a);
    gtk_widget_show_all(a->window);
    gtk_widget_grab_focus(a->canvas);
    g_unix_signal_add(SIGINT, on_stop_signal, a);
    g_unix_signal_add(SIGTERM, on_stop_signal, a);
    g_unix_signal_add(SIGHUP, on_stop_signal, a);
    gtk_main();
    return 0;
}
