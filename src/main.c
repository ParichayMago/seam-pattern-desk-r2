/* Seam Pattern Desk: lay two seam edges on a desk, drag them together, match
   their notches and give the seam an allowance. GTK 3 front end over the
   model in pattern.c. */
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
#define CUT_DASH_PX 6.0    /* length of the cut line's dashes, and of the gaps between them */
#define SEAM_DASH_PX 8.0   /* length of the dashes of the seam's one cut line; its gaps are CUT_DASH_PX */
#define CUT_TICK_PX 11.0   /* length of the notch mark on the cut line */
#define GAP_BAND_PX 11.0   /* width of the band marking seam with no cut line beside it */
#define GAP_BAR_PX 9.0     /* half the length of the bars closing the band's ends */
#define BADGE_STEP_PX 8.0  /* how far the matched badge moves out at a time to find room */
#define BADGE_STEPS 20     /* and how many times it will */
#define BADGE_TURN_PX 12.0 /* a twenty-fourth of a turn off its side costs the badge as much as this far out */
#define BADGE_LEADER_PX 50.0 /* further than this from the notch, the badge is joined to it by a line */

typedef enum { DRAG_NONE, DRAG_PIECE, DRAG_PAN } DragKind;

typedef struct {
    Vec off[PIECE_COUNT];
    gboolean flipped[PIECE_COUNT];
    double allowance;
    gboolean swapped;
} Layout;

/* Both cut lines as last worked out, and what they were worked out from;
   and the one cut line the two make when the pieces lie as one seam, which
   also depends on where the pieces are. */
typedef struct {
    gboolean valid;
    double allowance;
    gboolean swapped;
    gboolean flipped[PIECE_COUNT];
    CutLine line[PIECE_COUNT];
    gboolean seam_valid, one_seam;
    Vec off[PIECE_COUNT];
    CutLine seam;
} CutCache;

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
    /* Set once the view has been refitted to keep wide cut lines on show,
       with that view and the one it replaced. */
    gboolean refitted;
    double refit_scale, base_scale;
    Vec refit_origin, base_origin;
    int canvas_w, canvas_h;

    DragKind drag;
    guint drag_button;
    Vec press;
    Layout drag_layout;
    Vec drag_origin;
    gboolean drag_moved;
    gboolean drag_snapped;

    GArray *undo, *redo;
    /* The newest undo step is a width still being typed into the panel, so
       further typing belongs to that same step. */
    gboolean typing_run;
    CutCache cut;

    SavedLayout saved; /* what the layout store holds for this pattern */
    guint save_timer;
    char *save_error;  /* why the last save failed, while that is still true */

    GtkWidget *window, *canvas, *hint;
    GtkWidget *btn_match, *btn_flip, *btn_reset, *btn_undo, *btn_redo;
    GtkWidget *btn_zoom_out, *btn_fit, *btn_zoom_in;
    PiecePanel panel[PIECE_COUNT];
    GtkWidget *match_status, *gap_x, *gap_y;
    GtkWidget *diff_caption, *diff_before, *diff_after, *diff_total;
    GtkWidget *allow_entry, *allow_minus, *allow_plus, *allow_shown, *allow_note, *allow_swap;
    gboolean filling_entry; /* the width box is being filled in by the desk, not typed into */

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
/* Marks seam that has no cut line beside it; unlike either edge's colour. */
static const double GAP_RGB[3] = { 0.780, 0.110, 0.420 };
/* The seam's one cut line belongs to both pieces, so takes neither's colour. */
static const double SEAM_RGB[3] = { 0.130, 0.150, 0.200 };
static const char *GAP_HEX = "#c71c6b";

/* Where the "Notches matched" badge is drawn on the canvas. */
typedef struct {
    double x, y, w, h;
    gboolean leader; /* too far from the notch to read as its label: joined to it by a line */
    Vec from, to;
} Badge;

static void update_all(App *a);
static gboolean match_badge(App *a, Badge *out);
static void update_hint(App *a);

/* ---- cut lines ----------------------------------------------------------- */

/* Piece i's cut line. It is worked out again only when the allowance, its
   side or which pieces are turned over has changed: it is kept relative to
   its piece, so dragging an edge takes the line along as it is. */
static const CutLine *cut_line(App *a, int i)
{
    CutCache *c = &a->cut;
    const Pattern *p = &a->pat;
    gboolean stale = !c->valid || c->allowance != p->allowance || c->swapped != p->allowance_swapped;
    for (int k = 0; k < PIECE_COUNT; k++)
        stale = stale || c->flipped[k] != p->piece[k].flipped;
    if (stale) {
        for (int k = 0; k < PIECE_COUNT; k++) {
            cut_line_free(&c->line[k]);
            pattern_cut_line(p, k, &c->line[k]);
            c->flipped[k] = p->piece[k].flipped;
        }
        c->allowance = p->allowance;
        c->swapped = p->allowance_swapped;
        c->valid = TRUE;
        c->seam_valid = FALSE;
    }
    return &c->line[i];
}

/* The one cut line of the seam, in desk positions, while the notches are
   matched and the edges lie along each other; NULL while each edge has its
   own cut line. */
static const CutLine *seam_line(App *a)
{
    CutCache *c = &a->cut;
    const Pattern *p = &a->pat;
    cut_line(a, 0);
    for (int k = 0; k < PIECE_COUNT; k++)
        if (c->off[k].x != p->piece[k].offset.x || c->off[k].y != p->piece[k].offset.y)
            c->seam_valid = FALSE;
    if (!c->seam_valid) {
        cut_line_free(&c->seam);
        c->one_seam = pattern_seam_cut_line(p, c->line, &c->seam);
        for (int k = 0; k < PIECE_COUNT; k++)
            c->off[k] = p->piece[k].offset;
        c->seam_valid = TRUE;
    }
    return c->one_seam ? &c->seam : NULL;
}

/* Desk bounds of piece i together with its cut line. */
static void piece_extent(App *a, int i, Vec *lo, Vec *hi)
{
    const Piece *pc = &a->pat.piece[i];
    const CutLine *c = cut_line(a, i);
    piece_bounds(pc, lo, hi);
    for (int k = 0; k < c->n; k++) {
        lo->x = fmin(lo->x, c->pts[k].x + pc->offset.x);
        lo->y = fmin(lo->y, c->pts[k].y + pc->offset.y);
        hi->x = fmax(hi->x, c->pts[k].x + pc->offset.x);
        hi->y = fmax(hi->y, c->pts[k].y + pc->offset.y);
    }
}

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
    piece_extent(a, 0, &lo, &hi);
    for (int i = 1; i < PIECE_COUNT; i++) {
        Vec plo, phi;
        piece_extent(a, i, &plo, &phi);
        lo = (Vec){ fmin(lo.x, plo.x), fmin(lo.y, plo.y) };
        hi = (Vec){ fmax(hi.x, phi.x), fmax(hi.y, phi.y) };
    }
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

/* Where piece i's notch mark on its cut line starts and stops on the canvas.
   False when the cut line does not pass the notch, or passes so close to it
   on the screen that the notch's own mark is in the way. */
static gboolean cut_notch_px(App *a, int i, Vec *from, Vec *to)
{
    const Piece *pc = &a->pat.piece[i];
    const CutLine *seam = seam_line(a);
    Vec at, tick;
    if (seam) {
        if (!pattern_seam_notch(&a->pat, i, seam, &at, &tick))
            return FALSE;
    } else {
        if (!pattern_cut_notch(&a->pat, i, cut_line(a, i), &at, &tick))
            return FALSE;
        at = (Vec){ at.x + pc->offset.x, at.y + pc->offset.y };
    }
    Vec start = to_px(a, at);
    Vec notch = to_px(a, piece_notch(pc));
    double len = CUT_TICK_PX;
    /* A mark pointing back at the notch stops short of the notch's dot. */
    if ((notch.x - start.x) * tick.x + (notch.y - start.y) * tick.y > 0.0)
        len = fmin(len, hypot(notch.x - start.x, notch.y - start.y) - NOTCH_DOT_PX - 3.0);
    if (len < 3.0)
        return FALSE;
    *from = start;
    *to = (Vec){ start.x + tick.x * len, start.y + tick.y * len };
    return TRUE;
}

/* Whether piece i and its cut line are wholly on show. */
static gboolean piece_in_view(App *a, int i)
{
    Vec lo, hi;
    piece_extent(a, i, &lo, &hi);
    Vec a0 = to_px(a, lo), a1 = to_px(a, hi);
    return a0.x >= RULER_W && a0.y >= RULER_H &&
           a1.x <= gtk_widget_get_allocated_width(a->canvas) &&
           a1.y <= gtk_widget_get_allocated_height(a->canvas);
}

static gboolean all_in_view(App *a)
{
    for (int i = 0; i < PIECE_COUNT; i++)
        if (!piece_in_view(a, i))
            return FALSE;
    return TRUE;
}

/* After the allowance or its side has changed: keeps the cut lines on show in
   a view the user has not set up themselves. The view is refitted only when
   the change takes them out of it, and goes back to exactly what it was once
   they fit there again, so the edges stay put on the screen while a width of
   ordinary size is typed or nudged. `was_shown` says whether everything was
   on show before the change. */
static void follow_cut_lines(App *a, gboolean was_shown)
{
    if (!a->auto_fit)
        return;
    gboolean ours = a->refitted && a->scale == a->refit_scale && a->origin.x == a->refit_origin.x &&
                    a->origin.y == a->refit_origin.y;
    gboolean shown = all_in_view(a);
    double scale = a->scale;
    Vec origin = a->origin;
    if (ours) {
        a->scale = a->base_scale;
        a->origin = a->base_origin;
        if (all_in_view(a)) {
            a->refitted = FALSE;
            return;
        }
        /* Not back to the earlier view yet, but close in when the cut lines
           have drawn in a good deal. */
        fit_view(a);
        if (shown && a->scale < scale * 1.25) {
            a->scale = scale;
            a->origin = origin;
        }
    } else if (was_shown && !shown) {
        a->base_scale = scale;
        a->base_origin = origin;
        fit_view(a);
    } else {
        return;
    }
    a->refitted = TRUE;
    a->refit_scale = a->scale;
    a->refit_origin = a->origin;
}

/* ---- layout history ------------------------------------------------------ */

static Layout get_layout(const App *a)
{
    Layout l;
    for (int i = 0; i < PIECE_COUNT; i++) {
        l.off[i] = a->pat.piece[i].offset;
        l.flipped[i] = a->pat.piece[i].flipped;
    }
    l.allowance = a->pat.allowance;
    l.swapped = a->pat.allowance_swapped;
    return l;
}

static void set_layout(App *a, Layout l)
{
    for (int i = 0; i < PIECE_COUNT; i++) {
        a->pat.piece[i].offset = l.off[i];
        a->pat.piece[i].flipped = l.flipped[i];
    }
    a->pat.allowance = l.allowance;
    a->pat.allowance_swapped = l.swapped;
}

static gboolean layout_equal(Layout x, Layout y)
{
    for (int i = 0; i < PIECE_COUNT; i++)
        if (x.off[i].x != y.off[i].x || x.off[i].y != y.off[i].y || x.flipped[i] != y.flipped[i])
            return FALSE;
    return x.allowance == y.allowance && x.swapped == y.swapped;
}

/* Records `before` as an undo step if the layout has moved on from it. */
static void history_commit(App *a, Layout before)
{
    if (layout_equal(before, get_layout(a)))
        return;
    a->typing_run = FALSE;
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
    gboolean shown = all_in_view(a);
    g_array_set_size(from, from->len - 1);
    g_array_append_val(to, current);
    set_layout(a, target);
    a->typing_run = FALSE;
    if (current.allowance != target.allowance || current.swapped != target.swapped)
        follow_cut_lines(a, shown);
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
    s.allowance = a->pat.allowance;
    s.allowance_swapped = a->pat.allowance_swapped;
    return s;
}

static gboolean layout_is_saved(const App *a)
{
    SavedLayout now = current_layout(a);
    for (int i = 0; i < PIECE_COUNT; i++)
        if (now.offset[i].x != a->saved.offset[i].x || now.offset[i].y != a->saved.offset[i].y ||
            now.flipped[i] != a->saved.flipped[i])
            return FALSE;
    return now.selected == a->saved.selected && now.allowance == a->saved.allowance &&
           now.allowance_swapped == a->saved.allowance_swapped;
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
    gboolean other_shown = piece_in_view(a, 1 - a->selected);
    pattern_flip(&a->pat, a->selected);
    history_commit(a, before);
    /* Turning over swings the edge to the other side of its notch, and can
       take the other edge's cut line across to its other side; follow them
       if that takes either out of a view the user has not set up themselves. */
    if (a->auto_fit &&
        (!piece_in_view(a, a->selected) || (other_shown && !piece_in_view(a, 1 - a->selected))))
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

/* Sets the seam allowance. `typing` says the width comes from the panel's
   box as it is being typed: all of one visit to the box is a single undo step. */
static void act_set_allowance(App *a, double mm, gboolean typing)
{
    if (!can_edit(a))
        return;
    Layout before = get_layout(a);
    gboolean shown = all_in_view(a);
    pattern_set_allowance(&a->pat, mm);
    if (a->pat.allowance == before.allowance)
        return;
    if (typing && a->typing_run && a->undo->len > 0) {
        g_array_set_size(a->redo, 0);
        /* Typed back to the width the visit began with: nothing to undo. */
        if (layout_equal(g_array_index(a->undo, Layout, a->undo->len - 1), get_layout(a))) {
            g_array_set_size(a->undo, a->undo->len - 1);
            a->typing_run = FALSE;
        }
    } else {
        history_commit(a, before);
        a->typing_run = typing;
    }
    follow_cut_lines(a, shown);
    update_all(a);
}

static void act_nudge_allowance(App *a, double by)
{
    if (!can_edit(a))
        return;
    act_set_allowance(a, round((a->pat.allowance + by) * 10.0) / 10.0, FALSE);
}

static void act_swap_side(App *a)
{
    if (!can_edit(a) || a->pat.allowance <= 0.0)
        return;
    Layout before = get_layout(a);
    gboolean shown = all_in_view(a);
    a->pat.allowance_swapped = !a->pat.allowance_swapped;
    history_commit(a, before);
    follow_cut_lines(a, shown);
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
    a->cut.valid = FALSE;
    a->typing_run = FALSE;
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
        pattern_set_allowance(&a->pat, kept.allowance);
        a->pat.allowance_swapped = kept.allowance_swapped;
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

/* Reads a width typed into the panel: a plain number of millimetres with a
   point or a comma, optionally followed by "mm". Widths beyond what the desk
   draws count as the widest it does. */
static gboolean parse_width(const char *text, double *mm)
{
    char *copy = g_strstrip(g_strdup(text));
    if (g_str_has_suffix(copy, "mm"))
        copy[strlen(copy) - 2] = '\0';
    g_strchomp(copy);
    g_strdelimit(copy, ",", '.');
    gboolean ok = copy[0] != '\0' && strspn(copy, "0123456789.") == strlen(copy);
    if (ok) {
        char *end = NULL;
        double value = g_ascii_strtod(copy, &end);
        ok = end != copy && *end == '\0' && isfinite(value);
        if (ok)
            *mm = fmin(round(value * 10.0) / 10.0, MAX_ALLOWANCE_MM);
    }
    g_free(copy);
    return ok;
}

/* The note under the cut line figure; it takes up no room when there is
   nothing to say. */
static void set_cut_note(App *a, const char *text)
{
    gtk_label_set_text(GTK_LABEL(a->allow_note), text);
    gtk_widget_set_visible(a->allow_note, text[0] != '\0');
}

/* Makes the width box show the allowance. While a width is being typed the
   box is left as typed for as long as it says what the desk holds, unless
   `tidy` asks for it to be written out in full. */
static void show_width(App *a, gboolean tidy)
{
    GtkEntry *entry = GTK_ENTRY(a->allow_entry);
    const char *text = gtk_entry_get_text(entry);
    char want[32] = "";
    if (a->loaded) {
        double typed;
        if (!tidy && gtk_widget_has_focus(a->allow_entry) && parse_width(text, &typed) &&
            typed == a->pat.allowance)
            return;
        g_snprintf(want, sizeof want, "%.1f", a->pat.allowance);
    }
    if (strcmp(text, want) != 0) {
        a->filling_entry = TRUE;
        gtk_entry_set_text(entry, want);
        gtk_editable_set_position(GTK_EDITABLE(entry), -1);
        a->filling_entry = FALSE;
    }
}

static void update_allowance_panel(App *a)
{
    show_width(a, FALSE);
    if (!a->loaded) {
        gtk_label_set_text(GTK_LABEL(a->allow_shown), "\u2013");
        set_cut_note(a, "");
        return;
    }
    if (a->pat.allowance <= 0.0) {
        gtk_label_set_text(GTK_LABEL(a->allow_shown), "none");
        set_cut_note(a, "Set a width to draw the cut lines.");
        return;
    }
    char buf[64];
    g_snprintf(buf, sizeof buf, "%.1f mm from the seam", a->pat.allowance);
    gtk_label_set_text(GTK_LABEL(a->allow_shown), buf);

    /* Where an edge curves too tightly for its cut line to follow, say which
       stretches of it are left without one; the desk marks the same stretches. */
    GString *note = g_string_new(NULL);
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &a->pat.piece[i];
        const CutLine *c = cut_line(a, i);
        if (c->gaps == 0)
            continue;
        if (note->len == 0)
            g_string_append_printf(note,
                                   "<span foreground=\"%s\">\u25AC</span> No cut line fits beside "
                                   "the marked seam; trim there by hand:",
                                   GAP_HEX);
        char *name = g_markup_escape_text(pc->name, -1);
        g_string_append_printf(note, "\n<b>%s:</b> ", name);
        g_free(name);
        for (int g = 0; g < c->gaps && g < 3; g++) {
            Stretch gap = c->gap[g];
            gboolean from_start = gap.from < 0.05, to_end = gap.to > pc->len_total - 0.05;
            if (g)
                g_string_append(note, ", ");
            if (from_start && to_end)
                g_string_append(note, "the whole seam");
            else if (from_start)
                g_string_append_printf(note, "the first %.1f mm", gap.to);
            else if (to_end)
                g_string_append_printf(note, "the last %.1f mm", pc->len_total - gap.from);
            else
                g_string_append_printf(note, "%.1f to %.1f mm from the start", gap.from, gap.to);
        }
        if (c->gaps > 3)
            g_string_append_printf(note, " and %d more", c->gaps - 3);
    }
    gtk_label_set_markup(GTK_LABEL(a->allow_note), note->str);
    gtk_widget_set_visible(a->allow_note, note->len > 0);
    g_string_free(note, TRUE);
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

    update_allowance_panel(a);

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

/* Adds "key=x,y", the screen position of the middle of a panel control. */
static void report_control(App *a, GString *s, const char *key, GtkWidget *w, int ox, int oy)
{
    int x = 0, y = 0;
    if (gtk_widget_translate_coordinates(w, a->window, gtk_widget_get_allocated_width(w) / 2,
                                         gtk_widget_get_allocated_height(w) / 2, &x, &y))
        g_string_append_printf(s, "%s=%d,%d\n", key, ox + x, oy + y);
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
    report_control(a, s, "width_box", a->allow_entry, ox, oy);
    report_control(a, s, "width_minus", a->allow_minus, ox, oy);
    report_control(a, s, "width_plus", a->allow_plus, ox, oy);
    report_control(a, s, "swap_side", a->allow_swap, ox, oy);
    g_string_append_printf(s, "width_box_text=%s\n", gtk_entry_get_text(GTK_ENTRY(a->allow_entry)));
    g_string_append_printf(s, "width_box_focus=%d\n", gtk_widget_has_focus(a->allow_entry));
    g_string_append_printf(s, "panel_cut_line=%s\n", gtk_label_get_text(GTK_LABEL(a->allow_shown)));
    char *note = g_strdup(gtk_label_get_text(GTK_LABEL(a->allow_note)));
    g_string_append_printf(s, "panel_cut_note=%s\n", g_strdelimit(note, "\n", '/'));
    g_free(note);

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
        Badge badge;
        if (match_badge(a, &badge)) {
            int left = (int)floor(badge.x), top = (int)floor(badge.y);
            g_string_append_printf(s, "badge=%d,%d,%d,%d\n", ox + cx + left, oy + cy + top,
                                   (int)ceil(badge.x + badge.w) - left, (int)ceil(badge.y + badge.h) - top);
            g_string_append_printf(s, "badge_leader=%d\n", badge.leader);
        }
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
            /* The edge's whole course, for edges short enough to list. */
            if (pc->n <= 64) {
                g_string_append_printf(s, "piece%d.path=", i);
                for (int k = 0; k < pc->n; k++) {
                    Vec at = to_px(a, piece_point(pc, k));
                    g_string_append_printf(s, "%s%d,%d", k ? ";" : "", ox + cx + (int)lround(at.x),
                                           oy + cy + (int)lround(at.y));
                }
                g_string_append_c(s, '\n');
            }
            /* The cut line: where it starts, passes the notch and stops. */
            const CutLine *c = cut_line(a, i);
            g_string_append_printf(s, "piece%d.cut_runs=%d\n", i, c->runs);
            g_string_append_printf(s, "piece%d.cut_whole=%d\n", i, c->whole);
            /* The stretches of edge with no cut line beside them: where along
               the edge, and their course on the screen. */
            if (c->gaps > 0 && c->gaps <= 8 && pc->n <= 64) {
                Vec *pts = g_new(Vec, pc->n + 2);
                g_string_append_printf(s, "piece%d.gaps=", i);
                for (int g = 0; g < c->gaps; g++) {
                    g_string_append_printf(s, "%s%s", g ? ";" : "",
                                           g_ascii_formatd(num, sizeof num, "%.3f", c->gap[g].from));
                    g_string_append_printf(s, "-%s",
                                           g_ascii_formatd(num, sizeof num, "%.3f", c->gap[g].to));
                }
                g_string_append_printf(s, "\npiece%d.gaps_screen=", i);
                for (int g = 0; g < c->gaps; g++) {
                    int count = piece_stretch(pc, c->gap[g].from, c->gap[g].to, pts, pc->n + 2);
                    for (int k = 0; k < count; k++) {
                        Vec at = to_px(a, pts[k]);
                        g_string_append_printf(s, "%s%d,%d", k ? ";" : g ? "|" : "",
                                               ox + cx + (int)lround(at.x), oy + cy + (int)lround(at.y));
                    }
                }
                g_string_append_c(s, '\n');
                g_free(pts);
            }
            if (c->n) {
                Vec local = { pc->pts[pc->notch].x, pc->pts[pc->notch].y }, by = local;
                double away = cut_line_closest(c, local, &by, NULL, NULL);
                Vec begin = to_px(a, (Vec){ c->pts[0].x + pc->offset.x, c->pts[0].y + pc->offset.y });
                Vec mid = to_px(a, (Vec){ by.x + pc->offset.x, by.y + pc->offset.y });
                Vec stop = to_px(a, (Vec){ c->pts[c->n - 1].x + pc->offset.x,
                                           c->pts[c->n - 1].y + pc->offset.y });
                g_string_append_printf(
                    s, "piece%d.cut_screen=%d,%d,%d,%d,%d,%d\n", i,
                    ox + cx + (int)lround(begin.x), oy + cy + (int)lround(begin.y),
                    ox + cx + (int)lround(mid.x), oy + cy + (int)lround(mid.y),
                    ox + cx + (int)lround(stop.x), oy + cy + (int)lround(stop.y));
                /* The notch mark on it: where it starts and stops. */
                Vec from, to;
                if (cut_notch_px(a, i, &from, &to)) {
                    g_string_append_printf(s, "piece%d.cut_notch=%s", i,
                                           g_ascii_formatd(num, sizeof num, "%.2f", ox + cx + from.x));
                    g_string_append_printf(s, ",%s",
                                           g_ascii_formatd(num, sizeof num, "%.2f", oy + cy + from.y));
                    g_string_append_printf(s, ",%s",
                                           g_ascii_formatd(num, sizeof num, "%.2f", ox + cx + to.x));
                    g_string_append_printf(s, ",%s\n",
                                           g_ascii_formatd(num, sizeof num, "%.2f", oy + cy + to.y));
                }
                /* Its whole course, for cut lines short enough to list. */
                if (c->runs == 1 && c->n <= 64) {
                    g_string_append_printf(s, "piece%d.cut_path=", i);
                    for (int k = 0; k < c->n; k++) {
                        Vec at = to_px(a, (Vec){ c->pts[k].x + pc->offset.x, c->pts[k].y + pc->offset.y });
                        g_string_append_printf(s, "%s%d,%d", k ? ";" : "", ox + cx + (int)lround(at.x),
                                               oy + cy + (int)lround(at.y));
                    }
                    g_string_append_c(s, '\n');
                }
                g_string_append_printf(s, "piece%d.cut_from_notch=%s\n", i,
                                       g_ascii_formatd(num, sizeof num, "%.3f", away));
                g_string_append_printf(
                    s, "piece%d.cut_length=%s\n", i,
                    g_ascii_formatd(num, sizeof num, "%.3f", cut_line_length(c)));
            }
        }
        /* The seam's one cut line, while there is one. */
        const CutLine *seam = seam_line(a);
        g_string_append_printf(s, "seam_cut=%d\n", seam != NULL);
        if (seam) {
            g_string_append_printf(s, "seam_cut_runs=%d\n", seam->runs);
            g_string_append_printf(s, "seam_cut_length=%s\n",
                                   g_ascii_formatd(num, sizeof num, "%.3f", cut_line_length(seam)));
            if (seam->runs == 1 && seam->n <= 64) {
                g_string_append(s, "seam_cut_path=");
                for (int k = 0; k < seam->n; k++) {
                    Vec at = to_px(a, seam->pts[k]);
                    g_string_append_printf(s, "%s%d,%d", k ? ";" : "", ox + cx + (int)lround(at.x),
                                           oy + cy + (int)lround(at.y));
                }
                g_string_append_c(s, '\n');
            }
        }
        g_string_append_printf(s, "allowance=%s\n",
                               g_ascii_formatd(num, sizeof num, "%.3f", a->pat.allowance));
        g_string_append_printf(s, "allowance_swapped=%d\n", a->pat.allowance_swapped);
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
    gtk_widget_set_sensitive(a->allow_entry, a->loaded);
    gtk_widget_set_sensitive(a->allow_minus, idle && a->pat.allowance > 0.0);
    gtk_widget_set_sensitive(a->allow_plus, idle && a->pat.allowance < MAX_ALLOWANCE_MM);
    gtk_widget_set_sensitive(a->allow_swap, idle && a->pat.allowance > 0.0);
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

/* The cut line: dashes in the piece's colour, one seam allowance from its
   edge. The dashes are laid out from where the line passes the notch, and the
   second piece's fall in the first piece's gaps, so that where the two cut
   lines lie on top of each other both colours still show. */
static void draw_cut_line(App *a, cairo_t *cr, int i)
{
    const Piece *pc = &a->pat.piece[i];
    const CutLine *c = cut_line(a, i);
    if (c->n == 0)
        return;
    static const double dash[] = { CUT_DASH_PX, CUT_DASH_PX };
    int by_notch = -1;
    double along = 0.0;
    cut_line_closest(c, pc->pts[pc->notch], NULL, &by_notch, &along);

    cairo_save(cr);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_width(cr, 1.8);
    set_rgb(cr, PIECE_RGB[i], 1.0);
    for (int r = 0; r < c->runs; r++) {
        cairo_new_path(cr);
        for (int k = c->run_start[r]; k < c->run_start[r + 1]; k++) {
            Vec p = to_px(a, (Vec){ c->pts[k].x + pc->offset.x, c->pts[k].y + pc->offset.y });
            if (k > c->run_start[r])
                cairo_line_to(cr, p.x, p.y);
            else
                cairo_move_to(cr, p.x, p.y);
        }
        double start = (i ? CUT_DASH_PX : 0.0) - (r == by_notch ? along * a->scale : 0.0);
        cairo_set_dash(cr, dash, 2, fmod(start, 2 * CUT_DASH_PX) + 2 * CUT_DASH_PX);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

/* The seam's one cut line, drawn in place of the two pieces' own while they
   lie as one seam: a single run of dashes in a colour of its own. */
static void draw_seam_cut_line(App *a, cairo_t *cr, const CutLine *c)
{
    static const double dash[] = { SEAM_DASH_PX, CUT_DASH_PX };
    cairo_save(cr);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_width(cr, 1.8);
    cairo_set_dash(cr, dash, 2, 0.0);
    set_rgb(cr, SEAM_RGB, 1.0);
    for (int r = 0; r < c->runs; r++) {
        cairo_new_path(cr);
        for (int k = c->run_start[r]; k < c->run_start[r + 1]; k++) {
            Vec p = to_px(a, c->pts[k]);
            if (k > c->run_start[r])
                cairo_line_to(cr, p.x, p.y);
            else
                cairo_move_to(cr, p.x, p.y);
        }
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

/* Marks the stretches of piece i's edge that have no cut line beside them:
   first (`bars` false) a broad band under the edge, then, once the edges are
   drawn, a bar across each end of it to show exactly where it begins and stops. */
static void draw_gaps(App *a, cairo_t *cr, int i, gboolean bars)
{
    const Piece *pc = &a->pat.piece[i];
    const CutLine *c = cut_line(a, i);
    if (c->gaps == 0)
        return;
    Vec *pts = g_new(Vec, pc->n + 2);
    cairo_save(cr);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    for (int g = 0; g < c->gaps; g++) {
        int n = piece_stretch(pc, c->gap[g].from, c->gap[g].to, pts, pc->n + 2);
        if (n < 2)
            continue;
        cairo_new_path(cr);
        if (!bars) {
            for (int k = 0; k < n; k++) {
                Vec p = to_px(a, pts[k]);
                if (k)
                    cairo_line_to(cr, p.x, p.y);
                else
                    cairo_move_to(cr, p.x, p.y);
            }
            set_rgb(cr, GAP_RGB, 0.5);
            cairo_set_line_width(cr, GAP_BAND_PX);
        } else {
            for (int end = 0; end < 2; end++) {
                Vec at = to_px(a, pts[end ? n - 1 : 0]), next = to_px(a, pts[end ? n - 2 : 1]);
                double len = hypot(next.x - at.x, next.y - at.y);
                if (len == 0.0)
                    continue;
                double nx = -(next.y - at.y) / len, ny = (next.x - at.x) / len;
                cairo_move_to(cr, at.x + nx * GAP_BAR_PX, at.y + ny * GAP_BAR_PX);
                cairo_line_to(cr, at.x - nx * GAP_BAR_PX, at.y - ny * GAP_BAR_PX);
            }
            set_rgb(cr, GAP_RGB, 1.0);
            cairo_set_line_width(cr, 2.4);
        }
        cairo_stroke(cr);
    }
    cairo_restore(cr);
    g_free(pts);
}

/* The notch carried out to the cut line, where it is snipped once the piece
   is trimmed: a small tick from the cut line, in line with the notch. The two
   pieces' ticks take opposite sides of the cut line, so with the notches
   matched they make one straight line and neither hides the other. */
static void draw_cut_notch(App *a, cairo_t *cr, int i)
{
    Vec from, to;
    if (!cut_notch_px(a, i, &from, &to))
        return;
    cairo_new_path(cr);
    cairo_move_to(cr, from.x, from.y);
    cairo_line_to(cr, to.x, to.y);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    set_rgb(cr, PIECE_RGB[i], 1.0);
    cairo_set_line_width(cr, 2.4);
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

/* Piece i's name as written on the desk, and where: `at` is the text's box. */
static PangoLayout *name_layout(App *a, int i, const GdkRectangle *first, GdkRectangle *at)
{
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
    if (first && gdk_rectangle_intersect(first, &r, NULL)) {
        /* The edges overlap: name this one at its far end instead. */
        Vec q = to_px(a, piece_point(pc, pc->n - 1));
        r.x = (int)q.x - 2;
        r.y = (int)q.y + 14;
    }
    *at = r;
    return pl;
}

static void draw_names(App *a, cairo_t *cr)
{
    GdkRectangle r[PIECE_COUNT];
    for (int i = 0; i < PIECE_COUNT; i++) {
        PangoLayout *pl = name_layout(a, i, i ? &r[0] : NULL, &r[i]);
        set_rgb(cr, PAPER_RGB, 0.85);
        rounded_rect(cr, r[i].x - 4, r[i].y - 1, r[i].width + 8, r[i].height + 2, 4);
        cairo_fill(cr);
        set_rgb(cr, PIECE_RGB[i], 1.0);
        show_text(cr, pl, r[i].x + 2, r[i].y);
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

/* ---- the matched badge ----------------------------------------------------- */

/* A stroke on the desk that the badge keeps `clear` px away from. */
typedef struct {
    Vec p, q;
    double clear;
    gboolean cut; /* part of a cut line or of a notch: never to be covered */
} Bar;

/* What the badge has to keep off, within reach of the matched notch. */
typedef struct {
    GArray *bars;
    Vec notch;
    double within; /* strokes further than this from the notch, either way, cannot matter */
    GdkRectangle name[PIECE_COUNT];
    double right, bottom; /* of the canvas */
} Clutter;

static void add_bar(Clutter *c, Vec p, Vec q, double clear, gboolean cut)
{
    if (fmax(p.x, q.x) < c->notch.x - c->within || fmin(p.x, q.x) > c->notch.x + c->within
        || fmax(p.y, q.y) < c->notch.y - c->within || fmin(p.y, q.y) > c->notch.y + c->within)
        return;
    Bar bar = { p, q, clear, cut };
    g_array_append_val(c->bars, bar);
}

/* Whether the stroke comes within its clearance of the rectangle (as a box
   grown by the clearance, which errs on the safe side at the corners). */
static gboolean bar_touches(const Bar *b, double x, double y, double w, double h)
{
    double dx = b->q.x - b->p.x, dy = b->q.y - b->p.y, enter = 0.0, leave = 1.0;
    const double step[4] = { -dx, dx, -dy, dy };
    const double room[4] = { b->p.x - (x - b->clear), x + w + b->clear - b->p.x,
                             b->p.y - (y - b->clear), y + h + b->clear - b->p.y };
    for (int k = 0; k < 4; k++) {
        if (step[k] == 0.0) {
            if (room[k] < 0.0)
                return FALSE;
        } else if (step[k] < 0.0) {
            enter = fmax(enter, room[k] / step[k]);
        } else {
            leave = fmin(leave, room[k] / step[k]);
        }
        if (enter > leave)
            return FALSE;
    }
    return TRUE;
}

/* The point of the rectangle nearest to `p`. */
static Vec nearest_in_rect(Vec p, double x, double y, double w, double h)
{
    return (Vec){ CLAMP(p.x, x, x + w), CLAMP(p.y, y, y + h) };
}

/* Whether the badge can go here. With `all`, it must also be wholly on show
   and off the edges and their names; without, only off the cut lines and the
   notch marks, for when the desk is too crowded for more. */
static gboolean badge_fits(const Clutter *c, double x, double y, double w, double h, gboolean all)
{
    Vec near = nearest_in_rect(c->notch, x, y, w, h);
    if (hypot(near.x - c->notch.x, near.y - c->notch.y) < MATCH_RING_PX + 6.0)
        return FALSE;
    if (all) {
        if (x < RULER_W + 4.0 || y < RULER_H + 4.0 || x + w > c->right - 4.0 || y + h > c->bottom - 4.0)
            return FALSE;
        for (int i = 0; i < PIECE_COUNT; i++)
            if (x < c->name[i].x + c->name[i].width + 8 && c->name[i].x - 8 < x + w
                && y < c->name[i].y + c->name[i].height + 5 && c->name[i].y - 5 < y + h)
                return FALSE;
    }
    for (guint k = 0; k < c->bars->len; k++) {
        const Bar *b = &g_array_index(c->bars, Bar, k);
        if ((all || b->cut) && bar_touches(b, x, y, w, h))
            return FALSE;
    }
    return TRUE;
}

/* Everything drawn near the matched notch that the badge should not cover. */
static void gather_clutter(App *a, Clutter *c)
{
    const CutLine *seam = seam_line(a);
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &a->pat.piece[i];
        Vec tick = pattern_notch_tick(&a->pat, i), from, to;
        add_bar(c, c->notch,
                (Vec){ c->notch.x + tick.x * NOTCH_TICK_PX, c->notch.y + tick.y * NOTCH_TICK_PX }, 6.0, TRUE);
        if (cut_notch_px(a, i, &from, &to))
            add_bar(c, from, to, 5.0, TRUE);
        /* The selected edge's glow and the bands marking its gaps reach 6 px. */
        for (int k = 1; k < pc->n; k++)
            add_bar(c, to_px(a, piece_point(pc, k - 1)), to_px(a, piece_point(pc, k)), 8.0, FALSE);

        /* The cut lines as drawn: the seam's one, or each edge's own. */
        const CutLine *line = seam ? seam : cut_line(a, i);
        Vec off = seam ? (Vec){ 0.0, 0.0 } : pc->offset;
        for (int r = 0; r < line->runs && !(seam && i); r++)
            for (int k = line->run_start[r] + 1; k < line->run_start[r + 1]; k++)
                add_bar(c, to_px(a, (Vec){ line->pts[k - 1].x + off.x, line->pts[k - 1].y + off.y }),
                        to_px(a, (Vec){ line->pts[k].x + off.x, line->pts[k].y + off.y }), 6.0, TRUE);

        g_object_unref(name_layout(a, i, i ? &c->name[0] : NULL, &c->name[i]));
    }
}

/* Which side of the seam the badge starts on: beyond the second piece's notch
   tick, or beyond the first's if that is the side with no cut line on it, so
   that the seam allowance is left clear. */
static Vec badge_side(App *a)
{
    Vec dir = pattern_notch_tick(&a->pat, 1), cut = { 0.0, 0.0 };
    const CutLine *seam = seam_line(a);
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &a->pat.piece[i];
        const CutLine *line = seam ? seam : cut_line(a, i);
        Vec off = seam ? (Vec){ 0.0, 0.0 } : pc->offset, notch = piece_notch(pc), at;
        double away = cut_line_closest(line, (Vec){ notch.x - off.x, notch.y - off.y }, &at, NULL, NULL);
        if (away > 0.0) {
            cut.x += (at.x + off.x - notch.x) / away;
            cut.y += (at.y + off.y - notch.y) / away;
        }
    }
    if (dir.x * cut.x + dir.y * cut.y > 1e-9)
        dir = (Vec){ -dir.x, -dir.y };
    return dir;
}

/* Where the "Notches matched" badge goes; false when the notches are not
   matched. It starts just beyond a notch tick, on the side of the seam away
   from the cut line, and from there moves out and round the notch as little
   as it takes to cover nothing: no cut line or notch mark on it, neither
   edge, neither name, and all of it on show. */
static gboolean match_badge(App *a, Badge *out)
{
    if (!a->loaded || !pattern_matched(&a->pat))
        return FALSE;
    PangoLayout *pl = text_layout(a, "\u2713 Notches matched", 0.9, TRUE);
    int tw, th;
    pango_layout_get_pixel_size(pl, &tw, &th);
    g_object_unref(pl);
    double w = tw + 16, h = th + 6, reach = NOTCH_TICK_PX + 12.0;

    Clutter c = { .notch = to_px(a, piece_notch(&a->pat.piece[1])),
                  .within = reach + BADGE_STEPS * BADGE_STEP_PX + w + h + 10.0,
                  .right = gtk_widget_get_allocated_width(a->canvas),
                  .bottom = gtk_widget_get_allocated_height(a->canvas) };
    c.bars = g_array_new(FALSE, FALSE, sizeof(Bar));
    gather_clutter(a, &c);

    Vec side = badge_side(a);
    double best = G_MAXDOUBLE;
    for (int all = 1; all >= 0 && best == G_MAXDOUBLE; all--) {
        /* Round the notch from that side, a twenty-fourth of a turn at a time
           to either hand; the cheapest place that is clear wins. */
        for (int j = 0; j < 24; j++) {
            double turn = (j + 1) / 2 * (G_PI / 12) * (j % 2 ? 1.0 : -1.0);
            double turned = (j + 1) / 2 * BADGE_TURN_PX;
            if (turned >= best)
                break;
            Vec d = { side.x * cos(turn) - side.y * sin(turn), side.x * sin(turn) + side.y * cos(turn) };
            for (int k = 0; k <= BADGE_STEPS && turned + k * BADGE_STEP_PX < best; k++) {
                /* The badge hangs off the point this far out: to the side it
                   is on, or centred over it when straight above or below. */
                double ax = c.notch.x + d.x * (reach + k * BADGE_STEP_PX);
                double ay = c.notch.y + d.y * (reach + k * BADGE_STEP_PX);
                double x = ax - w / 2.0 + CLAMP(d.x * 3.0, -1.0, 1.0) * w / 2.0;
                double y = ay - h / 2.0 + d.y * h / 2.0;
                if (badge_fits(&c, x, y, w, h, all)) {
                    best = turned + k * BADGE_STEP_PX;
                    out->x = x;
                    out->y = y;
                }
            }
        }
    }
    g_array_free(c.bars, TRUE);
    if (best == G_MAXDOUBLE) {
        /* Nowhere is clear: where it would go on an empty desk. */
        double ax = c.notch.x + side.x * reach, ay = c.notch.y + side.y * reach;
        out->x = ax - w / 2.0 + CLAMP(side.x * 3.0, -1.0, 1.0) * w / 2.0;
        out->y = ay - h / 2.0 + side.y * h / 2.0;
    }
    out->w = w;
    out->h = h;

    Vec near = nearest_in_rect(c.notch, out->x, out->y, w, h);
    double gap = hypot(near.x - c.notch.x, near.y - c.notch.y);
    out->leader = gap > BADGE_LEADER_PX;
    if (out->leader) {
        out->from = (Vec){ c.notch.x + (near.x - c.notch.x) / gap * MATCH_RING_PX,
                           c.notch.y + (near.y - c.notch.y) / gap * MATCH_RING_PX };
        out->to = near;
    }
    return TRUE;
}

/* Ring round the matched notches, and the line out to the badge when that
   has had to move away; both go underneath the notch marks. */
static void draw_match_ring(App *a, cairo_t *cr, const Badge *badge)
{
    Vec p = to_px(a, piece_notch(&a->pat.piece[1]));
    set_rgb(cr, MATCH_RGB, 1.0);
    cairo_new_path(cr);
    if (badge->leader) {
        cairo_set_line_width(cr, 1.6);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        cairo_move_to(cr, badge->from.x, badge->from.y);
        cairo_line_to(cr, badge->to.x, badge->to.y);
        cairo_stroke(cr);
    }
    cairo_set_line_width(cr, 2.6);
    cairo_arc(cr, p.x, p.y, MATCH_RING_PX, 0, 2 * G_PI);
    cairo_stroke(cr);
}

static void draw_match_badge(App *a, cairo_t *cr, const Badge *badge)
{
    PangoLayout *pl = text_layout(a, "\u2713 Notches matched", 0.9, TRUE);
    set_rgb(cr, MATCH_RGB, 1.0);
    rounded_rect(cr, badge->x, badge->y, badge->w, badge->h, badge->h / 2.0);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    show_text(cr, pl, badge->x + 8, badge->y + 3);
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
        Badge badge;
        gboolean matched = match_badge(a, &badge);
        if (!matched)
            draw_gap(a, cr);
        /* Cut lines go under the edges, which stay as they are: one for the
           seam while the pieces lie as one, otherwise one for each edge. */
        const CutLine *seam = seam_line(a);
        if (seam)
            draw_seam_cut_line(a, cr, seam);
        for (int i = 0; i < PIECE_COUNT && !seam; i++)
            draw_cut_line(a, cr, i);
        for (int i = 0; i < PIECE_COUNT; i++)
            draw_gaps(a, cr, i, FALSE);
        /* Selected piece last so it stays on top where the edges overlap. */
        draw_edge(a, cr, 1 - a->selected);
        draw_edge(a, cr, a->selected);
        for (int i = 0; i < PIECE_COUNT; i++)
            draw_gaps(a, cr, i, TRUE);
        draw_names(a, cr);
        for (int i = 0; i < PIECE_COUNT; i++)
            draw_cut_notch(a, cr, i);
        /* Both notch marks go above everything else on the desk, so the edge
           lying on top never hides the other edge's notch. */
        if (matched)
            draw_match_ring(a, cr, &badge);
        draw_notch(a, cr, 1 - a->selected);
        draw_notch(a, cr, a->selected);
        if (matched)
            draw_match_badge(a, cr, &badge);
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
        case GDK_KEY_bracketright:
        case GDK_KEY_braceright:
            act_nudge_allowance(a, step);
            return TRUE;
        case GDK_KEY_bracketleft:
        case GDK_KEY_braceleft:
            act_nudge_allowance(a, -step);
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

/* The width steppers move 1 mm, or 0.1 mm with Shift held, like the arrow keys. */
static double click_step(void)
{
    GdkModifierType state = 0;
    return gtk_get_current_event_state(&state) && (state & GDK_SHIFT_MASK) ? 0.1 : 1.0;
}

static void on_wider_clicked(GtkButton *b, gpointer data) { (void)b; act_nudge_allowance(data, click_step()); }
static void on_narrower_clicked(GtkButton *b, gpointer data) { (void)b; act_nudge_allowance(data, -click_step()); }
static void on_swap_clicked(GtkButton *b, gpointer data) { (void)b; act_swap_side(data); }

/* The cut lines follow the width as it is typed, digit by digit. */
static void on_width_typed(GtkEditable *editable, gpointer data)
{
    App *a = data;
    double mm;
    if (a->filling_entry)
        return;
    if (parse_width(gtk_entry_get_text(GTK_ENTRY(editable)), &mm))
        act_set_allowance(a, mm, TRUE);
    write_report(a);
}

/* Typing is over: write the width out as the desk holds it, which also puts
   right anything typed that was not a width. */
static void width_typing_done(App *a)
{
    if (gtk_widget_in_destruction(a->window))
        return;
    a->typing_run = FALSE;
    show_width(a, TRUE);
    write_report(a);
}

static void on_width_entered(GtkEntry *entry, gpointer data)
{
    App *a = data;
    (void)entry;
    width_typing_done(a);
    /* Hand the arrow keys back to the desk. */
    gtk_widget_grab_focus(a->canvas);
}

static gboolean on_width_focus(GtkWidget *widget, GdkEventFocus *e, gpointer data)
{
    (void)widget;
    if (e->in)
        write_report(data);
    else
        width_typing_done(data);
    return FALSE;
}

static gboolean on_width_key(GtkWidget *widget, GdkEventKey *e, gpointer data)
{
    App *a = data;
    guint mods = e->state & gtk_accelerator_get_default_mod_mask();
    (void)widget;
    if (mods == 0 && e->keyval == GDK_KEY_Escape) {
        gtk_widget_grab_focus(a->canvas);
        return TRUE;
    }
    if (mods != 0 && mods != GDK_SHIFT_MASK)
        return FALSE;
    double step = mods ? 0.1 : 1.0;
    switch (e->keyval) {
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        act_nudge_allowance(a, step);
        return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        act_nudge_allowance(a, -step);
        return TRUE;
    }
    return FALSE;
}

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

    section_title(panel, "SEAM ALLOWANCE", FALSE);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(row), plain_label("Width", "dim", 0.0), TRUE, TRUE, 0);
    GtkWidget *stepper = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(stepper), "linked");
    a->allow_minus = tool_button(a, stepper, "\u2212",
                                 "Narrow the seam allowance by 1 mm ([); with Shift, 0.1 mm",
                                 G_CALLBACK(on_narrower_clicked));
    a->allow_entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(a->allow_entry), 6);
    gtk_entry_set_max_width_chars(GTK_ENTRY(a->allow_entry), 6);
    gtk_entry_set_max_length(GTK_ENTRY(a->allow_entry), 12);
    gtk_entry_set_alignment(GTK_ENTRY(a->allow_entry), 1.0);
    gtk_entry_set_input_purpose(GTK_ENTRY(a->allow_entry), GTK_INPUT_PURPOSE_NUMBER);
    gtk_widget_set_tooltip_text(a->allow_entry,
                                "Seam allowance in millimetres, 0 to 150. The cut lines follow "
                                "as you type; Up and Down nudge 1 mm (Shift: 0.1 mm)");
    g_signal_connect(a->allow_entry, "changed", G_CALLBACK(on_width_typed), a);
    g_signal_connect(a->allow_entry, "activate", G_CALLBACK(on_width_entered), a);
    g_signal_connect(a->allow_entry, "focus-in-event", G_CALLBACK(on_width_focus), a);
    g_signal_connect(a->allow_entry, "focus-out-event", G_CALLBACK(on_width_focus), a);
    g_signal_connect(a->allow_entry, "key-press-event", G_CALLBACK(on_width_key), a);
    gtk_box_pack_start(GTK_BOX(stepper), a->allow_entry, FALSE, FALSE, 0);
    a->allow_plus = tool_button(a, stepper, "+",
                                "Widen the seam allowance by 1 mm (]); with Shift, 0.1 mm",
                                G_CALLBACK(on_wider_clicked));
    gtk_box_pack_start(GTK_BOX(row), stepper, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), plain_label("mm", "dim", 0.0), FALSE, FALSE, 0);
    gtk_widget_set_margin_bottom(row, 6);
    gtk_box_pack_start(GTK_BOX(panel), row, FALSE, FALSE, 0);
    grid = section_grid(panel);
    a->allow_shown = value_row(grid, 0, "Cut line");
    GtkWidget *swap_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_top(swap_row, 8);
    a->allow_swap = tool_button(a, swap_row, "Swap side",
                                "Draw the cut lines on the other side of the seam",
                                G_CALLBACK(on_swap_clicked));
    gtk_box_pack_start(GTK_BOX(panel), swap_row, FALSE, FALSE, 0);
    a->allow_note = plain_label("", "dim", 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(a->allow_note), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(a->allow_note), 30);
    gtk_widget_set_margin_top(a->allow_note, 8);
    gtk_widget_set_no_show_all(a->allow_note, TRUE);
    gtk_box_pack_start(GTK_BOX(panel), a->allow_note, FALSE, FALSE, 0);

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
    a->btn_undo = tool_button(a, bar, "Undo", "Undo the last move or change of seam allowance (Ctrl+Z)",
                              G_CALLBACK(on_undo_clicked));
    a->btn_redo = tool_button(a, bar, "Redo", "Redo it (Ctrl+Shift+Z)",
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
