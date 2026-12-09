#include "pattern.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

#define LAYOUT_GAP_MM 30.0
#define MAX_FILE_BYTES (16L * 1024 * 1024)
/* Keeps on-screen coordinates inside what Cairo can rasterise at full zoom. */
#define MAX_COORD_MM 1e5

static void set_err(char **err, const char *fmt, ...)
{
    if (!err)
        return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    *err = strdup(buf);
}

static double dist(Vec a, Vec b)
{
    return hypot(a.x - b.x, a.y - b.y);
}

void pattern_free(Pattern *p)
{
    for (int i = 0; i < PIECE_COUNT; i++) {
        free(p->piece[i].name);
        free(p->piece[i].pts);
        free(p->piece[i].notch_list);
    }
    memset(p, 0, sizeof *p);
}

static bool unit_scale(const JVal *units, double *scale, char **err)
{
    *scale = 1.0;
    if (!units)
        return true;
    if (units->type != J_STR) {
        set_err(err, "\"units\" must be a string such as \"mm\"");
        return false;
    }
    if (!strcmp(units->str, "mm"))
        return true;
    if (!strcmp(units->str, "cm")) {
        *scale = 10.0;
        return true;
    }
    if (!strcmp(units->str, "in") || !strcmp(units->str, "inch")) {
        *scale = 25.4;
        return true;
    }
    set_err(err, "unknown units \"%.40s\" (use \"mm\", \"cm\" or \"in\")", units->str);
    return false;
}

static void measure(Piece *pc)
{
    double before = 0.0, total = 0.0;
    int next = 0;
    while (next < pc->notches && pc->notch_list[next].at == 0)
        pc->notch_list[next++].along = 0.0;
    for (int i = 1; i < pc->n; i++) {
        total += dist(pc->pts[i - 1], pc->pts[i]);
        if (i == pc->notch)
            before = total;
        while (next < pc->notches && pc->notch_list[next].at == i)
            pc->notch_list[next++].along = total;
    }
    pc->len_total = total;
    pc->len_before = before;
    pc->len_after = total - before;
}

static int by_point(const void *a, const void *b)
{
    return ((const Notch *)a)->at - ((const Notch *)b)->at;
}

/* Fills in the piece's notches from its "notches" list, if it has one, and
   the notch the edges are matched by, in order along the edge. */
static bool parse_notches(const JVal *list, int index, Piece *pc, char **err)
{
    if (list && list->type != J_ARR) {
        set_err(err, "pieces[%d].notches must be a list of whole numbers (the indexes of the notch points)",
                index);
        return false;
    }
    int listed = list ? list->count : 0, count = 0;
    bool has_match = false;
    pc->notch_list = calloc((size_t)listed + 1, sizeof *pc->notch_list);
    if (!pc->notch_list) {
        set_err(err, "out of memory");
        return false;
    }
    for (int k = 0; k < listed; k++) {
        const JVal *v = list->items[k];
        if (v->type != J_NUM || v->num != floor(v->num)) {
            set_err(err, "pieces[%d].notches[%d] must be a whole number (the index of a notch point)",
                    index, k);
            return false;
        }
        if (v->num < 0 || v->num >= pc->n) {
            set_err(err, "pieces[%d].notches[%d] is %.0f but the edge has points 0 to %d", index, k,
                    v->num, pc->n - 1);
            return false;
        }
        pc->notch_list[count++].at = (int)v->num;
        has_match = has_match || (int)v->num == pc->notch;
    }
    if (!has_match)
        pc->notch_list[count++].at = pc->notch;
    qsort(pc->notch_list, (size_t)count, sizeof *pc->notch_list, by_point);
    for (int k = 1; k < count; k++)
        if (pc->notch_list[k].at == pc->notch_list[k - 1].at) {
            set_err(err, "pieces[%d].notches lists point %d twice", index, pc->notch_list[k].at);
            return false;
        }
    pc->notches = count;
    return true;
}

static bool parse_piece(const JVal *jp, int index, double scale, Piece *pc, char **err)
{
    if (!jp || jp->type != J_OBJ) {
        set_err(err, "pieces[%d] must be an object", index);
        return false;
    }
    const JVal *name = json_get(jp, "name");
    const JVal *edge = json_get(jp, "edge");
    const JVal *notch = json_get(jp, "notch_vertex");

    if (name && name->type != J_STR) {
        set_err(err, "pieces[%d].name must be a string", index);
        return false;
    }
    if (!edge || edge->type != J_ARR || edge->count < 2) {
        set_err(err, "pieces[%d].edge must be a list of at least two [x, y] points", index);
        return false;
    }
    if (!notch || notch->type != J_NUM || notch->num != floor(notch->num)) {
        set_err(err, "pieces[%d].notch_vertex must be a whole number (the index of the notch point)", index);
        return false;
    }
    if (notch->num < 0 || notch->num >= edge->count) {
        set_err(err, "pieces[%d].notch_vertex is %.0f but the edge has points 0 to %d", index,
                notch->num, edge->count - 1);
        return false;
    }

    pc->pts = calloc((size_t)edge->count, sizeof *pc->pts);
    if (!pc->pts) {
        set_err(err, "out of memory");
        return false;
    }
    pc->n = edge->count;
    pc->notch = (int)notch->num;
    for (int i = 0; i < edge->count; i++) {
        const JVal *pt = edge->items[i];
        if (pt->type != J_ARR || pt->count != 2 || pt->items[0]->type != J_NUM ||
            pt->items[1]->type != J_NUM) {
            set_err(err, "pieces[%d].edge[%d] must be an [x, y] pair of numbers", index, i);
            return false;
        }
        pc->pts[i].x = pt->items[0]->num * scale;
        pc->pts[i].y = pt->items[1]->num * scale;
        if (!isfinite(pc->pts[i].x) || !isfinite(pc->pts[i].y) || fabs(pc->pts[i].x) > MAX_COORD_MM ||
            fabs(pc->pts[i].y) > MAX_COORD_MM) {
            set_err(err, "pieces[%d].edge[%d] is too far out to draw", index, i);
            return false;
        }
    }
    if (!parse_notches(json_get(jp, "notches"), index, pc, err))
        return false;
    measure(pc);
    if (!(pc->len_total > 0.0)) {
        set_err(err, "pieces[%d].edge has no length (all its points coincide)", index);
        return false;
    }

    if (name && name->str[0]) {
        pc->name = strdup(name->str);
    } else {
        char fallback[32];
        snprintf(fallback, sizeof fallback, "Piece %d", index + 1);
        pc->name = strdup(fallback);
    }
    if (!pc->name) {
        set_err(err, "out of memory");
        return false;
    }
    return true;
}

bool pattern_parse(const char *json_text, Pattern *out, char **err)
{
    if (err)
        *err = NULL;
    memset(out, 0, sizeof *out);

    char *jerr = NULL;
    JVal *root = json_parse(json_text, &jerr);
    if (!root) {
        set_err(err, "not valid JSON (%s)", jerr ? jerr : "parse error");
        free(jerr);
        return false;
    }

    bool ok = false;
    double scale = 1.0;
    const JVal *pieces = json_get(root, "pieces");
    if (root->type != J_OBJ || !pieces || pieces->type != J_ARR) {
        set_err(err, "expected an object with a \"pieces\" list");
    } else if (pieces->count != PIECE_COUNT) {
        set_err(err, "expected exactly two pieces to match, found %d", pieces->count);
    } else if (unit_scale(json_get(root, "units"), &scale, err)) {
        ok = true;
        for (int i = 0; ok && i < PIECE_COUNT; i++)
            ok = parse_piece(pieces->items[i], i, scale, &out->piece[i], err);
    }
    json_free(root);

    if (ok) {
        /* The notches pair up in order, so both edges need as many, and the
           notch they are matched by has to be the same one of them on both. */
        int which[PIECE_COUNT] = { 0, 0 };
        for (int i = 0; i < PIECE_COUNT; i++)
            while (out->piece[i].notch_list[which[i]].at != out->piece[i].notch)
                which[i]++;
        if (out->piece[0].notches != out->piece[1].notches) {
            set_err(err,
                    "the edges have %d and %d notches; notches pair up in order along the seam, "
                    "so both edges need the same number",
                    out->piece[0].notches, out->piece[1].notches);
            ok = false;
        } else if (which[0] != which[1]) {
            set_err(err,
                    "notch_vertex is notch %d along pieces[0] but notch %d along pieces[1]; "
                    "it has to be the same notch pair on both edges",
                    which[0] + 1, which[1] + 1);
            ok = false;
        }
        out->match_pair = which[0];
    }

    if (!ok) {
        pattern_free(out);
        return false;
    }
    pattern_default_layout(out);
    return true;
}

bool pattern_load(const char *path, Pattern *out, char **err)
{
    if (err)
        *err = NULL;
    memset(out, 0, sizeof *out);

    FILE *f = fopen(path, "rb");
    if (!f) {
        set_err(err, "%s", strerror(errno));
        return false;
    }
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    bool ok = buf != NULL;
    while (ok) {
        size_t got = fread(buf + len, 1, cap - len - 1, f);
        len += got;
        if (got == 0)
            break;
        if ((long)len > MAX_FILE_BYTES) {
            set_err(err, "file is too large to be a pattern");
            ok = false;
        } else if (len + 1 >= cap) {
            char *grown = realloc(buf, cap *= 2);
            if (!grown)
                ok = false;
            else
                buf = grown;
        }
    }
    if (ok && ferror(f)) {
        set_err(err, "%s", strerror(errno));
        ok = false;
    }
    fclose(f);
    if (!ok) {
        if (err && !*err)
            set_err(err, "out of memory");
        free(buf);
        return false;
    }
    buf[len] = '\0';
    if (strlen(buf) != len) {
        set_err(err, "not a text file");
        free(buf);
        return false;
    }
    ok = pattern_parse(buf, out, err);
    free(buf);
    return ok;
}

/* Edge point i relative to the piece, as it lies now. Turning a piece over
   mirrors it about the vertical line through its notch, so the notch itself
   stays where it is. */
static Vec local_point(const Piece *pc, int i)
{
    Vec p = pc->pts[i];
    if (pc->flipped)
        p.x = 2.0 * pc->pts[pc->notch].x - p.x;
    return p;
}

void piece_bounds(const Piece *pc, Vec *min, Vec *max)
{
    Vec lo = piece_point(pc, 0), hi = lo;
    for (int i = 1; i < pc->n; i++) {
        Vec p = piece_point(pc, i);
        lo.x = fmin(lo.x, p.x);
        lo.y = fmin(lo.y, p.y);
        hi.x = fmax(hi.x, p.x);
        hi.y = fmax(hi.y, p.y);
    }
    *min = lo;
    *max = hi;
}

void pattern_bounds(const Pattern *p, Vec *min, Vec *max)
{
    piece_bounds(&p->piece[0], min, max);
    for (int i = 1; i < PIECE_COUNT; i++) {
        Vec lo, hi;
        piece_bounds(&p->piece[i], &lo, &hi);
        min->x = fmin(min->x, lo.x);
        min->y = fmin(min->y, lo.y);
        max->x = fmax(max->x, hi.x);
        max->y = fmax(max->y, hi.y);
    }
}

void pattern_default_layout(Pattern *p)
{
    double x = 0.0;
    for (int i = 0; i < PIECE_COUNT; i++) {
        Piece *pc = &p->piece[i];
        Vec lo, hi;
        pc->flipped = false;
        pc->offset = (Vec){ 0.0, 0.0 };
        piece_bounds(pc, &lo, &hi);
        /* Tops level with each other, left edges one gap apart. */
        pc->offset = (Vec){ x - lo.x, 0.0 - lo.y };
        x += (hi.x - lo.x) + LAYOUT_GAP_MM;
    }
}

Vec piece_point(const Piece *pc, int i)
{
    Vec p = local_point(pc, i);
    return (Vec){ p.x + pc->offset.x, p.y + pc->offset.y };
}

Vec piece_notch(const Piece *pc)
{
    return piece_point(pc, pc->notch);
}

/* Direction of travel along the edge around point i, skipping repeated points. */
static Vec tangent_at(const Piece *pc, int i)
{
    int a = i, b = i;
    while (a > 0 && dist(pc->pts[a], pc->pts[i]) == 0.0)
        a--;
    while (b < pc->n - 1 && dist(pc->pts[b], pc->pts[i]) == 0.0)
        b++;
    Vec pa = local_point(pc, a), pb = local_point(pc, b), pi = local_point(pc, i);
    double dx = pb.x - pa.x, dy = pb.y - pa.y;
    double len = hypot(dx, dy);
    if (len == 0.0) {
        /* The neighbours on each side coincide (a hairpin): use one side. */
        dx = pb.x - pi.x;
        dy = pb.y - pi.y;
        len = hypot(dx, dy);
    }
    if (len == 0.0)
        return (Vec){ 1.0, 0.0 };
    return (Vec){ dx / len, dy / len };
}

/* Unit normal of the edge at point `at` (tangent turned a quarter turn). */
static Vec normal_at(const Piece *pc, int at)
{
    Vec t = tangent_at(pc, at);
    return (Vec){ -t.y, t.x };
}

Vec piece_notch_normal(const Piece *pc)
{
    return normal_at(pc, pc->notch);
}

/* Unit direction of piece i's notch tick, for the two notches at edge points
   `at` of their pieces. */
static Vec tick_at(const Pattern *p, int i, const int at[PIECE_COUNT])
{
    Vec first = normal_at(&p->piece[0], at[0]);
    if (i == 0)
        return first;
    /* The second tick takes whichever side of its own edge points away from
       the first tick. */
    Vec n = normal_at(&p->piece[1], at[1]);
    if (n.x * first.x + n.y * first.y >= 0.0)
        return (Vec){ -n.x, -n.y };
    return n;
}

Vec pattern_notch_tick(const Pattern *p, int i)
{
    const int at[PIECE_COUNT] = { p->piece[0].notch, p->piece[1].notch };
    return tick_at(p, i, at);
}

/* The edge point carrying the piece's k-th notch, and how far along the edge
   it is. A piece put together by hand has only the notch it is matched by. */
static int notch_point(const Piece *pc, int k)
{
    return pc->notches > 0 ? pc->notch_list[k].at : pc->notch;
}

static double notch_along(const Piece *pc, int k)
{
    return pc->notches > 0 ? pc->notch_list[k].along : pc->len_before;
}

int pattern_pairs(const Pattern *p)
{
    int a = p->piece[0].notches > 0 ? p->piece[0].notches : 1;
    int b = p->piece[1].notches > 0 ? p->piece[1].notches : 1;
    return a < b ? a : b;
}

int pattern_match_pair(const Pattern *p)
{
    return p->match_pair;
}

Vec pattern_pair_notch(const Pattern *p, int k, int i)
{
    return piece_point(&p->piece[i], notch_point(&p->piece[i], k));
}

double pattern_pair_along(const Pattern *p, int k, int i)
{
    return notch_along(&p->piece[i], k);
}

Vec pattern_pair_tick(const Pattern *p, int k, int i)
{
    const int at[PIECE_COUNT] = { notch_point(&p->piece[0], k), notch_point(&p->piece[1], k) };
    return tick_at(p, i, at);
}

Vec piece_end_direction(const Piece *pc, int end)
{
    return tangent_at(pc, end ? pc->n - 1 : 0);
}

int piece_stretch(const Piece *pc, double from, double to, Vec *out, int max)
{
    int count = 0;
    double walked = 0.0;
    from = fmax(from, 0.0);
    to = fmin(to, pc->len_total);
    for (int i = 1; i < pc->n && from <= to; i++) {
        Vec a = piece_point(pc, i - 1), b = piece_point(pc, i);
        double len = dist(a, b), next = walked + len;
        bool last = i == pc->n - 1;
        if (len > 0.0 && (next > from || last) && walked <= to) {
            /* The stretch's start, then each edge point up to its end. */
            double t0 = fmin(fmax((from - walked) / len, 0.0), 1.0);
            double t1 = fmin(fmax((to - walked) / len, 0.0), 1.0);
            if (count == 0) {
                if (count < max)
                    out[count] = (Vec){ a.x + t0 * (b.x - a.x), a.y + t0 * (b.y - a.y) };
                count++;
            }
            if (t1 > t0) {
                if (count < max)
                    out[count] = (Vec){ a.x + t1 * (b.x - a.x), a.y + t1 * (b.y - a.y) };
                count++;
            }
        }
        walked = next;
    }
    if (count == 0 && from <= to) {
        /* Past the last point of the edge that is not a repeat. */
        if (max > 0)
            out[0] = piece_point(pc, pc->n - 1);
        count = 1;
    }
    return count;
}

double piece_distance(const Piece *pc, Vec desk)
{
    Vec p = { desk.x - pc->offset.x, desk.y - pc->offset.y };
    double best = dist(p, local_point(pc, 0));
    for (int i = 1; i < pc->n; i++) {
        Vec a = local_point(pc, i - 1), b = local_point(pc, i);
        double dx = b.x - a.x, dy = b.y - a.y;
        double len2 = dx * dx + dy * dy;
        double t = len2 > 0.0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2 : 0.0;
        t = fmax(0.0, fmin(1.0, t));
        best = fmin(best, dist(p, (Vec){ a.x + t * dx, a.y + t * dy }));
    }
    return best;
}

Vec pattern_notch_delta(const Pattern *p)
{
    Vec a = piece_notch(&p->piece[0]), b = piece_notch(&p->piece[1]);
    return (Vec){ b.x - a.x, b.y - a.y };
}

double pattern_notch_gap(const Pattern *p)
{
    Vec d = pattern_notch_delta(p);
    return hypot(d.x, d.y);
}

bool pattern_matched(const Pattern *p)
{
    return pattern_notch_gap(p) < MATCH_EPS_MM;
}

static Vec matching_offset(const Pattern *p, int moving)
{
    const Piece *pc = &p->piece[moving];
    Vec target = piece_notch(&p->piece[1 - moving]);
    return (Vec){ target.x - pc->pts[pc->notch].x, target.y - pc->pts[pc->notch].y };
}

Vec pattern_snap(const Pattern *p, int moving, Vec proposed, double radius, bool *snapped)
{
    Vec match = matching_offset(p, moving);
    bool hit = dist(proposed, match) <= radius;
    if (snapped)
        *snapped = hit;
    return hit ? match : proposed;
}

void pattern_match_notches(Pattern *p, int moving)
{
    p->piece[moving].offset = matching_offset(p, moving);
}

void pattern_flip(Pattern *p, int moving)
{
    p->piece[moving].flipped = !p->piece[moving].flipped;
    pattern_match_notches(p, moving);
}

/* ---- seam allowance ------------------------------------------------------ */

static const double PI = 3.14159265358979323846;
/* Round the outside of a corner in steps of at most this much turning. */
#define CUT_ARC_STEP (PI / 12.0)
/* A point counts as clear of the edge when it is within this of a full
   allowance away; far above rounding error, far below anything visible. */
#define CUT_SLACK_MM 1e-7
/* Stretches of cut line whose ends are this close are one unbroken run. */
#define CUT_JOIN_MM 0.01
/* A stretch of edge shorter than this with no cut line beside it is no gap. */
#define CUT_GAP_MM 0.01
#define CUT_BLOCK 16
/* Detail in an edge finer than this makes no visible difference to its cut
   line, and is left out so that closely drawn curves stay quick to follow. */
#define CUT_FLATTEN_MM 1e-4

/* A straight stretch of the shifted edge, and the part of the edge it runs
   beside: `from`..`to` along the edge, for points 0..`len` along `dir` from
   `base`. The pieces of an arc round a corner all belong to the corner (len 0). */
typedef struct {
    Vec a, b;
    Vec base, dir;
    double len, from, to;
} Seg;

/* How far along the edge the point of the edge beside `p` is. */
static double beside(const Seg *s, Vec p)
{
    if (!(s->len > 0.0))
        return s->from;
    double t = ((p.x - s->base.x) * s->dir.x + (p.y - s->base.y) * s->dir.y) / s->len;
    return s->from + fmin(fmax(t, 0.0), 1.0) * (s->to - s->from);
}

typedef struct {
    double lo, hi;
} Span;

/* Makes room for `need` items in the array whose pointer is at `array`. */
static bool grow(void *array, int *cap, int need, size_t size)
{
    if (need <= *cap)
        return true;
    int want = *cap ? *cap : 32;
    while (want < need)
        want *= 2;
    void *items;
    memcpy(&items, array, sizeof items);
    items = realloc(items, (size_t)want * size);
    if (!items)
        return false;
    memcpy(array, &items, sizeof items);
    *cap = want;
    return true;
}

void pattern_set_allowance(Pattern *p, double mm)
{
    if (!(mm > 0.0))
        mm = 0.0; /* also catches NaN */
    p->allowance = fmin(mm, MAX_ALLOWANCE_MM);
}

int pattern_cut_side(const Pattern *p, int i)
{
    const Piece *first = &p->piece[0];
    /* Turning the first piece over mirrors its normal, so the allowance has
       to change sign to stay on the same side of the piece itself. */
    int side = (p->allowance_swapped ? -1 : 1) * (first->flipped ? -1 : 1);
    if (i == 0)
        return side;
    Vec n0 = piece_notch_normal(first), n1 = piece_notch_normal(&p->piece[i]);
    return n0.x * n1.x + n0.y * n1.y >= 0.0 ? side : -side;
}

/* Thins a closely drawn edge in place: drops every point that lies within
   CUT_FLATTEN_MM of the straight line between the points kept either side of
   it, and its entry in `at` with it. Returns how many points are left, or 0
   when memory runs out. */
static int flatten(Vec *q, double *at, int m)
{
    if (m < 3)
        return m;
    char *keep = calloc((size_t)m, 1);
    int *todo = malloc(2 * ((size_t)m + 1) * sizeof *todo);
    int top = 0, kept = 0;
    if (keep && todo) {
        keep[0] = keep[m - 1] = 1;
        todo[top++] = 0;
        todo[top++] = m - 1;
        while (top) {
            int hi = todo[--top], lo = todo[--top], far = -1;
            double worst = CUT_FLATTEN_MM;
            Vec a = q[lo], b = q[hi];
            double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
            for (int k = lo + 1; k < hi; k++) {
                double t = len2 > 0.0 ? ((q[k].x - a.x) * dx + (q[k].y - a.y) * dy) / len2 : 0.0;
                t = fmax(0.0, fmin(1.0, t));
                double d = dist(q[k], (Vec){ a.x + t * dx, a.y + t * dy });
                if (d > worst) {
                    worst = d;
                    far = k;
                }
            }
            if (far < 0)
                continue;
            keep[far] = 1;
            todo[top++] = lo;
            todo[top++] = far;
            todo[top++] = far;
            todo[top++] = hi;
        }
        /* A loop smaller than the tolerance closes up into a repeated point. */
        for (int k = 0; k < m; k++)
            if (keep[k] && (kept == 0 || dist(q[kept - 1], q[k]) > 0.0)) {
                at[kept] = at[k];
                q[kept++] = q[k];
            }
    }
    free(keep);
    free(todo);
    return kept;
}

static Vec direction(Vec from, Vec to)
{
    double len = dist(from, to);
    return (Vec){ (to.x - from.x) / len, (to.y - from.y) / len };
}

/* The edge `q` (no repeated points) moved `w` to one side, before anything is
   trimmed: each segment shifted sideways, joined round the outside of corners
   by a polygon that stays just outside the true arc, and left overlapping its
   neighbour on the inside of corners. `where` gives how far along the edge
   each of its points is. */
static bool raw_offset(const Vec *q, const double *where, int m, double w, int side, Seg **out,
                       int *count)
{
    Seg *raw = NULL;
    int n = 0, cap = 0;
    Vec d = direction(q[0], q[1]);
    Vec nrm = { -d.y * side, d.x * side };
    Vec start = { q[0].x + w * nrm.x, q[0].y + w * nrm.y };

    for (int k = 0; k + 1 < m; k++) {
        Vec corner = q[k + 1];
        Vec end = { corner.x + w * nrm.x, corner.y + w * nrm.y };
        Vec next_start = end, nd = d, nn = nrm;
        int steps = 0;
        double step = 0.0, reach = 0.0;

        if (k + 2 < m) {
            nd = direction(corner, q[k + 2]);
            nn = (Vec){ -nd.y * side, nd.x * side };
            next_start = (Vec){ corner.x + w * nn.x, corner.y + w * nn.y };
            double cross = d.x * nd.y - d.y * nd.x, along = d.x * nd.x + d.y * nd.y;
            double turn = atan2(cross, along);
            if (cross == 0.0 && along < 0.0)
                turn = -side * PI; /* doubling straight back: go round the tip */
            if (turn * side < 0.0) {
                steps = (int)ceil(fabs(turn) / CUT_ARC_STEP);
                if (steps < 1)
                    steps = 1;
                step = turn / steps;
                reach = w / cos(step / 2.0);
                double at = step / 2.0;
                end = (Vec){ corner.x + reach * (nrm.x * cos(at) - nrm.y * sin(at)),
                             corner.y + reach * (nrm.x * sin(at) + nrm.y * cos(at)) };
                next_start = end;
            }
        }

        if (!grow(&raw, &cap, n + (steps > 1 ? steps : 1), sizeof *raw)) {
            free(raw);
            return false;
        }
        raw[n++] = (Seg){ start, end, q[k], d, dist(q[k], corner), where[k], where[k + 1] };
        for (int j = 1; j < steps; j++) {
            double at = (j + 0.5) * step;
            Vec v = { corner.x + reach * (nrm.x * cos(at) - nrm.y * sin(at)),
                      corner.y + reach * (nrm.x * sin(at) + nrm.y * cos(at)) };
            raw[n++] = (Seg){ next_start, v, corner, d, 0.0, where[k + 1], where[k + 1] };
            next_start = v;
        }
        start = next_start;
        d = nd;
        nrm = nn;
    }
    *out = raw;
    *count = n;
    return true;
}

static void widen(Span *s, double lo, double hi)
{
    if (!(lo < hi))
        return;
    if (s->lo > s->hi) {
        *s = (Span){ lo, hi };
    } else {
        s->lo = fmin(s->lo, lo);
        s->hi = fmax(s->hi, hi);
    }
}

/* Narrows lo..hi to where min < g0 + t * g1 < max. */
static void clip(double g0, double g1, double min, double max, double *lo, double *hi)
{
    if (g1 == 0.0) {
        if (!(min < g0 && g0 < max))
            *hi = *lo - 1.0;
        return;
    }
    double t1 = (min - g0) / g1, t2 = (max - g0) / g1;
    *lo = fmax(*lo, fmin(t1, t2));
    *hi = fmin(*hi, fmax(t1, t2));
}

/* The part of `raw` (as fractions of its length) that lies closer than `rho`
   to the edge segment c1-c2. The points that close to a segment form a convex
   shape, so the part is a single span; it has lo > hi when there is none. */
static Span span_too_close(Seg raw, Vec c1, Vec c2, double rho)
{
    Span s = { 1.0, 0.0 };
    Vec e = { raw.b.x - raw.a.x, raw.b.y - raw.a.y };
    double ee = e.x * e.x + e.y * e.y;

    /* Within rho of either end point. */
    for (int end = 0; end < 2; end++) {
        Vec c = end ? c2 : c1;
        Vec f = { raw.a.x - c.x, raw.a.y - c.y };
        double b = e.x * f.x + e.y * f.y;
        double disc = b * b - ee * (f.x * f.x + f.y * f.y - rho * rho);
        if (disc > 0.0)
            widen(&s, (-b - sqrt(disc)) / ee, (-b + sqrt(disc)) / ee);
    }
    /* Within rho of the segment's length, alongside it. */
    double len = dist(c1, c2);
    Vec u = { (c2.x - c1.x) / len, (c2.y - c1.y) / len };
    Vec g = { raw.a.x - c1.x, raw.a.y - c1.y };
    double lo = 0.0, hi = 1.0;
    clip(g.x * u.x + g.y * u.y, e.x * u.x + e.y * u.y, 0.0, len, &lo, &hi);
    clip(g.x * u.y - g.y * u.x, e.x * u.y - e.y * u.x, -rho, rho, &lo, &hi);
    widen(&s, lo, hi);

    s.lo = fmax(s.lo, 0.0);
    s.hi = fmin(s.hi, 1.0);
    return s;
}

static int by_start(const void *a, const void *b)
{
    double x = ((const Span *)a)->lo, y = ((const Span *)b)->lo;
    return (x > y) - (x < y);
}

/* Where the segments a1-a2 and b1-b2 cross, if they do. */
static bool crossing(Vec a1, Vec a2, Vec b1, Vec b2, Vec *at)
{
    Vec da = { a2.x - a1.x, a2.y - a1.y }, db = { b2.x - b1.x, b2.y - b1.y };
    double det = da.x * db.y - da.y * db.x;
    if (det == 0.0)
        return false;
    double t = ((b1.x - a1.x) * db.y - (b1.y - a1.y) * db.x) / det;
    double u = ((b1.x - a1.x) * da.y - (b1.y - a1.y) * da.x) / det;
    if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0)
        return false;
    *at = (Vec){ a1.x + t * da.x, a1.y + t * da.y };
    return true;
}

/* A cut line being put together: the line, the room in its arrays, and the
   stretch of edge each of its runs lies beside. */
typedef struct {
    CutLine *line;
    int cap, beside_cap, run_cap, covers_cap;
    Stretch *covers;
} CutBuild;

/* Adds the stretch from..to to the cut line, which lies beside the edge at
   `near` and `far` along it. It carries on the current run when it starts
   where that run stopped, or when it cuts across the run's last stretch:
   where two rounded corners meet in a point, the straight pieces standing in
   for the arcs each run a little past the other. */
static bool emit(CutBuild *build, Vec from, Vec to, double near, double far)
{
    CutLine *c = build->line;
    if (dist(from, to) < 1e-6)
        return true;
    if (!grow(&c->pts, &build->cap, c->n + 2, sizeof *c->pts) ||
        !grow(&c->beside, &build->beside_cap, c->n + 2, sizeof *c->beside) ||
        !grow(&c->run_start, &build->run_cap, c->runs + 2, sizeof *c->run_start) ||
        !grow(&build->covers, &build->covers_cap, c->runs + 1, sizeof *build->covers))
        return false;
    Vec *last = c->runs ? &c->pts[c->n - 1] : NULL;
    Vec meet;
    if (last && dist(*last, from) <= CUT_JOIN_MM) {
        /* carries straight on */
    } else if (last && crossing(last[-1], *last, from, to, &meet)) {
        *last = meet;
    } else {
        build->covers[c->runs] = (Stretch){ fmin(near, far), fmax(near, far) };
        c->run_start[c->runs++] = c->n;
        c->beside[c->n] = near;
        c->pts[c->n++] = from;
    }
    Stretch *run = &build->covers[c->runs - 1];
    run->from = fmin(run->from, fmin(near, far));
    run->to = fmax(run->to, fmax(near, far));
    c->beside[c->n] = far;
    c->pts[c->n++] = to;
    c->run_start[c->runs] = c->n;
    return true;
}

static int by_from(const void *a, const void *b)
{
    double x = ((const Stretch *)a)->from, y = ((const Stretch *)b)->from;
    return (x > y) - (x < y);
}

/* Works out the gaps: the stretches of an edge `length` long that none of
   the cut line's runs lies beside. */
static bool find_gaps(CutBuild *build, double length)
{
    CutLine *c = build->line;
    c->gap = malloc(((size_t)c->runs + 1) * sizeof *c->gap);
    if (!c->gap)
        return false;
    if (c->runs > 1)
        qsort(build->covers, (size_t)c->runs, sizeof *build->covers, by_from);
    double covered = 0.0;
    for (int r = 0; r <= c->runs; r++) {
        double next = r < c->runs ? build->covers[r].from : length;
        if (next - covered > CUT_GAP_MM)
            c->gap[c->gaps++] = (Stretch){ covered, next };
        if (r < c->runs)
            covered = fmax(covered, build->covers[r].to);
    }
    c->whole = c->n > 0 && c->gaps == 0;
    return true;
}

void cut_line_free(CutLine *c)
{
    free(c->pts);
    free(c->run_start);
    free(c->beside);
    free(c->gap);
    memset(c, 0, sizeof *c);
}

/* An edge as it lies, relative to its piece and thinned, set up so that the
   parts of it near a given stretch of line are quick to find. */
typedef struct {
    Vec *q;
    double *at;   /* how far along the edge each point is */
    int m;        /* fewer than 2 when the edge is too small to have a direction */
    int blocks;
    Vec *lo, *hi; /* bounds of each block of CUT_BLOCK consecutive segments, grown by the reach */
} Outline;

static void outline_free(Outline *o)
{
    free(o->q);
    free(o->at);
    free(o->lo);
    free(o->hi);
    memset(o, 0, sizeof *o);
}

/* `reach` is the furthest from the edge that anything will be looked for. */
static bool outline_make(const Piece *pc, double reach, Outline *o)
{
    memset(o, 0, sizeof *o);
    int blocks = (pc->n + CUT_BLOCK - 1) / CUT_BLOCK;
    o->q = malloc((size_t)pc->n * sizeof *o->q);
    o->at = malloc((size_t)pc->n * sizeof *o->at);
    o->lo = malloc((size_t)blocks * sizeof *o->lo);
    o->hi = malloc((size_t)blocks * sizeof *o->hi);
    if (!o->q || !o->at || !o->lo || !o->hi) {
        outline_free(o);
        return false;
    }

    double walked = 0.0;
    int m = 0;
    for (int k = 0; k < pc->n; k++) {
        Vec pt = local_point(pc, k);
        if (k > 0)
            walked += dist(local_point(pc, k - 1), pt);
        if (m == 0 || dist(o->q[m - 1], pt) > 0.0) {
            o->at[m] = walked;
            o->q[m++] = pt;
        }
    }
    m = flatten(o->q, o->at, m);
    if (m == 0) {
        outline_free(o);
        return false;
    }
    o->m = m;
    if (m < 2)
        return true;
    /* The edge ends where its measured length says, to the last digit. */
    o->at[m - 1] = pc->len_total;

    o->blocks = (m - 1 + CUT_BLOCK - 1) / CUT_BLOCK;
    for (int b = 0; b < o->blocks; b++) {
        Vec lo = o->q[b * CUT_BLOCK], hi = lo;
        for (int k = b * CUT_BLOCK + 1; k <= (b + 1) * CUT_BLOCK && k < m; k++) {
            lo.x = fmin(lo.x, o->q[k].x);
            lo.y = fmin(lo.y, o->q[k].y);
            hi.x = fmax(hi.x, o->q[k].x);
            hi.y = fmax(hi.y, o->q[k].y);
        }
        o->lo[b] = (Vec){ lo.x - reach, lo.y - reach };
        o->hi[b] = (Vec){ hi.x + reach, hi.y + reach };
    }
    return true;
}

/* Finds the parts of the stretch a-b that lie closer than `rho` to the edge:
   fills *spans with them in order and returns how many, or -1 when memory
   runs out. */
static int too_close(const Outline *o, Vec a, Vec b, double rho, Span **spans, int *cap)
{
    Seg s = { a, b, a, a, 0.0, 0.0, 0.0 };
    Vec lo = { fmin(a.x, b.x), fmin(a.y, b.y) };
    Vec hi = { fmax(a.x, b.x), fmax(a.y, b.y) };
    int count = 0;
    for (int blk = 0; blk < o->blocks; blk++) {
        if (hi.x < o->lo[blk].x || lo.x > o->hi[blk].x || hi.y < o->lo[blk].y || lo.y > o->hi[blk].y)
            continue;
        for (int k = blk * CUT_BLOCK; k < (blk + 1) * CUT_BLOCK && k + 1 < o->m; k++) {
            Span close = span_too_close(s, o->q[k], o->q[k + 1], rho);
            if (close.lo >= close.hi)
                continue;
            if (!grow(spans, cap, count + 1, sizeof **spans))
                return -1;
            (*spans)[count++] = close;
        }
    }
    if (count > 1)
        qsort(*spans, (size_t)count, sizeof **spans, by_start);
    return count;
}

bool pattern_cut_line(const Pattern *p, int i, CutLine *out)
{
    const Piece *pc = &p->piece[i];
    double w = p->allowance;
    memset(out, 0, sizeof *out);
    if (!(w > 0.0))
        return true;

    bool ok = false;
    int raw_n = 0, span_cap = 0;
    CutBuild build = { out, 0, 0, 0, 0, NULL };
    Seg *raw = NULL;
    Span *spans = NULL;
    Outline edge;
    if (!outline_make(pc, w, &edge))
        return false;
    if (edge.m < 2) {
        /* Too small an edge to have a side to put a cut line on. */
        ok = find_gaps(&build, pc->len_total);
        goto done;
    }
    if (!raw_offset(edge.q, edge.at, edge.m, w, pattern_cut_side(p, i), &raw, &raw_n))
        goto done;

    /* What is left of each shifted stretch once everything closer than the
       allowance to any part of the edge is taken away is the cut line. */
    for (int r = 0; r < raw_n; r++) {
        Seg s = raw[r];
        int count = too_close(&edge, s.a, s.b, w - CUT_SLACK_MM, &spans, &span_cap);
        if (count < 0)
            goto done;
        double from = 0.0;
        Vec e = { s.b.x - s.a.x, s.b.y - s.a.y };
        for (int k = 0; k <= count; k++) {
            double to = k < count ? spans[k].lo : 1.0;
            Vec start = { s.a.x + from * e.x, s.a.y + from * e.y };
            Vec stop = { s.a.x + to * e.x, s.a.y + to * e.y };
            if (to > from && !emit(&build, start, stop, beside(&s, start), beside(&s, stop)))
                goto done;
            if (k < count)
                from = fmax(from, spans[k].hi);
        }
    }
    ok = find_gaps(&build, pc->len_total);

done:
    free(build.covers);
    outline_free(&edge);
    free(raw);
    free(spans);
    if (!ok)
        cut_line_free(out);
    return ok;
}

/* ---- the seam's one cut line --------------------------------------------- */

/* Shortest distance from `p` to the edge, both relative to its piece. */
static double outline_distance(const Outline *o, Vec p)
{
    double best = dist(p, o->q[0]);
    for (int k = 1; k < o->m; k++) {
        Vec a = o->q[k - 1], b = o->q[k];
        double dx = b.x - a.x, dy = b.y - a.y;
        double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / (dx * dx + dy * dy);
        t = fmax(0.0, fmin(1.0, t));
        best = fmin(best, dist(p, (Vec){ a.x + t * dx, a.y + t * dy }));
    }
    return best;
}

/* Whether `p` is on the side of the edge that its cut line takes, going by
   the nearest part of the edge. */
static bool on_cut_side(const Outline *o, int side, Vec p)
{
    double best = -1.0, across = 0.0;
    for (int k = 1; k < o->m; k++) {
        Vec a = o->q[k - 1], b = o->q[k];
        double dx = b.x - a.x, dy = b.y - a.y;
        double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / (dx * dx + dy * dy);
        t = fmax(0.0, fmin(1.0, t));
        double d = dist(p, (Vec){ a.x + t * dx, a.y + t * dy });
        if (best < 0.0 || d < best) {
            best = d;
            across = (p.y - a.y) * dx - (p.x - a.x) * dy;
        }
    }
    return across * side > 0.0;
}

/* How far apart two edges may lie and still be one seam. */
static double seam_tolerance(const Pattern *p)
{
    return fmax(5.0, 0.05 * fmin(p->piece[0].len_total, p->piece[1].len_total));
}

/* Whether neither edge strays from the other by more than the tolerance. */
static bool edges_together(const Pattern *p, const Outline edge[PIECE_COUNT])
{
    double limit = seam_tolerance(p);
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Outline *mine = &edge[i], *other = &edge[1 - i];
        Vec shift = { p->piece[i].offset.x - p->piece[1 - i].offset.x,
                      p->piece[i].offset.y - p->piece[1 - i].offset.y };
        for (int k = 0; k < mine->m; k++) {
            Vec at = { mine->q[k].x + shift.x, mine->q[k].y + shift.y };
            if (outline_distance(other, at) > limit)
                return false;
            if (k + 1 < mine->m) {
                Vec mid = { (mine->q[k].x + mine->q[k + 1].x) / 2.0 + shift.x,
                            (mine->q[k].y + mine->q[k + 1].y) / 2.0 + shift.y };
                if (outline_distance(other, mid) > limit)
                    return false;
            }
        }
    }
    return true;
}

/* A place on a cut line: `t` of the way along the stretch that ends at point
   `seg`, at desk position `pt`. */
typedef struct {
    int seg;
    double t;
    Vec pt;
} Mark;

typedef struct {
    Mark *mark;
    int n, cap;
} Marks;

static bool add_mark(Marks *m, int seg, double t, Vec pt)
{
    if (!grow(&m->mark, &m->cap, m->n + 1, sizeof *m->mark))
        return false;
    m->mark[m->n++] = (Mark){ seg, t, pt };
    return true;
}

static int by_place(const void *a, const void *b)
{
    const Mark *x = a, *y = b;
    if (x->seg != y->seg)
        return x->seg < y->seg ? -1 : 1;
    return (x->t > y->t) - (x->t < y->t);
}

/* The point of the cut line `c`, drawn through the desk positions `pts`,
   nearest to `p`: its distance, the stretch it is on and where, and whether
   it is the very end of a run. */
static double line_nearest(const CutLine *c, const Vec *pts, Vec p, int *seg, double *t, bool *at_end)
{
    double best = -1.0;
    for (int r = 0; r < c->runs; r++)
        for (int k = c->run_start[r] + 1; k < c->run_start[r + 1]; k++) {
            Vec a = pts[k - 1], b = pts[k];
            double dx = b.x - a.x, dy = b.y - a.y;
            double u = ((p.x - a.x) * dx + (p.y - a.y) * dy) / (dx * dx + dy * dy);
            u = fmax(0.0, fmin(1.0, u));
            double d = dist(p, (Vec){ a.x + u * dx, a.y + u * dy });
            if (best < 0.0 || d < best) {
                best = d;
                *seg = k;
                *t = u;
                *at_end = (u == 0.0 && k == c->run_start[r] + 1) ||
                          (u == 1.0 && k == c->run_start[r + 1] - 1);
            }
        }
    return best;
}

/* Marks, on both cut lines, every place where they cross, and on each the
   place level with every end of the other's runs: between two marks a cut
   line stays on one side of the other, and either beside it or beyond it. */
static bool seam_marks(const CutLine line[PIECE_COUNT], Vec *const pts[PIECE_COUNT],
                       Marks marks[PIECE_COUNT])
{
    const CutLine *la = &line[0], *lb = &line[1];
    for (int ra = 0; ra < la->runs; ra++)
        for (int ka = la->run_start[ra] + 1; ka < la->run_start[ra + 1]; ka++) {
            Vec a1 = pts[0][ka - 1], a2 = pts[0][ka];
            Vec da = { a2.x - a1.x, a2.y - a1.y };
            for (int rb = 0; rb < lb->runs; rb++)
                for (int kb = lb->run_start[rb] + 1; kb < lb->run_start[rb + 1]; kb++) {
                    Vec b1 = pts[1][kb - 1], b2 = pts[1][kb];
                    if (fmax(b1.x, b2.x) < fmin(a1.x, a2.x) || fmin(b1.x, b2.x) > fmax(a1.x, a2.x) ||
                        fmax(b1.y, b2.y) < fmin(a1.y, a2.y) || fmin(b1.y, b2.y) > fmax(a1.y, a2.y))
                        continue;
                    Vec db = { b2.x - b1.x, b2.y - b1.y };
                    double det = da.x * db.y - da.y * db.x;
                    if (det == 0.0)
                        continue;
                    double t = ((b1.x - a1.x) * db.y - (b1.y - a1.y) * db.x) / det;
                    double u = ((b1.x - a1.x) * da.y - (b1.y - a1.y) * da.x) / det;
                    if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0)
                        continue;
                    /* The one position goes on both lines, so they join exactly. */
                    Vec at = { a1.x + t * da.x, a1.y + t * da.y };
                    if (!add_mark(&marks[0], ka, t, at) || !add_mark(&marks[1], kb, u, at))
                        return false;
                }
        }
    for (int i = 0; i < PIECE_COUNT; i++) {
        const CutLine *mine = &line[i], *other = &line[1 - i];
        for (int r = 0; r < other->runs; r++)
            for (int end = 0; end < 2; end++) {
                Vec tip = pts[1 - i][end ? other->run_start[r + 1] - 1 : other->run_start[r]];
                int seg = 0;
                double t = 0.0;
                bool at_end = false;
                line_nearest(mine, pts[i], tip, &seg, &t, &at_end);
                Vec a = pts[i][seg - 1], b = pts[i][seg];
                if (!at_end &&
                    !add_mark(&marks[i], seg, t, (Vec){ a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) }))
                    return false;
            }
        if (marks[i].n > 1)
            qsort(marks[i].mark, (size_t)marks[i].n, sizeof *marks[i].mark, by_place);
    }
    return true;
}

/* Stretches of the two pieces' cut lines that are fit to be the seam's: each
   chain an unbroken run of desk positions, all running the way the first
   piece's edge does, with how far along the seam each point is (`key`). */
typedef struct {
    int start, n;
    bool used;
} Chain;

typedef struct {
    Vec *pts;
    double *key;
    int n, cap, key_cap;
    Chain *chain;
    int chains, chain_cap;
} ChainSet;

static bool chain_point(ChainSet *set, Vec at, double key, bool fresh)
{
    if (!grow(&set->pts, &set->cap, set->n + 1, sizeof *set->pts) ||
        !grow(&set->key, &set->key_cap, set->n + 1, sizeof *set->key) ||
        !grow(&set->chain, &set->chain_cap, set->chains + 1, sizeof *set->chain))
        return false;
    if (fresh)
        set->chain[set->chains++] = (Chain){ set->n, 0, false };
    set->pts[set->n] = at;
    set->key[set->n++] = key;
    set->chain[set->chains - 1].n++;
    return true;
}

/* Adds the parts of piece i's cut line that the seam's cut line follows:
   those a full allowance clear of the other piece's edge, on its cut side,
   and not inside the other piece's own cut line. `way` is -1 when the piece's
   edge runs the opposite way to the first piece's. */
static bool seam_chains(const Pattern *p, int i, const CutLine line[PIECE_COUNT],
                        Vec *const pts[PIECE_COUNT], const Marks *marks, const Outline *other_edge,
                        int way, ChainSet *set)
{
    const Piece *pc = &p->piece[i], *oc = &p->piece[1 - i];
    const CutLine *mine = &line[i], *other = &line[1 - i];
    int other_side = pattern_cut_side(p, 1 - i), first = set->chains, span_cap = 0, next = 0;
    Span *spans = NULL;
    Marks here = { NULL, 0, 0 };
    bool ok = false;

    for (int r = 0; r < mine->runs; r++) {
        bool open = false; /* the chain reaches the start of the part in hand */
        for (int k = mine->run_start[r] + 1; k < mine->run_start[r + 1]; k++) {
            Vec a = pts[i][k - 1], b = pts[i][k];
            double ka = way * (mine->beside[k - 1] - pc->len_before);
            double kb = way * (mine->beside[k] - pc->len_before);
            /* Where this stretch comes within the allowance of the other edge. */
            int count = too_close(other_edge, (Vec){ a.x - oc->offset.x, a.y - oc->offset.y },
                                  (Vec){ b.x - oc->offset.x, b.y - oc->offset.y },
                                  p->allowance - CUT_SLACK_MM, &spans, &span_cap);
            if (count < 0)
                goto done;
            /* Everywhere along it that something may change. */
            here.n = 0;
            if (!add_mark(&here, k, 0.0, a) || !add_mark(&here, k, 1.0, b))
                goto done;
            for (int j = 0; j < count; j++)
                for (int end = 0; end < 2; end++) {
                    double t = end ? spans[j].hi : spans[j].lo;
                    if (!add_mark(&here, k, t, (Vec){ a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) }))
                        goto done;
                }
            while (next < marks->n && marks->mark[next].seg < k)
                next++;
            for (; next < marks->n && marks->mark[next].seg == k; next++)
                if (!add_mark(&here, k, marks->mark[next].t, marks->mark[next].pt))
                    goto done;
            qsort(here.mark, (size_t)here.n, sizeof *here.mark, by_place);

            for (int j = 1; j < here.n; j++) {
                Mark from = here.mark[j - 1], to = here.mark[j];
                if (dist(from.pt, to.pt) < 1e-6)
                    continue;
                double t = (from.t + to.t) / 2.0;
                Vec mid = { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
                bool keep = true;
                for (int q = 0; q < count && keep; q++)
                    keep = !(spans[q].lo < t && t < spans[q].hi);
                keep = keep && on_cut_side(other_edge, other_side,
                                           (Vec){ mid.x - oc->offset.x, mid.y - oc->offset.y });
                if (keep) {
                    int seg = 0;
                    double u = 0.0;
                    bool at_end = false;
                    double away = line_nearest(other, pts[1 - i], mid, &seg, &u, &at_end);
                    if (away <= 1e-6) {
                        /* The two cut lines lie on top of each other here:
                           the first piece's stands for both. */
                        keep = i == 0;
                    } else if (!at_end) {
                        Vec n1 = pts[1 - i][seg - 1], n2 = pts[1 - i][seg];
                        Vec near = { n1.x + u * (n2.x - n1.x), n1.y + u * (n2.y - n1.y) };
                        keep = ((mid.y - near.y) * (n2.x - n1.x) - (mid.x - near.x) * (n2.y - n1.y)) *
                                   other_side > 0.0;
                    }
                }
                if (!keep) {
                    open = false;
                    continue;
                }
                if (!open && !chain_point(set, from.pt, ka + from.t * (kb - ka), true))
                    goto done;
                if (!chain_point(set, to.pt, ka + to.t * (kb - ka), false))
                    goto done;
                open = true;
            }
        }
    }
    /* Turn round the chains of an edge that runs the other way. */
    for (int c = first; way < 0 && c < set->chains; c++) {
        Chain *ch = &set->chain[c];
        for (int lo = ch->start, hi = ch->start + ch->n - 1; lo < hi; lo++, hi--) {
            Vec pt = set->pts[lo];
            double key = set->key[lo];
            set->pts[lo] = set->pts[hi];
            set->key[lo] = set->key[hi];
            set->pts[hi] = pt;
            set->key[hi] = key;
        }
    }
    ok = true;

done:
    free(spans);
    free(here.mark);
    return ok;
}

/* A chain and how far along the seam it starts, for putting chains in order. */
typedef struct {
    double key;
    int chain;
} Place;

static int by_key(const void *a, const void *b)
{
    double x = ((const Place *)a)->key, y = ((const Place *)b)->key;
    return (x > y) - (x < y);
}

static bool seam_point(CutBuild *build, Vec at, double beside, bool fresh)
{
    CutLine *c = build->line;
    if (!grow(&c->pts, &build->cap, c->n + 1, sizeof *c->pts) ||
        !grow(&c->beside, &build->beside_cap, c->n + 1, sizeof *c->beside) ||
        !grow(&c->run_start, &build->run_cap, c->runs + 2, sizeof *c->run_start))
        return false;
    if (fresh)
        c->run_start[c->runs++] = c->n;
    c->beside[c->n] = beside;
    c->pts[c->n++] = at;
    c->run_start[c->runs] = c->n;
    return true;
}

bool pattern_seam_cut_line(const Pattern *p, const CutLine line[PIECE_COUNT], CutLine *out)
{
    const Piece *first = &p->piece[0], *second = &p->piece[1];
    double w = p->allowance;
    memset(out, 0, sizeof *out);
    if (!(w > 0.0) || !pattern_matched(p) || line[0].n == 0 || line[1].n == 0)
        return false;

    bool ok = false;
    Outline edge[PIECE_COUNT];
    Vec *pts[PIECE_COUNT] = { NULL, NULL };
    Marks marks[PIECE_COUNT] = { { NULL, 0, 0 }, { NULL, 0, 0 } };
    ChainSet set = { NULL, NULL, 0, 0, 0, NULL, 0, 0 };
    CutBuild build = { out, 0, 0, 0, 0, NULL };
    Place *order = NULL;
    memset(edge, 0, sizeof edge);
    for (int i = 0; i < PIECE_COUNT; i++)
        if (!outline_make(&p->piece[i], w, &edge[i]) || edge[i].m < 2)
            goto done;
    if (!edges_together(p, edge))
        goto done;

    /* Both cut lines as they lie on the desk. */
    for (int i = 0; i < PIECE_COUNT; i++) {
        pts[i] = malloc((size_t)line[i].n * sizeof *pts[i]);
        if (!pts[i])
            goto done;
        for (int k = 0; k < line[i].n; k++)
            pts[i][k] = (Vec){ line[i].pts[k].x + p->piece[i].offset.x,
                               line[i].pts[k].y + p->piece[i].offset.y };
    }
    /* Which way the second edge runs along the first. */
    Vec a0 = piece_point(first, 0), a1 = piece_point(first, first->n - 1);
    Vec b0 = piece_point(second, 0), b1 = piece_point(second, second->n - 1);
    int way = dist(a0, b0) + dist(a1, b1) <= dist(a0, b1) + dist(a1, b0) ? 1 : -1;
    if (!seam_marks(line, pts, marks) ||
        !seam_chains(p, 0, line, pts, &marks[0], &edge[1], 1, &set) ||
        !seam_chains(p, 1, line, pts, &marks[1], &edge[0], way, &set) || set.chains == 0)
        goto done;

    order = malloc((size_t)set.chains * sizeof *order);
    if (!order)
        goto done;
    for (int c = 0; c < set.chains; c++)
        order[c] = (Place){ set.key[set.chain[c].start], c };
    qsort(order, (size_t)set.chains, sizeof *order, by_key);

    /* Start from the chain nearest the start of the seam and carry on with
       whichever chain starts where the last one stopped, which is where the
       two cut lines cross; what cannot be reached that way starts a run of
       its own. */
    for (int left = set.chains; left > 0;) {
        int next = 0;
        while (set.chain[order[next].chain].used)
            next++;
        for (bool fresh = true; next >= 0;) {
            Chain *ch = &set.chain[order[next].chain];
            for (int k = fresh ? 0 : 1; k < ch->n; k++) {
                Vec at = set.pts[ch->start + k];
                if ((fresh && k == 0) || dist(out->pts[out->n - 1], at) >= 1e-6)
                    if (!seam_point(&build, at, set.key[ch->start + k] + first->len_before,
                                    fresh && k == 0))
                        goto done;
            }
            ch->used = true;
            left--;
            fresh = false;
            next = -1;
            for (int c = 0; c < set.chains && next < 0; c++) {
                const Chain *then = &set.chain[order[c].chain];
                if (!then->used && dist(out->pts[out->n - 1], set.pts[then->start]) <= CUT_JOIN_MM)
                    next = c;
            }
        }
    }
    out->whole = out->runs == 1;
    ok = true;

done:
    free(order);
    free(set.pts);
    free(set.key);
    free(set.chain);
    for (int i = 0; i < PIECE_COUNT; i++) {
        free(pts[i]);
        free(marks[i].mark);
        outline_free(&edge[i]);
    }
    if (!ok)
        cut_line_free(out);
    return ok;
}

/* Unit direction in which piece i's notch is carried out to its cut line,
   for the pair of notches at edge points `notch` of their pieces. */
static Vec carry_direction(const Pattern *p, int i, const int notch[PIECE_COUNT])
{
    Vec n[PIECE_COUNT];
    for (int k = 0; k < PIECE_COUNT; k++) {
        Vec normal = normal_at(&p->piece[k], notch[k]);
        int side = pattern_cut_side(p, k);
        n[k] = (Vec){ normal.x * side, normal.y * side };
    }
    /* cos of a twelfth of a turn */
    if (n[0].x * n[1].x + n[0].y * n[1].y < 0.8660254037844387)
        return n[i];
    Vec sum = { n[0].x + n[1].x, n[0].y + n[1].y };
    double len = hypot(sum.x, sum.y);
    return (Vec){ sum.x / len, sum.y / len };
}

/* Carries piece i's notch, at `from` in the cut line's own coordinates, out
   to the cut line `c`, which is known to pass the notch. `notch` gives the
   edge points of the notch and of the one it pairs with. `limit` is the
   furthest the line may be from the notch for its nearest point to do when
   the way out misses it; *slipped, if asked for, says that it did. */
static bool carry_out(const Pattern *p, int i, const CutLine *c, const int notch[PIECE_COUNT],
                      Vec from, double limit, Vec *at, Vec *tick, bool *slipped)
{
    Vec dir = carry_direction(p, i, notch);

    /* The first place the cut line crosses the way out from the notch. */
    double reach = -1.0;
    for (int r = 0; r < c->runs; r++)
        for (int k = c->run_start[r] + 1; k < c->run_start[r + 1]; k++) {
            Vec a = c->pts[k - 1];
            Vec e = { c->pts[k].x - a.x, c->pts[k].y - a.y };
            Vec g = { a.x - from.x, a.y - from.y };
            double det = dir.x * e.y - dir.y * e.x;
            if (det == 0.0)
                continue;
            double t = (g.x * e.y - g.y * e.x) / det;
            double s = (g.x * dir.y - g.y * dir.x) / det;
            double slack = 1e-6 / hypot(e.x, e.y);
            if (t > 0.0 && s >= -slack && s <= 1.0 + slack && (reach < 0.0 || t < reach))
                reach = t;
        }
    if (slipped)
        *slipped = reach < 0.0;
    if (reach >= 0.0) {
        *at = (Vec){ from.x + reach * dir.x, from.y + reach * dir.y };
    } else {
        /* The way out can slip just past the end of the cut line when the
           notch is at the end of its edge: the line's nearest point will do
           if that is no further off than the line should be. */
        double away = cut_line_closest(c, from, at, NULL, NULL);
        if (away < 0.0 || away > limit)
            return false;
    }
    Vec seam_tick = tick_at(p, i, notch);
    double sign = seam_tick.x * dir.x + seam_tick.y * dir.y >= 0.0 ? 1.0 : -1.0;
    *tick = (Vec){ dir.x * sign, dir.y * sign };
    return true;
}

/* pattern_cut_notch for the notch at edge point notch[i], `along` the edge,
   which pairs with the other piece's notch at notch[1 - i]. */
static bool cut_notch_at(const Pattern *p, int i, const CutLine *c, const int notch[PIECE_COUNT],
                         double along, Vec *at, Vec *tick)
{
    const Piece *pc = &p->piece[i];
    /* A notch in a stretch of edge with no cut line beside it has nowhere to
       be carried out to. */
    for (int g = 0; g < c->gaps; g++)
        if ((along > c->gap[g].from || c->gap[g].from <= 0.0) &&
            (along < c->gap[g].to || c->gap[g].to >= pc->len_total))
            return false;
    return c->n > 0 &&
           carry_out(p, i, c, notch, local_point(pc, notch[i]), p->allowance * 1.02, at, tick, NULL);
}

/* pattern_seam_notch for the pair of notches at edge points `notch`, the
   first piece's being `along` its edge. *slipped, if asked for, says the way
   out from the notch missed the line, so that the mark is the line's nearest
   point instead. */
static bool seam_notch_at(const Pattern *p, int i, const CutLine *seam, const int notch[PIECE_COUNT],
                          double along, Vec *at, Vec *tick, bool *slipped)
{
    /* The seam's cut line has to come past the notch. */
    bool beside = false;
    for (int r = 0; r < seam->runs && !beside; r++)
        for (int k = seam->run_start[r] + 1; k < seam->run_start[r + 1] && !beside; k++)
            beside = fmin(seam->beside[k - 1], seam->beside[k]) <= along + 1e-6 &&
                     fmax(seam->beside[k - 1], seam->beside[k]) >= along - 1e-6;
    return beside && carry_out(p, i, seam, notch, piece_point(&p->piece[i], notch[i]),
                               p->allowance * 1.02 + seam_tolerance(p), at, tick, slipped);
}

bool pattern_cut_notch(const Pattern *p, int i, const CutLine *c, Vec *at, Vec *tick)
{
    const int notch[PIECE_COUNT] = { p->piece[0].notch, p->piece[1].notch };
    return cut_notch_at(p, i, c, notch, p->piece[i].len_before, at, tick);
}

bool pattern_seam_notch(const Pattern *p, int i, const CutLine *seam, Vec *at, Vec *tick)
{
    const int notch[PIECE_COUNT] = { p->piece[0].notch, p->piece[1].notch };
    return seam_notch_at(p, i, seam, notch, p->piece[0].len_before, at, tick, NULL);
}

void pattern_pair_check(const Pattern *p, int k, const CutLine line[PIECE_COUNT], const CutLine *seam,
                        PairCheck *out)
{
    const int notch[PIECE_COUNT] = { notch_point(&p->piece[0], k), notch_point(&p->piece[1], k) };
    memset(out, 0, sizeof *out);
    out->on_cut = p->allowance > 0.0;
    bool together = dist(piece_point(&p->piece[0], notch[0]), piece_point(&p->piece[1], notch[1])) <
                    MATCH_EPS_MM;
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &p->piece[i];
        bool own = !seam, slipped = false;
        if (!out->on_cut) {
            out->marked[i] = true;
            out->mark[i] = piece_point(pc, notch[i]);
            out->tick[i] = tick_at(p, i, notch);
            continue;
        }
        if (seam) {
            out->marked[i] = seam_notch_at(p, i, seam, notch, notch_along(&p->piece[0], k),
                                           &out->mark[i], &out->tick[i], &slipped);
            /* The seam's cut line can stop short of a notch, as it does at
               an end where one edge runs on past the other. Its end would
               then stand in for the notch's mark, and for the other notch's
               too, as if the two met there. A notch the line does not come
               past, or passes only with an end that is not square off the
               notch, is carried out to its own piece's cut line instead.
               Two notches on one spot go out together, so need none of this. */
            if (!together && !out->marked[i]) {
                own = true;
            } else if (!together && slipped) {
                Vec from = piece_point(pc, notch[i]), t = tangent_at(pc, notch[i]);
                own = fabs((out->mark[i].x - from.x) * t.x + (out->mark[i].y - from.y) * t.y) >
                      0.02 * p->allowance;
            }
        }
        if (own) {
            Vec at = { 0.0, 0.0 };
            out->marked[i] = cut_notch_at(p, i, &line[i], notch, notch_along(pc, k), &at, &out->tick[i]);
            out->mark[i] = (Vec){ at.x + pc->offset.x, at.y + pc->offset.y };
        }
    }
    out->state = PAIR_UNMARKED;
    if (out->marked[0] && out->marked[1]) {
        out->gap = dist(out->mark[0], out->mark[1]);
        out->state = out->gap < MATCH_EPS_MM ? PAIR_MEETS : PAIR_APART;
    }
}

double cut_line_length(const CutLine *c)
{
    double total = 0.0;
    for (int r = 0; r < c->runs; r++)
        for (int k = c->run_start[r] + 1; k < c->run_start[r + 1]; k++)
            total += dist(c->pts[k - 1], c->pts[k]);
    return total;
}

double cut_line_closest(const CutLine *c, Vec p, Vec *at, int *run, double *along)
{
    double best = -1.0;
    for (int r = 0; r < c->runs; r++) {
        double walked = 0.0;
        for (int k = c->run_start[r] + 1; k < c->run_start[r + 1]; k++) {
            Vec a = c->pts[k - 1], b = c->pts[k];
            double dx = b.x - a.x, dy = b.y - a.y;
            double len2 = dx * dx + dy * dy;
            double t = len2 > 0.0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2 : 0.0;
            t = fmax(0.0, fmin(1.0, t));
            Vec near = { a.x + t * dx, a.y + t * dy };
            double d = dist(p, near);
            if (best < 0.0 || d < best) {
                best = d;
                if (at)
                    *at = near;
                if (run)
                    *run = r;
                if (along)
                    *along = walked + t * sqrt(len2);
            }
            walked += sqrt(len2);
        }
    }
    return best;
}
