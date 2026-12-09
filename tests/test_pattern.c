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
    test_rejections();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("pattern model: all checks passed\n");
    return 0;
}
