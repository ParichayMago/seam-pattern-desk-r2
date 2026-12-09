/* Model checks for the seam pattern desk; run with `make test`. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "pattern.h"

static int failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define NEAR(a, b, tol) CHECK(fabs((a) - (b)) <= (tol))

static const char *fixture_path = "fixtures/pocket.json";

static void expect_rejected(const char *json, const char *needle)
{
    Pattern p;
    char *err = NULL;
    bool ok = pattern_parse(json, &p, &err);
    if (ok) {
        failures++;
        fprintf(stderr, "accepted but should be rejected: %s\n", json);
        pattern_free(&p);
    } else if (!err || !strstr(err, needle)) {
        failures++;
        fprintf(stderr, "wrong error for %s\n  got: %s\n  want it to mention: %s\n", json,
                err ? err : "(none)", needle);
    }
    free(err);
}

static void test_json(void)
{
    char *err = NULL;
    JVal *v = json_parse(" {\"a\": [1, -2.5e1, true, null, \"x\\u00e9\\n\"], \"b\": {}} ", &err);
    CHECK(v && !err);
    if (v) {
        const JVal *a = json_get(v, "a");
        CHECK(a && a->type == J_ARR && a->count == 5);
        if (a && a->count == 5) {
            CHECK(a->items[0]->num == 1.0);
            CHECK(a->items[1]->num == -25.0);
            CHECK(a->items[2]->type == J_BOOL && a->items[2]->boolean);
            CHECK(a->items[3]->type == J_NULL);
            CHECK(!strcmp(a->items[4]->str, "x\xC3\xA9\n"));
        }
        CHECK(json_get(v, "b") && json_get(v, "b")->type == J_OBJ);
        CHECK(json_get(v, "missing") == NULL);
        json_free(v);
    }

    v = json_parse("[0.1, 12.34, 1e-3]", &err);
    CHECK(v != NULL);
    if (v) {
        CHECK(v->items[0]->num == 0.1);
        CHECK(v->items[1]->num == 12.34);
        CHECK(v->items[2]->num == 0.001);
        json_free(v);
    }

    static const char *bad[] = { "", "{", "[1,]", "{\"a\" 1}", "[1] x", "\"open", "[01x]", "nul",
                                 "{\"a\":1,}", "[1.]", "[\"\\q\"]" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        err = NULL;
        v = json_parse(bad[i], &err);
        CHECK(v == NULL);
        CHECK(err != NULL);
        json_free(v);
        free(err);
    }
}

static void test_fixture(void)
{
    Pattern p;
    char *err = NULL;
    bool ok = pattern_load(fixture_path, &p, &err);
    if (!ok) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    const Piece *facing = &p.piece[0], *bag = &p.piece[1];
    CHECK(!strcmp(facing->name, "Pocket facing"));
    CHECK(!strcmp(bag->name, "Pocket bag"));
    CHECK(facing->n == 5 && bag->n == 5);
    CHECK(facing->notch == 2 && bag->notch == 2);

    /* Lengths worked out by hand from the fixture's points. */
    double f_before = hypot(18, 6) + hypot(13, 14);
    double f_after = hypot(9, 19) + hypot(5, 23);
    double b_before = hypot(17, 7) + hypot(14, 15);
    double b_after = hypot(11, 19) + hypot(6, 23);
    NEAR(facing->len_before, f_before, 1e-9);
    NEAR(facing->len_after, f_after, 1e-9);
    NEAR(facing->len_total, f_before + f_after, 1e-9);
    NEAR(bag->len_before, b_before, 1e-9);
    NEAR(bag->len_after, b_after, 1e-9);
    NEAR(facing->len_total, 82.64, 0.01);
    NEAR(bag->len_total, 84.62, 0.01);

    /* Laid out apart, tops level, not overlapping. */
    Vec lo0, hi0, lo1, hi1;
    piece_bounds(facing, &lo0, &hi0);
    piece_bounds(bag, &lo1, &hi1);
    CHECK(lo1.x > hi0.x + 10.0);
    NEAR(lo0.y, lo1.y, 1e-9);
    CHECK(!pattern_matched(&p));
    CHECK(pattern_notch_gap(&p) > 50.0);

    /* Snapping: only inside the radius, and then exactly onto the notch. */
    Vec start = bag->offset;
    Vec target = { piece_notch(facing).x - bag->pts[bag->notch].x,
                   piece_notch(facing).y - bag->pts[bag->notch].y };
    bool snapped = true;
    Vec far = pattern_snap(&p, 1, (Vec){ target.x + 5.0, target.y }, 2.0, &snapped);
    CHECK(!snapped);
    NEAR(far.x, target.x + 5.0, 1e-12);
    Vec near = pattern_snap(&p, 1, (Vec){ target.x + 1.2, target.y - 1.2 }, 2.0, &snapped);
    CHECK(snapped);
    NEAR(near.x, target.x, 1e-12);
    NEAR(near.y, target.y, 1e-12);
    CHECK(bag->offset.x == start.x && bag->offset.y == start.y);

    /* Matching moves only the chosen piece. */
    Vec facing_before = facing->offset;
    pattern_match_notches(&p, 1);
    CHECK(pattern_matched(&p));
    NEAR(pattern_notch_gap(&p), 0.0, 1e-12);
    CHECK(facing->offset.x == facing_before.x && facing->offset.y == facing_before.y);
    NEAR(piece_notch(bag).x, piece_notch(facing).x, 1e-12);

    pattern_default_layout(&p);
    Vec bag_before = bag->offset;
    pattern_match_notches(&p, 0);
    CHECK(pattern_matched(&p));
    CHECK(bag->offset.x == bag_before.x && bag->offset.y == bag_before.y);

    /* A tenth of a millimetre off is no longer a match. */
    p.piece[0].offset.x += 0.1;
    CHECK(!pattern_matched(&p));

    pattern_default_layout(&p);
    CHECK(p.piece[1].offset.x == start.x && p.piece[1].offset.y == start.y);
    pattern_free(&p);
}

static void test_geometry(void)
{
    Pattern p;
    char *err = NULL;
    const char *json = "{\"pieces\":["
                       "{\"name\":\"A\",\"edge\":[[0,0],[10,0],[10,0],[10,10]],\"notch_vertex\":1},"
                       "{\"edge\":[[5,5],[5,25]],\"notch_vertex\":0}]}";
    bool ok = pattern_parse(json, &p, &err);
    CHECK(ok);
    if (!ok) {
        fprintf(stderr, "  %s\n", err ? err : "?");
        free(err);
        return;
    }
    Piece *a = &p.piece[0], *b = &p.piece[1];
    CHECK(!strcmp(b->name, "Piece 2"));
    NEAR(a->len_total, 20.0, 1e-12);
    NEAR(a->len_before, 10.0, 1e-12);
    NEAR(b->len_before, 0.0, 1e-12);
    NEAR(b->len_after, 20.0, 1e-12);

    a->offset = (Vec){ 100.0, 50.0 };
    NEAR(piece_distance(a, (Vec){ 105.0, 47.0 }), 3.0, 1e-12);  /* above the first leg */
    NEAR(piece_distance(a, (Vec){ 113.0, 55.0 }), 3.0, 1e-12);  /* beside the second leg */
    NEAR(piece_distance(a, (Vec){ 97.0, 46.0 }), 5.0, 1e-12);   /* off the start corner */
    NEAR(piece_distance(a, (Vec){ 110.0, 64.0 }), 4.0, 1e-12);  /* past the end */

    /* Corner notch with a repeated point: the normal bisects the corner. */
    Vec n = piece_notch_normal(a);
    NEAR(hypot(n.x, n.y), 1.0, 1e-12);
    NEAR(n.x, -sqrt(0.5), 1e-12);
    NEAR(n.y, sqrt(0.5), 1e-12);
    Vec d0 = piece_end_direction(a, 0), d1 = piece_end_direction(a, 1);
    NEAR(d0.x, 1.0, 1e-12);
    NEAR(d0.y, 0.0, 1e-12);
    NEAR(d1.x, 0.0, 1e-12);
    NEAR(d1.y, 1.0, 1e-12);

    /* Default layout normalises pieces that do not start at the origin. */
    pattern_default_layout(&p);
    Vec lo, hi;
    piece_bounds(b, &lo, &hi);
    NEAR(lo.y, 0.0, 1e-12);
    NEAR(lo.x, 10.0 + 30.0, 1e-12);
    pattern_free(&p);

    /* Other units are converted to millimetres. */
    ok = pattern_parse("{\"units\":\"cm\",\"pieces\":["
                       "{\"edge\":[[0,0],[1,0]],\"notch_vertex\":1},"
                       "{\"edge\":[[0,0],[0,2.5]],\"notch_vertex\":1}]}",
                       &p, &err);
    CHECK(ok);
    if (ok) {
        NEAR(p.piece[0].len_total, 10.0, 1e-12);
        NEAR(p.piece[1].len_total, 25.0, 1e-12);
        pattern_free(&p);
    }
    free(err);
}

static double dot(Vec a, Vec b)
{
    return a.x * b.x + a.y * b.y;
}

static void test_flip(void)
{
    Pattern p;
    char *err = NULL;
    if (!pattern_load(fixture_path, &p, &err)) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    Piece *facing = &p.piece[0], *bag = &p.piece[1];
    Vec facing_notch = piece_notch(facing);
    Vec facing_offset = facing->offset;
    double total = bag->len_total, before = bag->len_before;

    /* Turning the bag over mirrors it left to right about its own notch and
       lands that notch on the facing's notch, wherever the bag was. */
    CHECK(!pattern_matched(&p));
    pattern_flip(&p, 1);
    CHECK(bag->flipped && !facing->flipped);
    CHECK(pattern_matched(&p));
    NEAR(pattern_notch_gap(&p), 0.0, 1e-12);
    CHECK(facing->offset.x == facing_offset.x && facing->offset.y == facing_offset.y);
    for (int i = 0; i < bag->n; i++) {
        Vec q = piece_point(bag, i);
        NEAR(q.x - facing_notch.x, -(bag->pts[i].x - bag->pts[bag->notch].x), 1e-12);
        NEAR(q.y - facing_notch.y, bag->pts[i].y - bag->pts[bag->notch].y, 1e-12);
    }
    /* The bag's first point was up and to the left of its notch; now up and right. */
    CHECK(piece_point(bag, 0).x > facing_notch.x && piece_point(bag, 0).y < facing_notch.y);
    CHECK(piece_point(bag, bag->n - 1).x < facing_notch.x);
    NEAR(bag->len_total, total, 0.0);
    NEAR(bag->len_before, before, 0.0);

    /* Grabbing and measuring follow the turned-over shape. */
    Vec mid = { (piece_point(bag, 0).x + piece_point(bag, 1).x) / 2.0,
                (piece_point(bag, 0).y + piece_point(bag, 1).y) / 2.0 };
    NEAR(piece_distance(bag, mid), 0.0, 1e-12);
    Vec old_mid = { facing_notch.x - (mid.x - facing_notch.x), mid.y };
    CHECK(piece_distance(bag, old_mid) > 5.0);
    Vec lo, hi;
    piece_bounds(bag, &lo, &hi);
    NEAR(hi.x, piece_point(bag, 0).x, 1e-12);
    NEAR(lo.x, piece_point(bag, bag->n - 1).x, 1e-12);
    Vec d = piece_end_direction(bag, 0);
    CHECK(d.x < 0.0 && d.y > 0.0);

    /* Moving the turned-over bag away and matching again keeps it turned over. */
    bag->offset.x += 40.0;
    CHECK(!pattern_matched(&p));
    Vec want = pattern_snap(&p, 1, bag->offset, 100.0, NULL);
    bag->offset = want;
    CHECK(pattern_matched(&p) && bag->flipped);

    /* Turning it back restores the original shape exactly. */
    pattern_flip(&p, 1);
    CHECK(!bag->flipped && pattern_matched(&p));
    for (int i = 0; i < bag->n; i++) {
        Vec q = piece_point(bag, i);
        NEAR(q.x - facing_notch.x, bag->pts[i].x - bag->pts[bag->notch].x, 1e-12);
    }

    /* Either piece can be turned; the one turned is the one that moves. */
    pattern_default_layout(&p);
    Vec bag_offset = bag->offset;
    pattern_flip(&p, 0);
    CHECK(facing->flipped && !bag->flipped && pattern_matched(&p));
    CHECK(bag->offset.x == bag_offset.x && bag->offset.y == bag_offset.y);

    /* The two notch ticks are square to their own edges and never point
       within a quarter turn of each other, whichever pieces are turned over. */
    for (int combo = 0; combo < 4; combo++) {
        facing->flipped = combo & 1;
        bag->flipped = (combo & 2) != 0;
        Vec t0 = pattern_notch_tick(&p, 0), t1 = pattern_notch_tick(&p, 1);
        Vec n0 = piece_notch_normal(facing), n1 = piece_notch_normal(bag);
        NEAR(hypot(t0.x, t0.y), 1.0, 1e-12);
        NEAR(hypot(t1.x, t1.y), 1.0, 1e-12);
        NEAR(fabs(dot(t0, n0)), 1.0, 1e-12);
        NEAR(fabs(dot(t1, n1)), 1.0, 1e-12);
        CHECK(dot(t0, t1) <= 0.0);
    }

    /* Laying out afresh turns both pieces back the right way up. */
    pattern_default_layout(&p);
    CHECK(!facing->flipped && !bag->flipped);
    CHECK(facing->offset.x == facing_offset.x && bag->offset.x == bag_offset.x);
    pattern_free(&p);

    /* Edges that run in opposite directions through the notch: the ticks
       still take opposite sides. */
    bool ok = pattern_parse("{\"pieces\":["
                            "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                            "{\"edge\":[[55,0],[30,0],[0,0]],\"notch_vertex\":1}]}",
                            &p, &err);
    CHECK(ok);
    if (ok) {
        NEAR(dot(pattern_notch_tick(&p, 0), pattern_notch_tick(&p, 1)), -1.0, 1e-12);
        pattern_flip(&p, 1);
        NEAR(dot(pattern_notch_tick(&p, 0), pattern_notch_tick(&p, 1)), -1.0, 1e-12);
        NEAR(piece_point(&p.piece[1], 0).x, piece_notch(&p.piece[0]).x - 25.0, 1e-12);
        pattern_free(&p);
    }
    free(err);
}

static bool parse_or_fail(const char *json, Pattern *p)
{
    char *err = NULL;
    if (pattern_parse(json, p, &err))
        return true;
    failures++;
    fprintf(stderr, "could not parse %s: %s\n", json, err ? err : "?");
    free(err);
    return false;
}

/* Checks piece i's cut line against what a cut line is: every point of it one
   allowance from the edge (corners are rounded by a polygon that may stand out
   by under 1%), and every stretch of the edge's shifted copy that keeps its
   distance present in it. Returns the cut line's length, or -1 on failure. */
static double check_cut_line(const Pattern *p, int i, int want_runs)
{
    const Piece *pc = &p->piece[i];
    double w = p->allowance;
    CutLine c;
    if (!pattern_cut_line(p, i, &c)) {
        failures++;
        fprintf(stderr, "no cut line for piece %d\n", i);
        return -1.0;
    }
    if (want_runs >= 0)
        CHECK(c.runs == want_runs);
    if (c.runs != 1)
        CHECK(!c.whole);
    /* Its gaps are stretches of the edge, in order, apart from each other,
       and there are none exactly when the line is whole. */
    CHECK(c.whole == (c.n > 0 && c.gaps == 0));
    for (int g = 0; g < c.gaps; g++) {
        CHECK(c.gap[g].from >= 0.0 && c.gap[g].to <= pc->len_total);
        CHECK(c.gap[g].to - c.gap[g].from > 0.01);
        if (g > 0)
            CHECK(c.gap[g].from > c.gap[g - 1].to);
        /* A gap ends where the cut line takes up again: the cut line comes
           to one allowance from that point of the edge, and no nearer. */
        for (int end = 0; end < 2 && c.n > 0; end++) {
            double along = end ? c.gap[g].to : c.gap[g].from;
            Vec at;
            if (along <= 0.0 || along >= pc->len_total)
                continue;
            CHECK(piece_stretch(pc, along, along, &at, 1) == 1);
            double away = cut_line_closest(&c, (Vec){ at.x - pc->offset.x, at.y - pc->offset.y },
                                           NULL, NULL, NULL);
            CHECK(away >= w - 1e-6 && away <= w * 1.009 + 1e-6);
        }
    }
    CHECK(c.runs == 0 || c.run_start[c.runs] == c.n);

    int bad = 0;
    for (int r = 0; r < c.runs; r++) {
        CHECK(c.run_start[r + 1] - c.run_start[r] >= 2);
        for (int k = c.run_start[r] + 1; k < c.run_start[r + 1]; k++)
            for (int step = 0; step <= 8; step++) {
                double t = step / 8.0;
                Vec at = { pc->offset.x + c.pts[k - 1].x + t * (c.pts[k].x - c.pts[k - 1].x),
                           pc->offset.y + c.pts[k - 1].y + t * (c.pts[k].y - c.pts[k - 1].y) };
                double d = piece_distance(pc, at);
                if (d < w - 1e-6 || d > w * 1.009 + 0.011)
                    bad++;
            }
    }
    CHECK(bad == 0);

    /* Walk the edge's shifted copy and see that the cut line has exactly the
       parts of it that stay a full allowance from the whole edge. */
    int side = pattern_cut_side(p, i), missing = 0, extra = 0, mismarked = 0;
    double walked = 0.0;
    for (int k = 1; k < pc->n; walked += hypot(piece_point(pc, k).x - piece_point(pc, k - 1).x,
                                               piece_point(pc, k).y - piece_point(pc, k - 1).y),
             k++) {
        Vec a = piece_point(pc, k - 1), b = piece_point(pc, k);
        double len = hypot(b.x - a.x, b.y - a.y);
        if (len == 0.0)
            continue;
        Vec n = { -(b.y - a.y) / len * side, (b.x - a.x) / len * side };
        for (int step = 0; step <= 40; step++) {
            double t = step / 40.0;
            Vec at = { a.x + t * (b.x - a.x) + w * n.x, a.y + t * (b.y - a.y) + w * n.y };
            double clear = piece_distance(pc, at);
            double gap = cut_line_closest(&c, (Vec){ at.x - pc->offset.x, at.y - pc->offset.y },
                                          NULL, NULL, NULL);
            if (clear >= w - 1e-9 && !(gap >= 0.0 && gap < 0.011))
                missing++;
            if (clear < w - 0.02 && gap >= 0.0 && gap < 1e-4)
                extra++;
            /* Where the cut line runs square off the edge there is no gap. */
            for (int g = 0; g < c.gaps; g++)
                if (clear >= w - 1e-9 && walked + t * len > c.gap[g].from + 0.02 &&
                    walked + t * len < c.gap[g].to - 0.02)
                    mismarked++;
        }
    }
    CHECK(missing == 0);
    CHECK(extra == 0);
    CHECK(mismarked == 0);

    double length = cut_line_length(&c);
    cut_line_free(&c);
    return length;
}

/* Both pieces a quarter circle of radius 200 mm drawn with `steps` segments,
   with ten ripples of the given height along it. False if memory runs out. */
static bool curve_pattern(Pattern *p, int steps, double ripple)
{
    memset(p, 0, sizeof *p);
    for (int i = 0; i < PIECE_COUNT; i++) {
        Piece *pc = &p->piece[i];
        pc->n = steps + 1;
        pc->notch = steps / 2;
        pc->pts = calloc((size_t)steps + 1, sizeof *pc->pts);
        if (!pc->pts)
            return false;
        for (int k = 0; k <= steps; k++) {
            double angle = acos(0.0) * k / steps;
            double radius = 200.0 + ripple * sin(40.0 * angle);
            pc->pts[k] = (Vec){ radius * cos(angle), radius * sin(angle) };
            if (k > 0)
                pc->len_total += hypot(pc->pts[k].x - pc->pts[k - 1].x, pc->pts[k].y - pc->pts[k - 1].y);
            if (k == pc->notch)
                pc->len_before = pc->len_total;
        }
        pc->len_after = pc->len_total - pc->len_before;
    }
    return true;
}

static void test_allowance(void)
{
    Pattern p;
    char *err = NULL;

    /* A straight seam: the cut line is the same line, one allowance to the side. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[55,0],[30,0],[0,0]],\"notch_vertex\":1}]}",
                      &p)) {
        CutLine c;
        CHECK(p.allowance == 0.0 && !p.allowance_swapped);
        CHECK(pattern_cut_line(&p, 0, &c) && c.n == 0 && c.runs == 0 && !c.whole);
        CHECK(cut_line_closest(&c, (Vec){ 0, 0 }, NULL, NULL, NULL) < 0.0);
        cut_line_free(&c);

        pattern_set_allowance(&p, 10.0);
        CHECK(pattern_cut_line(&p, 0, &c));
        CHECK(c.runs == 1 && c.n >= 2 && c.whole);
        if (c.runs == 1) {
            for (int k = 0; k < c.n; k++)
                NEAR(c.pts[k].y, 10.0, 1e-9);
            NEAR(c.pts[0].x, 0.0, 1e-9);
            NEAR(c.pts[c.n - 1].x, 60.0, 1e-9);
            Vec at;
            int run = -1;
            double along = -1.0;
            NEAR(cut_line_closest(&c, (Vec){ 30.0, 0.0 }, &at, &run, &along), 10.0, 1e-9);
            NEAR(at.x, 30.0, 1e-9);
            NEAR(along, 30.0, 1e-9);
            CHECK(run == 0);
        }
        NEAR(cut_line_length(&c), 60.0, 1e-9);
        cut_line_free(&c);

        /* The second edge runs the other way, yet its cut line takes the same
           side of the desk, and swapping sides moves both. */
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            for (int i = 0; i < PIECE_COUNT; i++) {
                CHECK(pattern_cut_line(&p, i, &c) && c.runs == 1);
                for (int k = 0; k < c.n; k++)
                    NEAR(c.pts[k].y, swapped ? -10.0 : 10.0, 1e-9);
                cut_line_free(&c);
            }
        }
        p.allowance_swapped = false;

        /* Widths outside what the desk draws are brought into range. */
        pattern_set_allowance(&p, -3.0);
        CHECK(p.allowance == 0.0);
        pattern_set_allowance(&p, NAN);
        CHECK(p.allowance == 0.0);
        pattern_set_allowance(&p, 1e9);
        CHECK(p.allowance == MAX_ALLOWANCE_MM);
        pattern_set_allowance(&p, 12.5);
        CHECK(p.allowance == 12.5);
        pattern_free(&p);
    }

    /* A square corner: mitred on the inside, rounded on the outside, and
       unbroken through the corner (which carries the notch) either way. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[40,0],[40,0],[40,40]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[40,0],[40,40]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 10.0);
        for (int i = 0; i < PIECE_COUNT; i++) {
            p.allowance_swapped = false;
            NEAR(check_cut_line(&p, i, 1), 60.0, 1e-5);
            p.allowance_swapped = true;
            double outside = check_cut_line(&p, i, 1);
            CHECK(outside >= 80.0 + 10.0 * acos(0.0) && outside < 80.0 + 10.0 * acos(0.0) * 1.01);
        }
        /* It reaches from square off the first point to square off the last. */
        CutLine c;
        CHECK(pattern_cut_line(&p, 0, &c) && c.runs == 1);
        if (c.runs == 1) {
            NEAR(c.pts[0].x, 0.0, 1e-9);
            NEAR(c.pts[0].y, -10.0, 1e-9);
            NEAR(c.pts[c.n - 1].x, 50.0, 1e-9);
            NEAR(c.pts[c.n - 1].y, 40.0, 1e-9);
        }
        cut_line_free(&c);
        pattern_free(&p);
    }

    /* The pocket: one unbroken cut line per piece at every usual width, on
       either side, whichever pieces are turned over, and none of it changes
       the edges. */
    if (!pattern_load(fixture_path, &p, &err)) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    Piece *facing = &p.piece[0], *bag = &p.piece[1];
    pattern_match_notches(&p, 1);
    double total[PIECE_COUNT], before[PIECE_COUNT];
    Vec ends[PIECE_COUNT][2], lo, hi, lo_now, hi_now;
    for (int i = 0; i < PIECE_COUNT; i++) {
        total[i] = p.piece[i].len_total;
        before[i] = p.piece[i].len_before;
        ends[i][0] = piece_point(&p.piece[i], 0);
        ends[i][1] = piece_point(&p.piece[i], p.piece[i].n - 1);
    }
    pattern_bounds(&p, &lo, &hi);

    static const double widths[] = { 0.1, 6.0, 10.0, 15.0, 25.4 };
    for (size_t k = 0; k < sizeof widths / sizeof *widths; k++)
        for (int combo = 0; combo < 8; combo++) {
            pattern_set_allowance(&p, widths[k]);
            p.allowance_swapped = combo & 1;
            facing->flipped = (combo & 2) != 0;
            bag->flipped = (combo & 4) != 0;
            for (int i = 0; i < PIECE_COUNT; i++) {
                double length = check_cut_line(&p, i, 1);
                CHECK(fabs(length - p.piece[i].len_total) < 2.0 * widths[k]);
            }
            /* Both cut lines leave the matched notch on the same side. */
            CutLine c0, c1;
            Vec at0 = { 0, 0 }, at1 = { 0, 0 };
            CHECK(pattern_cut_line(&p, 0, &c0) && pattern_cut_line(&p, 1, &c1));
            CHECK(c0.whole && c1.whole);
            cut_line_closest(&c0, facing->pts[facing->notch], &at0, NULL, NULL);
            cut_line_closest(&c1, bag->pts[bag->notch], &at1, NULL, NULL);
            CHECK(dot((Vec){ at0.x - facing->pts[facing->notch].x, at0.y - facing->pts[facing->notch].y },
                      (Vec){ at1.x - bag->pts[bag->notch].x, at1.y - bag->pts[bag->notch].y }) > 0.0);
            cut_line_free(&c0);
            cut_line_free(&c1);
        }
    facing->flipped = bag->flipped = false;
    p.allowance_swapped = false;
    pattern_set_allowance(&p, 15.0);
    CHECK(pattern_matched(&p));
    pattern_bounds(&p, &lo_now, &hi_now);
    CHECK(lo.x == lo_now.x && lo.y == lo_now.y && hi.x == hi_now.x && hi.y == hi_now.y);
    for (int i = 0; i < PIECE_COUNT; i++) {
        CHECK(p.piece[i].len_total == total[i] && p.piece[i].len_before == before[i]);
        Vec first = piece_point(&p.piece[i], 0), last = piece_point(&p.piece[i], p.piece[i].n - 1);
        CHECK(first.x == ends[i][0].x && first.y == ends[i][0].y);
        CHECK(last.x == ends[i][1].x && last.y == ends[i][1].y);
    }

    /* The first piece's allowance turns over with it: its cut line is the
       mirror image of what it was. */
    CutLine upright, turned;
    CHECK(pattern_cut_line(&p, 0, &upright));
    facing->flipped = true;
    CHECK(pattern_cut_line(&p, 0, &turned));
    CHECK(upright.n == turned.n && upright.n > 0);
    if (upright.n == turned.n)
        for (int k = 0; k < upright.n; k++) {
            NEAR(turned.pts[k].x, 2.0 * facing->pts[facing->notch].x - upright.pts[k].x, 1e-9);
            NEAR(turned.pts[k].y, upright.pts[k].y, 1e-9);
        }
    cut_line_free(&upright);
    cut_line_free(&turned);

    /* Wider than the pocket's curve is round, on the inside of that curve:
       what is left of the cut line is still one allowance away, but it no
       longer reaches both ends of the edge. */
    pattern_set_allowance(&p, 90.0);
    for (int swapped = 0; swapped < 2; swapped++) {
        CutLine inside;
        p.allowance_swapped = swapped;
        check_cut_line(&p, 0, -1);
        CHECK(pattern_cut_line(&p, 0, &inside));
        CHECK(inside.whole == (cut_line_length(&inside) > facing->len_total));
        cut_line_free(&inside);
    }
    p.allowance_swapped = false;
    pattern_set_allowance(&p, 15.0);

    /* Laying the edges out afresh keeps the allowance. */
    p.allowance_swapped = true;
    pattern_default_layout(&p);
    CHECK(p.allowance == 15.0 && p.allowance_swapped);
    pattern_free(&p);

    /* A tooth dipping to within 1 mm of an allowance drawn on its side of the
       seam: the cut line breaks off where the tooth is in the way and never
       comes closer to the edge than the allowance. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[60,0],[60,30],[30,6],[0,30]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 5.0);
        CutLine c;
        CHECK(pattern_cut_line(&p, 0, &c) && c.runs >= 2);
        cut_line_free(&c);
        check_cut_line(&p, 0, -1);
        /* On the other side nothing is in the way. */
        p.allowance_swapped = true;
        check_cut_line(&p, 0, 1);
        pattern_free(&p);
    }

    /* A slot narrower than the allowance on its own side: nothing fits inside. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[0,30],[10,30],[10,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        /* The first leg runs down the desk, so its own side is the outside. */
        pattern_set_allowance(&p, 4.0);
        p.allowance_swapped = true;
        NEAR(check_cut_line(&p, 0, 1), 26.0 + 2.0 + 26.0, 1e-5);
        pattern_set_allowance(&p, 8.0);
        NEAR(check_cut_line(&p, 0, 0), 0.0, 0.0);
        p.allowance_swapped = false;
        check_cut_line(&p, 0, 1);
        pattern_free(&p);
    }

    /* An edge doubling straight back on itself still gets a line round its tip. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[30,0],[10,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 5.0);
        check_cut_line(&p, 0, -1);
        p.allowance_swapped = true;
        check_cut_line(&p, 0, -1);
        pattern_free(&p);
    }

    /* A wobble far smaller than anything drawn, returning to the same point,
       does not upset the line. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[30,0],[30.0002,0.0001],[30,0],[60,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[0.00005,0],[0,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 10.0);
        CutLine c;
        CHECK(pattern_cut_line(&p, 0, &c) && c.whole);
        NEAR(cut_line_length(&c), 60.0, 1e-3);
        for (int k = 0; k < c.n; k++)
            NEAR(c.pts[k].y, 10.0, 1e-3);
        cut_line_free(&c);
        /* An edge that is nothing but such a wobble has no side to put one on. */
        CHECK(pattern_cut_line(&p, 1, &c) && c.n == 0 && !c.whole);
        cut_line_free(&c);
        pattern_free(&p);
    }

    /* A finely drawn curve: 20 000 points round a quarter circle of radius
       200 mm. The cut lines are the quarter circles of radius 190 and 210. */
    if (curve_pattern(&p, 20000, 0.0)) {
        double quarter = acos(0.0), length[2];
        pattern_set_allowance(&p, 10.0);
        for (int swapped = 0; swapped < 2; swapped++) {
            CutLine c;
            p.allowance_swapped = swapped;
            CHECK(pattern_cut_line(&p, 0, &c) && c.whole);
            length[swapped] = cut_line_length(&c);
            cut_line_free(&c);
        }
        NEAR(fmin(length[0], length[1]), 190.0 * quarter, 0.05);
        NEAR(fmax(length[0], length[1]), 210.0 * quarter, 0.05);
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);

    /* The same curve with ripples tighter than the allowance: the cut line
       cannot follow into them, and bridges each one in a point instead of
       breaking up. */
    if (curve_pattern(&p, 600, 5.0)) {
        static const double wide[] = { 25.0, MAX_ALLOWANCE_MM };
        for (int k = 0; k < 2; k++)
            for (int swapped = 0; swapped < 2; swapped++) {
                pattern_set_allowance(&p, wide[k]);
                p.allowance_swapped = swapped;
                CHECK(check_cut_line(&p, 0, 1) > 100.0);
            }
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);
}

static void test_gaps(void)
{
    Pattern p;
    char *err = NULL;
    CutLine c;

    /* Tracing part of an edge, here one with a corner and a repeated point. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[10,0],[10,0],[10,10]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[10,0],[10,0]],\"notch_vertex\":0}]}",
                      &p)) {
        Piece *a = &p.piece[0], *b = &p.piece[1];
        Vec out[6];
        a->offset = (Vec){ 100.0, 50.0 };
        CHECK(piece_stretch(a, 5.0, 15.0, out, 6) == 3);
        NEAR(out[0].x, 105.0, 1e-12);
        NEAR(out[0].y, 50.0, 1e-12);
        NEAR(out[1].x, 110.0, 1e-12);
        NEAR(out[1].y, 50.0, 1e-12);
        NEAR(out[2].x, 110.0, 1e-12);
        NEAR(out[2].y, 55.0, 1e-12);
        CHECK(piece_stretch(a, -3.0, 99.0, out, 6) == 3); /* the whole edge, and no further */
        NEAR(out[0].x, 100.0, 1e-12);
        NEAR(out[2].y, 60.0, 1e-12);
        CHECK(piece_stretch(a, 5.0, 10.0, out, 6) == 2);  /* stops at the corner */
        NEAR(out[1].x, 110.0, 1e-12);
        NEAR(out[1].y, 50.0, 1e-12);
        CHECK(piece_stretch(a, 10.0, 10.0, out, 6) == 1); /* a single place */
        NEAR(out[0].x, 110.0, 1e-12);
        NEAR(out[0].y, 50.0, 1e-12);
        CHECK(piece_stretch(a, 20.0, 20.0, out, 6) == 1);
        NEAR(out[0].y, 60.0, 1e-12);
        CHECK(piece_stretch(a, 12.0, 8.0, out, 6) == 0);  /* nothing backwards */
        out[1] = (Vec){ -1.0, -1.0 };
        CHECK(piece_stretch(a, 5.0, 15.0, out, 1) == 3);  /* never writes past `max` */
        CHECK(out[1].x == -1.0 && out[1].y == -1.0);
        a->flipped = true; /* follows the edge as it lies */
        CHECK(piece_stretch(a, 0.0, 5.0, out, 6) == 2);
        NEAR(out[0].x, 120.0, 1e-12);
        NEAR(out[1].x, 115.0, 1e-12);
        CHECK(piece_stretch(b, 10.0, 10.0, out, 6) == 1); /* an edge ending in a repeated point */
        NEAR(out[0].x, piece_point(b, 2).x, 1e-12);
        pattern_free(&p);
    }

    /* The pocket. On the inside of its curve an allowance up to 60 mm still
       has a cut line from one end to the other. Past that the facing's stops
       short of its first point, then the bag's too, and in the end neither
       has any; on the outside of the curve nothing is ever in the way. */
    if (!pattern_load(fixture_path, &p, &err)) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    pattern_match_notches(&p, 1);
    static const struct {
        double width;
        int gaps[PIECE_COUNT];
    } inside[] = { { 12.0, { 0, 0 } }, { 60.0, { 0, 0 } }, { 70.0, { 1, 0 } },
                   { 80.0, { 1, 1 } }, { 110.0, { 1, 1 } } };
    for (size_t k = 0; k < sizeof inside / sizeof *inside; k++)
        for (int combo = 0; combo < 4; combo++) {
            /* Turning both pieces over together changes nothing but the picture. */
            p.piece[0].flipped = p.piece[1].flipped = combo & 1;
            p.allowance_swapped = (combo & 2) != 0;
            pattern_set_allowance(&p, inside[k].width);
            for (int i = 0; i < PIECE_COUNT; i++) {
                const Piece *pc = &p.piece[i];
                check_cut_line(&p, i, -1);
                CHECK(pattern_cut_line(&p, i, &c));
                CHECK(c.gaps == (p.allowance_swapped ? 0 : inside[k].gaps[i]));
                if (c.gaps == 1) {
                    /* The gap starts at the first point of the edge, and the
                       cut line that is left lies beside the rest of it. */
                    CHECK(c.gap[0].from == 0.0);
                    if (c.n == 0) {
                        CHECK(c.gap[0].to == pc->len_total);
                    } else {
                        CHECK(c.gap[0].to > pc->len_before && c.gap[0].to < pc->len_total - 1.0);
                        NEAR(cut_line_length(&c), pc->len_total - c.gap[0].to, 1e-6);
                    }
                }
                cut_line_free(&c);
            }
        }
    p.piece[0].flipped = p.piece[1].flipped = false;
    p.allowance_swapped = false;
    pattern_set_allowance(&p, 80.0);
    CHECK(pattern_cut_line(&p, 0, &c));
    if (c.gaps == 1)
        NEAR(c.gap[0].to, 75.579, 0.001);
    cut_line_free(&c);
    pattern_free(&p);

    /* A tooth in the way of the cut line leaves two gaps: the stretch of the
       first leg that passes under the tooth's tip, and the tip itself. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[60,0],[60,30],[30,6],[0,30]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        double tip = 60.0 + 30.0 + hypot(30.0, 24.0);
        pattern_set_allowance(&p, 5.0);
        CHECK(pattern_cut_line(&p, 0, &c));
        CHECK(c.gaps == 2 && !c.whole);
        if (c.gaps == 2) {
            CHECK(c.gap[0].from > 20.0 && c.gap[0].from < 30.0 && c.gap[0].to > 30.0 && c.gap[0].to < 40.0);
            CHECK(c.gap[1].from < tip && c.gap[1].to > tip && c.gap[1].to - c.gap[1].from < 20.0);
        }
        cut_line_free(&c);
        pattern_free(&p);
    }

    /* A slot too narrow for the allowance: the whole edge is one gap. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[0,30],[10,30],[10,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 8.0);
        p.allowance_swapped = true;
        CHECK(pattern_cut_line(&p, 0, &c));
        CHECK(c.n == 0 && c.gaps == 1 && !c.whole);
        if (c.gaps == 1)
            CHECK(c.gap[0].from == 0.0 && c.gap[0].to == 70.0);
        cut_line_free(&c);
        /* With no allowance there is no cut line to have gaps. */
        pattern_set_allowance(&p, 0.0);
        CHECK(pattern_cut_line(&p, 0, &c) && c.gaps == 0 && !c.whole);
        cut_line_free(&c);
        pattern_free(&p);
    }

    /* Ten ripples tighter than the allowance: the cut line bridges each one
       in a point, and those are not gaps. The only stretch left without a
       cut line is part of a ripple at one end, where the line stops short. */
    if (curve_pattern(&p, 600, 5.0)) {
        double ripple = p.piece[0].len_total / 10.0;
        pattern_set_allowance(&p, 25.0);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            CHECK(pattern_cut_line(&p, 0, &c) && c.runs == 1 && c.gaps == 1);
            if (c.gaps == 1) {
                CHECK(c.gap[0].from == 0.0 || c.gap[0].to == p.piece[0].len_total);
                CHECK(c.gap[0].to - c.gap[0].from < ripple);
            }
            cut_line_free(&c);
        }
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);
}

static double cross(Vec a, Vec b)
{
    return a.x * b.y - a.y * b.x;
}

static void test_cut_notches(void)
{
    Pattern p;
    char *err = NULL;
    CutLine c;
    Vec at = { 0, 0 }, tick = { 0, 0 };

    /* A straight seam with the second edge drawn the other way: both notches
       go straight out to the cut line, and the two marks point opposite ways
       from it, whichever side the cut line is on. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[55,0],[30,0],[0,0]],\"notch_vertex\":1}]}",
                      &p)) {
        CHECK(pattern_cut_line(&p, 0, &c));
        CHECK(!pattern_cut_notch(&p, 0, &c, &at, &tick)); /* no allowance, no cut line to mark */
        cut_line_free(&c);
        pattern_set_allowance(&p, 10.0);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            for (int i = 0; i < PIECE_COUNT; i++) {
                CHECK(pattern_cut_line(&p, i, &c));
                CHECK(pattern_cut_notch(&p, i, &c, &at, &tick));
                NEAR(at.x, 30.0, 1e-9);
                NEAR(at.y, swapped ? -10.0 : 10.0, 1e-9);
                NEAR(tick.x, 0.0, 1e-12);
                NEAR(tick.y, i == 0 ? 1.0 : -1.0, 1e-12);
                cut_line_free(&c);
            }
        }
        pattern_free(&p);
    }

    /* A notch on a square corner goes out along the corner's diagonal: to the
       mitre inside the corner, to the rounding outside it. A notch at the
       very end of an edge goes to the end of the cut line. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[40,0],[40,40]],\"notch_vertex\":1},"
                      "{\"edge\":[[5,5],[5,25]],\"notch_vertex\":0}]}",
                      &p)) {
        pattern_set_allowance(&p, 10.0);
        CHECK(pattern_cut_line(&p, 0, &c) && pattern_cut_notch(&p, 0, &c, &at, &tick));
        NEAR(at.x, 30.0, 1e-6);
        NEAR(at.y, 10.0, 1e-6);
        cut_line_free(&c);
        p.allowance_swapped = true;
        CHECK(pattern_cut_line(&p, 0, &c) && pattern_cut_notch(&p, 0, &c, &at, &tick));
        NEAR(at.x - 40.0, -at.y, 1e-9);
        CHECK(hypot(at.x - 40.0, at.y) >= 10.0 && hypot(at.x - 40.0, at.y) < 10.1);
        cut_line_free(&c);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            CHECK(pattern_cut_line(&p, 1, &c) && pattern_cut_notch(&p, 1, &c, &at, &tick));
            NEAR(hypot(at.x - c.pts[0].x, at.y - c.pts[0].y), 0.0, 1e-9);
            NEAR(fabs(at.x - 5.0), 10.0, 1e-9);
            NEAR(at.y, 5.0, 1e-9);
            cut_line_free(&c);
        }
        pattern_free(&p);
    }

    /* The pocket, and the pocket with its bag drawn the other way round, with
       the notches matched, at several widths, on either side, whichever
       pieces are turned over. */
    static const char *const files[] = { "fixtures/pocket.json", "fixtures/pocket-mirrored.json" };
    static const double widths[] = { 3.0, 12.0, 40.0 };
    for (int f = 0; f < 2; f++) {
        if (!pattern_load(f == 0 ? fixture_path : files[f], &p, &err)) {
            failures++;
            fprintf(stderr, "could not load %s: %s\n", files[f], err ? err : "?");
            free(err);
            return;
        }
        int lined_up = 0;
        for (int combo = 0; combo < 24; combo++) {
            Piece *facing = &p.piece[0], *bag = &p.piece[1];
            pattern_set_allowance(&p, widths[combo / 8]);
            p.allowance_swapped = combo & 1;
            facing->flipped = (combo & 2) != 0;
            bag->flipped = (combo & 4) != 0;
            pattern_match_notches(&p, 1);
            Vec notch = piece_notch(facing), mark[PIECE_COUNT], dir[PIECE_COUNT];
            for (int i = 0; i < PIECE_COUNT; i++) {
                const Piece *pc = &p.piece[i];
                CHECK(pattern_cut_line(&p, i, &c));
                CHECK(pattern_cut_notch(&p, i, &c, &at, &dir[i]));
                /* The mark starts on the cut line, on the cut line's side of
                   the edge, about one allowance from the notch. */
                NEAR(cut_line_closest(&c, at, NULL, NULL, NULL), 0.0, 1e-9);
                mark[i] = (Vec){ at.x + pc->offset.x - notch.x, at.y + pc->offset.y - notch.y };
                Vec normal = piece_notch_normal(pc);
                CHECK(dot(mark[i], normal) * pattern_cut_side(&p, i) > 0.0);
                CHECK(hypot(mark[i].x, mark[i].y) >= p.allowance - 1e-6 &&
                      hypot(mark[i].x, mark[i].y) < p.allowance * 1.1);
                /* It is drawn along the way the notch was carried out. */
                NEAR(hypot(dir[i].x, dir[i].y), 1.0, 1e-12);
                NEAR(cross(mark[i], dir[i]), 0.0, 1e-9 * p.allowance);
                cut_line_free(&c);
            }
            /* The two marks take opposite sides of the cut line. */
            CHECK(dot(dir[0], dir[1]) < 0.0);
            CHECK(dot(mark[0], dir[0]) * dot(mark[1], dir[1]) < 0.0);
            if (fabs(dot(piece_notch_normal(facing), piece_notch_normal(bag))) > 0.9) {
                /* The edges lie along each other: the marks are exactly in
                   line with each other and with the matched notch, and start
                   within a fraction of a millimetre of each other. */
                lined_up++;
                NEAR(dot(dir[0], dir[1]), -1.0, 1e-12);
                NEAR(cross(mark[0], mark[1]), 0.0, 1e-9 * p.allowance * p.allowance);
                CHECK(hypot(mark[0].x - mark[1].x, mark[0].y - mark[1].y) < 0.02 * p.allowance);
            } else {
                /* The edges cross: each notch goes out square to its own edge. */
                for (int i = 0; i < PIECE_COUNT; i++)
                    NEAR(fabs(dot(dir[i], piece_notch_normal(&p.piece[i]))), 1.0, 1e-12);
            }
        }
        /* Half the ways of turning the pieces leave them lying along each other. */
        CHECK(lined_up == 12);
        pattern_free(&p);
    }

    /* Nothing to mark where the allowance leaves no room for the cut line. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[0,30],[10,30],[10,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[0,0],[60,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_set_allowance(&p, 8.0);
        p.allowance_swapped = true;
        CHECK(pattern_cut_line(&p, 0, &c) && c.n == 0);
        CHECK(!pattern_cut_notch(&p, 0, &c, &at, &tick));
        cut_line_free(&c);
        pattern_free(&p);
    }

    /* A finely drawn curve with its notch at the very start: the mark is at
       the start of the cut line. */
    if (curve_pattern(&p, 20000, 0.0)) {
        p.piece[0].notch = p.piece[1].notch = 0;
        pattern_set_allowance(&p, 10.0);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            CHECK(pattern_cut_line(&p, 0, &c) && pattern_cut_notch(&p, 0, &c, &at, &tick));
            NEAR(hypot(at.x - c.pts[0].x, at.y - c.pts[0].y), 0.0, 0.05);
            NEAR(hypot(at.x - 200.0, at.y), 10.0, 0.05);
            cut_line_free(&c);
        }
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);
}

/* Works out both pieces' cut lines and the seam's. Returns whether the pieces
   lie as one seam; the caller frees all three lines. */
static bool seam_of(const Pattern *p, CutLine own[PIECE_COUNT], CutLine *seam)
{
    for (int i = 0; i < PIECE_COUNT; i++)
        CHECK(pattern_cut_line(p, i, &own[i]));
    return pattern_seam_cut_line(p, own, seam);
}

static void free_seam(CutLine own[PIECE_COUNT], CutLine *seam)
{
    for (int i = 0; i < PIECE_COUNT; i++)
        cut_line_free(&own[i]);
    cut_line_free(seam);
}

/* Checks the seam's cut line against what it is: one unbroken line made of
   stretches of the two pieces' own cut lines, never closer than the allowance
   to either edge and nowhere inside it further out than rounding a corner
   takes it, and holding every stretch of either piece's cut line that lies
   clearly outside the other's. Returns its length, or -1 if there is none. */
static double check_seam_line(const Pattern *p, int want_runs)
{
    CutLine own[PIECE_COUNT], seam;
    double w = p->allowance;
    if (!seam_of(p, own, &seam)) {
        failures++;
        fprintf(stderr, "no seam cut line at %.1f mm\n", w);
        free_seam(own, &seam);
        return -1.0;
    }
    if (want_runs >= 0)
        CHECK(seam.runs == want_runs);
    CHECK(seam.n >= 2 && seam.run_start[seam.runs] == seam.n);
    CHECK(seam.whole == (seam.runs == 1));

    int close = 0, loose = 0, stray = 0, backwards = 0;
    for (int r = 0; r < seam.runs; r++)
        for (int k = seam.run_start[r] + 1; k < seam.run_start[r + 1]; k++) {
            /* It keeps going the way the first edge runs; how far along that
               edge it has got is only known roughly. */
            if (seam.beside[k] < seam.beside[k - 1] - (2.5 + 0.15 * w))
                backwards++;
            for (int step = 0; step <= 8; step++) {
                double t = step / 8.0;
                Vec at = { seam.pts[k - 1].x + t * (seam.pts[k].x - seam.pts[k - 1].x),
                           seam.pts[k - 1].y + t * (seam.pts[k].y - seam.pts[k - 1].y) };
                double d0 = piece_distance(&p->piece[0], at), d1 = piece_distance(&p->piece[1], at);
                if (fmin(d0, d1) < w - 1e-6)
                    close++;
                if (fmin(d0, d1) > w * 1.009 + 1e-6)
                    loose++;
                double on = -1.0;
                for (int i = 0; i < PIECE_COUNT; i++) {
                    Vec local = { at.x - p->piece[i].offset.x, at.y - p->piece[i].offset.y };
                    double gap = cut_line_closest(&own[i], local, NULL, NULL, NULL);
                    if (gap >= 0.0 && (on < 0.0 || gap < on))
                        on = gap;
                }
                if (!(on >= 0.0 && on < 1e-6))
                    stray++;
            }
        }
    CHECK(close == 0);
    CHECK(loose == 0);
    CHECK(stray == 0);
    CHECK(backwards == 0);

    /* Each piece's cut line is in it wherever it is clear of the other
       piece's by a margin, and out of it wherever it is inside the other
       piece's allowance. */
    int missing = 0, extra = 0;
    for (int i = 0; i < PIECE_COUNT; i++) {
        const Piece *pc = &p->piece[i], *oc = &p->piece[1 - i];
        for (int r = 0; r < own[i].runs; r++)
            for (int k = own[i].run_start[r] + 1; k < own[i].run_start[r + 1]; k++)
                for (int step = 1; step < 8; step++) {
                    double t = step / 8.0;
                    Vec at = { pc->offset.x + own[i].pts[k - 1].x + t * (own[i].pts[k].x - own[i].pts[k - 1].x),
                               pc->offset.y + own[i].pts[k - 1].y + t * (own[i].pts[k].y - own[i].pts[k - 1].y) };
                    double clear = piece_distance(oc, at);
                    double gap = cut_line_closest(&seam, at, NULL, NULL, NULL);
                    /* (With an allowance narrower than the edges are apart, a
                       cut line can be clear of the other edge on its wrong
                       side; that is not looked at here.) */
                    if (w >= 3.0 && clear > w * 1.009 + 0.05 && clear < 1.9 * w && gap > 1e-6)
                        missing++;
                    if (clear < w - 0.05 && gap < 1e-4)
                        extra++;
                }
    }
    CHECK(missing == 0);
    CHECK(extra == 0);

    double length = cut_line_length(&seam);
    free_seam(own, &seam);
    return length;
}

static void test_seam_line(void)
{
    Pattern p;
    char *err = NULL;
    CutLine own[PIECE_COUNT], seam;

    /* The pocket with its notches matched: one cut line for the seam at any
       width, on either side, the pieces the right way up or both turned over. */
    if (!pattern_load(fixture_path, &p, &err)) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    Piece *facing = &p.piece[0], *bag = &p.piece[1];
    pattern_set_allowance(&p, 12.0);
    CHECK(!seam_of(&p, own, &seam)); /* laid out apart: two cut lines */
    CHECK(seam.n == 0 && seam.runs == 0);
    free_seam(own, &seam);

    static const double widths[] = { 0.5, 1.0, 3.0, 6.0, 12.0, 25.4, 60.0, 80.0 };
    for (size_t k = 0; k < sizeof widths / sizeof *widths; k++)
        for (int combo = 0; combo < 4; combo++) {
            pattern_set_allowance(&p, widths[k]);
            p.allowance_swapped = combo & 1;
            facing->flipped = bag->flipped = (combo & 2) != 0;
            pattern_match_notches(&p, 1);
            double length = check_seam_line(&p, 1);
            CHECK(seam_of(&p, own, &seam));
            double l0 = cut_line_length(&own[0]), l1 = cut_line_length(&own[1]);
            CHECK(length > fmin(l0, l1) - 0.5 && length < fmax(l0, l1) + 0.5);
            /* Both notches are carried out to the same place on it, and their
               marks lie in line with the notch on opposite sides of it. */
            Vec at[PIECE_COUNT], tick[PIECE_COUNT], notch = piece_notch(facing);
            if (widths[k] >= 80.0 && !p.allowance_swapped) {
                /* What is left of the cut line inside the curve is nowhere
                   near the notch: there is nothing to carry it out to. */
                for (int i = 0; i < PIECE_COUNT; i++) {
                    CHECK(!pattern_seam_notch(&p, i, &seam, &at[i], &tick[i]));
                    CHECK(!pattern_cut_notch(&p, i, &own[i], &at[i], &tick[i]));
                }
                free_seam(own, &seam);
                continue;
            }
            for (int i = 0; i < PIECE_COUNT; i++) {
                CHECK(pattern_seam_notch(&p, i, &seam, &at[i], &tick[i]));
                NEAR(cut_line_closest(&seam, at[i], NULL, NULL, NULL), 0.0, 1e-9);
                Vec out = { at[i].x - notch.x, at[i].y - notch.y };
                CHECK(hypot(out.x, out.y) >= widths[k] - 1e-6 && hypot(out.x, out.y) < widths[k] * 1.1 + 0.2);
                /* (At 60 mm the cut line inside the curve has drawn in to a
                   corner beside the notch, and the mark sits on that corner.) */
                if (widths[k] < 60.0)
                    NEAR(out.x * tick[i].y - out.y * tick[i].x, 0.0, 1e-9 * (1.0 + widths[k]));
            }
            NEAR(hypot(at[0].x - at[1].x, at[0].y - at[1].y), 0.0, 1e-9);
            NEAR(dot(tick[0], tick[1]), -1.0, 1e-12);
            free_seam(own, &seam);
        }
    facing->flipped = bag->flipped = false;
    p.allowance_swapped = false;
    pattern_set_allowance(&p, 12.0);
    pattern_match_notches(&p, 1);

    /* It splits back into two the moment the notches part, and comes back
       when they meet again. */
    bag->offset.x += 0.1;
    CHECK(!seam_of(&p, own, &seam) && own[0].n > 0 && own[1].n > 0 && seam.n == 0);
    free_seam(own, &seam);
    pattern_match_notches(&p, 1);
    CHECK(seam_of(&p, own, &seam));
    free_seam(own, &seam);
    /* Moving both edges together moves it with them. */
    CHECK(seam_of(&p, own, &seam));
    Vec was = seam.pts[0];
    free_seam(own, &seam);
    facing->offset.x += 40.0;
    facing->offset.y -= 7.0;
    pattern_match_notches(&p, 1);
    CHECK(seam_of(&p, own, &seam));
    NEAR(seam.pts[0].x, was.x + 40.0, 1e-9);
    NEAR(seam.pts[0].y, was.y - 7.0, 1e-9);
    free_seam(own, &seam);

    /* One edge turned over crosses the other at the notch: matched, but not
       one seam, so the two cut lines stay. */
    pattern_flip(&p, 1);
    CHECK(pattern_matched(&p) && !seam_of(&p, own, &seam));
    free_seam(own, &seam);
    pattern_flip(&p, 1);
    /* No allowance, or too much for either cut line to exist: no seam line. */
    pattern_set_allowance(&p, 0.0);
    CHECK(!seam_of(&p, own, &seam));
    free_seam(own, &seam);
    pattern_set_allowance(&p, 100.0);
    CHECK(!seam_of(&p, own, &seam) && own[0].n == 0 && own[1].n > 0);
    free_seam(own, &seam);
    pattern_free(&p);

    /* The bag drawn the other way round is one seam with the facing only
       once it is turned over. */
    if (pattern_load("fixtures/pocket-mirrored.json", &p, &err)) {
        pattern_set_allowance(&p, 12.0);
        pattern_match_notches(&p, 1);
        CHECK(!seam_of(&p, own, &seam));
        free_seam(own, &seam);
        pattern_flip(&p, 1);
        NEAR(check_seam_line(&p, 1), 70.04, 0.01);
        pattern_free(&p);
    } else {
        failures++;
        fprintf(stderr, "could not load the mirrored pocket: %s\n", err ? err : "?");
        free(err);
    }

    /* Two identical edges: the seam's cut line is the first piece's own. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[18,6],[31,20],[40,39],[45,62]],\"notch_vertex\":2},"
                      "{\"edge\":[[0,0],[18,6],[31,20],[40,39],[45,62]],\"notch_vertex\":2}]}",
                      &p)) {
        pattern_match_notches(&p, 0);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            pattern_set_allowance(&p, 10.0);
            check_seam_line(&p, 1);
            CHECK(seam_of(&p, own, &seam));
            CHECK(seam.n == own[0].n);
            for (int k = 0; k < seam.n && k < own[0].n; k++) {
                NEAR(seam.pts[k].x, own[0].pts[k].x + p.piece[0].offset.x, 1e-9);
                NEAR(seam.pts[k].y, own[0].pts[k].y + p.piece[0].offset.y, 1e-9);
            }
            free_seam(own, &seam);
        }
        pattern_free(&p);
    }

    /* The second edge drawn the other way and a little shorter, along a
       straight seam: the first piece's cut line covers it all. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                      "{\"edge\":[[58,0],[30,0],[0,0]],\"notch_vertex\":1}]}",
                      &p)) {
        pattern_match_notches(&p, 1);
        pattern_set_allowance(&p, 10.0);
        NEAR(check_seam_line(&p, 1), 60.0, 1e-9);
        pattern_free(&p);
    }

    /* Two straight edges that cross at the notch at a slight angle: their cut
       lines cross too, and the seam's follows the outer one on each side of
       the crossing, changing over exactly where they meet. */
    for (int reversed = 0; reversed < 2; reversed++) {
        if (!parse_or_fail(reversed ? "{\"pieces\":["
                                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                                      "{\"edge\":[[60,-2],[30,0],[0,2]],\"notch_vertex\":1}]}"
                                    : "{\"pieces\":["
                                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1},"
                                      "{\"edge\":[[0,2],[30,0],[60,-2]],\"notch_vertex\":1}]}",
                           &p))
            continue;
        pattern_match_notches(&p, 1);
        pattern_set_allowance(&p, 10.0);
        Vec origin = p.piece[0].offset;
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            /* Which side of the desk the cut lines are on. */
            double down = pattern_cut_side(&p, 0) * piece_notch_normal(&p.piece[0]).y;
            check_seam_line(&p, 1);
            CHECK(seam_of(&p, own, &seam));
            int on_first = 0, on_second = 0;
            for (int k = 0; k < seam.n; k++) {
                double x = seam.pts[k].x - origin.x, y = (seam.pts[k].y - origin.y) * down;
                CHECK(y >= 10.0 - 1e-9 && y < 12.1);
                /* The tilted edge is the outer one where it has swung away
                   from the cut line's side of the level one. */
                bool tilted_out = down > 0 ? x < 29.0 : x > 31.0, level_out = down > 0 ? x > 31.0 : x < 29.0;
                if (tilted_out)
                    CHECK(y > 10.0 + 1e-3);
                if (level_out)
                    NEAR(y, 10.0, 1e-9);
                on_first += level_out;
                on_second += tilted_out;
            }
            CHECK(on_first >= 1 && on_second >= 1);
            NEAR(fabs(seam.pts[0].x - seam.pts[seam.n - 1].x), 60.0, 1.0);
            free_seam(own, &seam);
        }
        pattern_free(&p);
    }

    /* A finely drawn curve against itself, and against a slightly bigger one. */
    if (curve_pattern(&p, 4000, 0.0)) {
        for (int k = 0; k <= 4000; k++)
            p.piece[1].pts[k] = (Vec){ p.piece[1].pts[k].x * 1.01, p.piece[1].pts[k].y * 1.01 };
        for (int k = 1; k <= 4000; k++)
            p.piece[1].len_total += 0.01 * hypot(p.piece[1].pts[k].x - p.piece[1].pts[k - 1].x,
                                                 p.piece[1].pts[k].y - p.piece[1].pts[k - 1].y) / 1.01;
        pattern_match_notches(&p, 1);
        pattern_set_allowance(&p, 10.0);
        for (int swapped = 0; swapped < 2; swapped++) {
            p.allowance_swapped = swapped;
            CHECK(seam_of(&p, own, &seam) && seam.runs == 1);
            double length = cut_line_length(&seam), l0 = cut_line_length(&own[0]), l1 = cut_line_length(&own[1]);
            CHECK(length > fmin(l0, l1) - 0.5 && length < fmax(l0, l1) + 0.5);
            free_seam(own, &seam);
        }
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);
}

/* Works out pair k's check as the desk does: on the seam's one cut line
   while the pieces lie as one seam, else on each piece's own. */
static PairCheck check_pair(const Pattern *p, int k)
{
    CutLine own[PIECE_COUNT], seam;
    PairCheck check;
    bool one = seam_of(p, own, &seam);
    pattern_pair_check(p, k, own, one ? &seam : NULL, &check);
    free_seam(own, &seam);
    return check;
}

static void test_notch_pairs(void)
{
    Pattern p;
    char *err = NULL;

    /* A pattern that lists no notches has the one pair, the notch its edges
       are matched by, and the pair functions say what the notch ones do. */
    if (!pattern_load(fixture_path, &p, &err)) {
        failures++;
        fprintf(stderr, "could not load %s: %s\n", fixture_path, err ? err : "?");
        free(err);
        return;
    }
    CHECK(pattern_pairs(&p) == 1 && pattern_match_pair(&p) == 0);
    pattern_set_allowance(&p, 10.0);
    for (int matched = 0; matched < 2; matched++) {
        if (matched)
            pattern_match_notches(&p, 1);
        CutLine own[PIECE_COUNT], seam;
        bool one = seam_of(&p, own, &seam);
        CHECK(one == (matched == 1));
        PairCheck check;
        pattern_pair_check(&p, 0, own, one ? &seam : NULL, &check);
        CHECK(check.on_cut && check.marked[0] && check.marked[1]);
        CHECK(check.state == (matched ? PAIR_MEETS : PAIR_APART));
        for (int i = 0; i < PIECE_COUNT; i++) {
            const Piece *pc = &p.piece[i];
            Vec notch = pattern_pair_notch(&p, 0, i), tick = pattern_pair_tick(&p, 0, i), at, way;
            CHECK(notch.x == piece_notch(pc).x && notch.y == piece_notch(pc).y);
            CHECK(tick.x == pattern_notch_tick(&p, i).x && tick.y == pattern_notch_tick(&p, i).y);
            CHECK(pattern_pair_along(&p, 0, i) == pc->len_before);
            /* The pair's mark is the notch's mark on the cut line the desk draws. */
            if (one) {
                CHECK(pattern_seam_notch(&p, i, &seam, &at, &way));
            } else {
                CHECK(pattern_cut_notch(&p, i, &own[i], &at, &way));
                at = (Vec){ at.x + pc->offset.x, at.y + pc->offset.y };
            }
            CHECK(check.mark[i].x == at.x && check.mark[i].y == at.y);
            CHECK(check.tick[i].x == way.x && check.tick[i].y == way.y);
        }
        free_seam(own, &seam);
    }
    pattern_free(&p);

    /* The pocket with a notch at each of its three inner points. */
    if (!pattern_load("fixtures/pocket-notches.json", &p, &err)) {
        failures++;
        fprintf(stderr, "could not load fixtures/pocket-notches.json: %s\n", err ? err : "?");
        free(err);
        return;
    }
    Piece *facing = &p.piece[0], *bag = &p.piece[1];
    CHECK(pattern_pairs(&p) == 3 && pattern_match_pair(&p) == 1);
    CHECK(facing->notch == 2 && bag->notch == 2);
    NEAR(pattern_pair_along(&p, 0, 0), hypot(18, 6), 1e-9);
    NEAR(pattern_pair_along(&p, 1, 0), facing->len_before, 0.0);
    NEAR(pattern_pair_along(&p, 2, 1), bag->len_before + hypot(11, 19), 1e-9);
    NEAR(facing->len_total, 82.64, 0.01); /* the extra notches leave the seam lengths alone */
    Vec first = pattern_pair_notch(&p, 0, 1), start = piece_point(bag, 1);
    CHECK(first.x == start.x && first.y == start.y);

    /* Laid out apart, no pair meets; each pair's notches are compared as
       they lie, since there is no allowance. */
    for (int k = 0; k < 3; k++) {
        PairCheck check = check_pair(&p, k);
        Vec a = pattern_pair_notch(&p, k, 0), b = pattern_pair_notch(&p, k, 1);
        CHECK(check.state == PAIR_APART && !check.on_cut);
        NEAR(check.gap, hypot(b.x - a.x, b.y - a.y), 1e-12);
        CHECK(check.gap > 50.0);
        CHECK(check.mark[0].x == a.x && check.mark[1].y == b.y);
    }

    /* Matched at the middle pair: that one meets, and the other two sit as
       far apart as the two edges' points do from their notches. */
    Vec home[PIECE_COUNT] = { facing->offset, bag->offset };
    pattern_match_notches(&p, 1);
    CHECK(pattern_matched(&p));
    PairCheck check = check_pair(&p, 1);
    CHECK(check.state == PAIR_MEETS && check.gap < 1e-9);
    check = check_pair(&p, 0);
    CHECK(check.state == PAIR_APART);
    NEAR(check.gap, hypot(1, 1), 1e-9);
    check = check_pair(&p, 2);
    CHECK(check.state == PAIR_APART);
    NEAR(check.gap, 2.0, 1e-9);
    /* Checking moves nothing. */
    CHECK(facing->offset.x == home[0].x && facing->offset.y == home[0].y);
    CHECK(pattern_matched(&p));

    /* The ticks of every pair take opposite sides of the seam. */
    for (int k = 0; k < 3; k++) {
        Vec t0 = pattern_pair_tick(&p, k, 0), t1 = pattern_pair_tick(&p, k, 1);
        NEAR(hypot(t0.x, t0.y), 1.0, 1e-12);
        CHECK(dot(t0, t1) < 0.0);
    }

    /* With a seam allowance the marks are on the cut line: here the seam's
       one, since the edges lie together. Each mark is one allowance or a
       little more from its notch, on the cut line, and the gap is the
       distance between the two. */
    for (int swapped = 0; swapped < 2; swapped++) {
        pattern_set_allowance(&p, 10.0);
        p.allowance_swapped = swapped;
        CutLine own[PIECE_COUNT], seam;
        CHECK(seam_of(&p, own, &seam));
        for (int k = 0; k < 3; k++) {
            pattern_pair_check(&p, k, own, &seam, &check);
            CHECK(check.on_cut && check.marked[0] && check.marked[1]);
            CHECK(check.state == (k == 1 ? PAIR_MEETS : PAIR_APART));
            NEAR(check.gap, hypot(check.mark[1].x - check.mark[0].x, check.mark[1].y - check.mark[0].y), 1e-12);
            for (int i = 0; i < PIECE_COUNT; i++) {
                Vec notch = pattern_pair_notch(&p, k, i);
                double out = hypot(check.mark[i].x - notch.x, check.mark[i].y - notch.y);
                CHECK(out > 10.0 - 1e-6 && out < 10.0 + 3.0);
                NEAR(cut_line_closest(&seam, check.mark[i], NULL, NULL, NULL), 0.0, 1e-6);
            }
            /* Carried out the same way, the marks are no further apart than
               the notches, and the pairs that sit apart still do. */
            Vec a = pattern_pair_notch(&p, k, 0), b = pattern_pair_notch(&p, k, 1);
            CHECK(check.gap <= hypot(b.x - a.x, b.y - a.y) + 0.5);
            CHECK(k == 1 || check.gap > 0.3);
        }
        free_seam(own, &seam);
    }
    p.allowance_swapped = false;

    /* Apart again, each notch is carried out to its own piece's cut line:
       an allowance away, or a little more inside a corner. */
    pattern_default_layout(&p);
    {
        CutLine own[PIECE_COUNT], seam;
        CHECK(!seam_of(&p, own, &seam));
        for (int k = 0; k < 3; k++) {
            pattern_pair_check(&p, k, own, NULL, &check);
            CHECK(check.state == PAIR_APART && check.on_cut);
            for (int i = 0; i < PIECE_COUNT; i++) {
                const Piece *pc = &p.piece[i];
                Vec notch = pattern_pair_notch(&p, k, i);
                Vec local = { check.mark[i].x - pc->offset.x, check.mark[i].y - pc->offset.y };
                double out = hypot(check.mark[i].x - notch.x, check.mark[i].y - notch.y);
                CHECK(out > 10.0 - 1e-6 && out < 10.0 + 1.0);
                NEAR(cut_line_closest(&own[i], local, NULL, NULL, NULL), 0.0, 1e-6);
            }
        }
        free_seam(own, &seam);
    }

    /* An allowance too wide for the cut line to pass a notch leaves the pair
       with no mark to check there, and says which piece's is missing. */
    pattern_set_allowance(&p, 140.0);
    check = check_pair(&p, 0);
    CHECK(check.state == PAIR_UNMARKED && check.on_cut && !check.marked[0] && !check.marked[1]);
    pattern_free(&p);

    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[0,30],[10,30],[10,0]],\"notch_vertex\":1,\"notches\":[1,2]},"
                      "{\"edge\":[[0,0],[30,0],[60,0]],\"notch_vertex\":1,\"notches\":[2]}]}",
                      &p)) {
        pattern_set_allowance(&p, 8.0);
        p.allowance_swapped = true;
        check = check_pair(&p, 0);
        CHECK(check.state == PAIR_UNMARKED && !check.marked[0] && check.marked[1]);
        pattern_free(&p);
    }

    /* Notches may be listed in any order, with or without the one the edges
       are matched by, and may sit at the ends of the edge. */
    if (parse_or_fail("{\"pieces\":["
                      "{\"edge\":[[0,0],[10,0],[20,0],[30,0]],\"notch_vertex\":2,\"notches\":[3,0]},"
                      "{\"edge\":[[0,5],[10,5],[20,5],[30,5]],\"notch_vertex\":1,\"notches\":[3,1,0]}]}",
                      &p)) {
        CHECK(pattern_pairs(&p) == 3 && pattern_match_pair(&p) == 1);
        CHECK(p.piece[0].notches == 3 && p.piece[0].notch_list[0].at == 0 &&
              p.piece[0].notch_list[1].at == 2 && p.piece[0].notch_list[2].at == 3);
        NEAR(pattern_pair_along(&p, 0, 0), 0.0, 0.0);
        NEAR(pattern_pair_along(&p, 1, 0), 20.0, 1e-12);
        NEAR(pattern_pair_along(&p, 1, 1), 10.0, 1e-12);
        NEAR(pattern_pair_along(&p, 2, 1), 30.0, 1e-12);
        /* Matched at the middle pair, the bag is 10 mm short of the facing
           before it and 10 mm long after it. */
        pattern_match_notches(&p, 1);
        NEAR(check_pair(&p, 0).gap, 10.0, 1e-9);
        CHECK(check_pair(&p, 1).state == PAIR_MEETS);
        NEAR(check_pair(&p, 2).gap, 10.0, 1e-9);
        pattern_set_allowance(&p, 6.0);
        check = check_pair(&p, 2);
        CHECK(check.state == PAIR_APART && check.on_cut);
        NEAR(check.gap, 10.0, 1e-6);
        pattern_free(&p);
    }

    /* Notches at the ends of a seam whose edges differ in length: matched at
       the middle pair the edges start together, and one runs 3 mm past the
       other at the far end. The two end notches there sit 3 mm apart on the
       cut line, whichever side it is on and whichever edge is longer. */
    for (int longer = 0; longer < 2; longer++)
        for (int swapped = 0; swapped < 2; swapped++) {
            const char *json = longer
                ? "{\"pieces\":["
                  "{\"edge\":[[0,0],[10,0],[20,0],[33,0]],\"notch_vertex\":1,\"notches\":[0,1,3]},"
                  "{\"edge\":[[0,0],[10,0],[20,0],[30,0]],\"notch_vertex\":1,\"notches\":[0,1,3]}]}"
                : "{\"pieces\":["
                  "{\"edge\":[[0,0],[10,0],[20,0],[30,0]],\"notch_vertex\":1,\"notches\":[0,1,3]},"
                  "{\"edge\":[[0,0],[10,0],[20,0],[33,0]],\"notch_vertex\":1,\"notches\":[0,1,3]}]}";
            if (!parse_or_fail(json, &p))
                continue;
            pattern_match_notches(&p, 1);
            pattern_set_allowance(&p, 10.0);
            p.allowance_swapped = swapped;
            CutLine own[PIECE_COUNT], seam;
            CHECK(seam_of(&p, own, &seam));
            free_seam(own, &seam);
            CHECK(check_pair(&p, 0).state == PAIR_MEETS);
            CHECK(check_pair(&p, 1).state == PAIR_MEETS);
            check = check_pair(&p, 2);
            CHECK(check.state == PAIR_APART && check.marked[0] && check.marked[1]);
            NEAR(check.gap, 3.0, 1e-6);
            pattern_free(&p);
        }

    /* Two quarter circles of slightly different radius, matched at the notch
       half way round, with a notch at each end too. The seam's one cut line
       stops short of where the longer edge's ends are carried out to. Those
       ends are 2.3 mm from the shorter edge's, and their marks are found
       about that far apart: the end of the seam's cut line does not stand in
       for both marks, as if they met there. */
    for (int outer = 0; outer < 2; outer++) {
        char json[4096];
        int len = snprintf(json, sizeof json, "{\"pieces\":[");
        for (int i = 0; i < PIECE_COUNT; i++) {
            double radius = i == outer ? 203.0 : 200.0;
            int steps = i ? 16 : 8;
            len += snprintf(json + len, sizeof json - (size_t)len, "%s{\"edge\":[", i ? "," : "");
            for (int k = 0; k <= steps; k++)
                len += snprintf(json + len, sizeof json - (size_t)len, "%s[%.6f,%.6f]", k ? "," : "",
                                radius * cos(acos(0.0) * k / steps), radius * sin(acos(0.0) * k / steps));
            len += snprintf(json + len, sizeof json - (size_t)len,
                            "],\"notch_vertex\":%d,\"notches\":[0,%d,%d]}", steps / 2, steps / 2, steps);
        }
        snprintf(json + len, sizeof json - (size_t)len, "]}");
        if (!parse_or_fail(json, &p))
            continue;
        pattern_match_notches(&p, 1);
        for (int w = 0; w < 6; w++) {
            static const double widths[] = { 5.0, 10.0, 20.0 };
            pattern_set_allowance(&p, widths[w / 2]);
            p.allowance_swapped = w % 2;
            CutLine own[PIECE_COUNT], seam;
            CHECK(seam_of(&p, own, &seam));
            free_seam(own, &seam);
            CHECK(check_pair(&p, 1).state == PAIR_MEETS);
            for (int k = 0; k < 3; k += 2) {
                Vec a = pattern_pair_notch(&p, k, 0), b = pattern_pair_notch(&p, k, 1);
                NEAR(hypot(b.x - a.x, b.y - a.y), 2.3, 0.05);
                check = check_pair(&p, k);
                CHECK(check.state == PAIR_APART && check.marked[0] && check.marked[1]);
                CHECK(check.gap > 1.5 && check.gap < 3.1);
            }
        }
        pattern_free(&p);
    }

    /* A piece put together by hand has just the notch it is matched by. */
    if (curve_pattern(&p, 40, 0.0)) {
        CHECK(pattern_pairs(&p) == 1 && pattern_match_pair(&p) == 0);
        CHECK(pattern_pair_along(&p, 0, 1) == p.piece[1].len_before);
        check = check_pair(&p, 0);
        CHECK(check.state == PAIR_MEETS && !check.on_cut);
        pattern_set_allowance(&p, 10.0);
        check = check_pair(&p, 0);
        CHECK(check.state == PAIR_MEETS && check.on_cut);
    }
    free(p.piece[0].pts);
    free(p.piece[1].pts);
}

static void test_rejections(void)
{
    expect_rejected("{", "not valid JSON");
    expect_rejected("[]", "\"pieces\"");
    expect_rejected("{\"pieces\":[]}", "exactly two pieces");
    expect_rejected("{\"pieces\":[{\"edge\":[[0,0],[1,1]],\"notch_vertex\":0}]}",
                    "exactly two pieces");
#define GOOD "{\"name\":\"ok\",\"edge\":[[0,0],[1,1]],\"notch_vertex\":0}"
    expect_rejected("{\"units\":\"furlong\",\"pieces\":[" GOOD "," GOOD "]}", "unknown units");
    expect_rejected("{\"pieces\":[" GOOD ",7]}", "pieces[1] must be an object");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0]],\"notch_vertex\":0}]}",
                    "at least two");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,\"a\"]],\"notch_vertex\":0}]}",
                    "pieces[1].edge[1]");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,2,3]],\"notch_vertex\":0}]}",
                    "pieces[1].edge[1]");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,1]]}]}", "notch_vertex");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,1]],\"notch_vertex\":2}]}",
                    "points 0 to 1");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,1]],\"notch_vertex\":-1}]}",
                    "points 0 to 1");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1,1]],\"notch_vertex\":0.5}]}",
                    "whole number");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[3,3],[3,3]],\"notch_vertex\":0}]}",
                    "no length");
    expect_rejected("{\"pieces\":[" GOOD ",{\"edge\":[[0,0],[1e300,1]],\"notch_vertex\":0}]}",
                    "too far out");
    expect_rejected("{\"pieces\":[" GOOD ",{\"name\":5,\"edge\":[[0,0],[1,1]],\"notch_vertex\":0}]}",
                    "name must be a string");
#define EDGE "\"edge\":[[0,0],[1,1],[2,1]],\"notch_vertex\":1"
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":1}]}", "notches must be a list");
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[1,\"2\"]}]}",
                    "pieces[1].notches[1] must be a whole number");
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[0.5]}]}", "whole number");
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[1,3]}]}",
                    "pieces[1].notches[1] is 3 but the edge has points 0 to 2");
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[-1]}]}", "points 0 to 2");
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[2,1,2]}]}", "lists point 2 twice");
    /* Notches pair up in order, so the edges need as many as each other... */
    expect_rejected("{\"pieces\":[" GOOD ",{" EDGE ",\"notches\":[0,1]}]}", "1 and 2 notches");
    /* ...and have to be matched by the same one of them. */
    expect_rejected("{\"pieces\":[{" EDGE ",\"notches\":[0,1]},{" EDGE ",\"notches\":[1,2]}]}",
                    "notch 2 along pieces[0] but notch 1 along pieces[1]");
#undef EDGE
#undef GOOD

    Pattern p;
    char *err = NULL;
    CHECK(!pattern_load("fixtures/does-not-exist.json", &p, &err));
    CHECK(err != NULL);
    free(err);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        fixture_path = argv[1];
    test_json();
    test_fixture();
    test_geometry();
    test_flip();
    test_allowance();
    test_gaps();
    test_cut_notches();
    test_seam_line();
    test_notch_pairs();
    test_rejections();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("pattern model: all checks passed\n");
    return 0;
}
