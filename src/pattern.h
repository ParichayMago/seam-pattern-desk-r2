/* Seam pattern model: two edges with a notch each, placed on a desk (all in mm). */
#ifndef SEAM_PATTERN_H
#define SEAM_PATTERN_H

#include <stdbool.h>

#define PIECE_COUNT 2
/* Notches closer than this read as 0.0 mm apart, so they count as matched. */
#define MATCH_EPS_MM 0.05

typedef struct {
    double x, y;
} Vec;

typedef struct {
    char *name;
    int n;       /* number of edge points */
    Vec *pts;    /* edge points relative to the piece, y grows downwards */
    int notch;   /* index into pts */
    Vec offset;  /* where the piece sits on the desk */
    bool flipped; /* turned over: mirrored left to right about its notch */
    double len_total;
    double len_before; /* along the edge from the first point to the notch */
    double len_after;  /* from the notch to the last point */
} Piece;

typedef struct {
    Piece piece[PIECE_COUNT];
} Pattern;

/* Both return false and set *err (caller frees) when the file is unusable.
   On success the pieces are laid out side by side (pattern_default_layout). */
bool pattern_parse(const char *json_text, Pattern *out, char **err);
bool pattern_load(const char *path, Pattern *out, char **err);
void pattern_free(Pattern *p);

/* As loaded: neither piece turned over, side by side with a clear gap, first
   piece at the desk origin. */
void pattern_default_layout(Pattern *p);

Vec piece_point(const Piece *pc, int i);   /* desk position of edge point i */
Vec piece_notch(const Piece *pc);          /* desk position of the notch */
/* Unit normal of the edge at the notch (tangent turned a quarter turn). */
Vec piece_notch_normal(const Piece *pc);
/* Unit direction in which piece i's notch tick is drawn, square to its edge.
   The two ticks never point within a quarter turn of each other, whichever
   way the pieces are turned, so one notch mark cannot lie on top of the other. */
Vec pattern_notch_tick(const Pattern *p, int i);
/* Unit direction of the edge at its first (end = 0) or last (end = 1) point. */
Vec piece_end_direction(const Piece *pc, int end);
/* Shortest distance from a desk position to the edge. */
double piece_distance(const Piece *pc, Vec desk);
void piece_bounds(const Piece *pc, Vec *min, Vec *max);
void pattern_bounds(const Pattern *p, Vec *min, Vec *max);

/* Offset from piece `a`'s notch to the other notch, and its length. */
Vec pattern_notch_delta(const Pattern *p);
double pattern_notch_gap(const Pattern *p);
bool pattern_matched(const Pattern *p);

/* Where piece `moving` should land if dropped at `proposed`: when that would
   bring its notch within `radius` of the other notch, the offset that puts the
   two notches exactly together; otherwise `proposed` unchanged. */
Vec pattern_snap(const Pattern *p, int moving, Vec proposed, double radius, bool *snapped);
/* Moves piece `moving` so its notch sits on the other piece's notch. */
void pattern_match_notches(Pattern *p, int moving);
/* Turns piece `moving` over (or back) and brings its notch round onto the
   other piece's notch. */
void pattern_flip(Pattern *p, int moving);

#endif
