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
    for (int i = 1; i < pc->n; i++) {
        total += dist(pc->pts[i - 1], pc->pts[i]);
        if (i == pc->notch)
            before = total;
    }
    pc->len_total = total;
    pc->len_before = before;
    pc->len_after = total - before;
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

Vec piece_notch_normal(const Piece *pc)
{
    Vec t = tangent_at(pc, pc->notch);
    return (Vec){ -t.y, t.x };
}

Vec pattern_notch_tick(const Pattern *p, int i)
{
    Vec first = piece_notch_normal(&p->piece[0]);
    if (i == 0)
        return first;
    /* The second tick takes whichever side of its own edge points away from
       the first tick. */
    Vec n = piece_notch_normal(&p->piece[1]);
    if (n.x * first.x + n.y * first.y >= 0.0)
        return (Vec){ -n.x, -n.y };
    return n;
}

Vec piece_end_direction(const Piece *pc, int end)
{
    return tangent_at(pc, end ? pc->n - 1 : 0);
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
