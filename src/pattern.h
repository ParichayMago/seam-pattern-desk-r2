/* Seam pattern model: two edges with a notch each, placed on a desk (all in mm). */
#ifndef SEAM_PATTERN_H
#define SEAM_PATTERN_H

#include <stdbool.h>

#define PIECE_COUNT 2
/* Notches closer than this read as 0.0 mm apart, so they count as matched. */
#define MATCH_EPS_MM 0.05
/* Widest seam allowance the desk draws. */
#define MAX_ALLOWANCE_MM 150.0

typedef struct {
    double x, y;
} Vec;

/* A notch on an edge: the edge point that carries it, and how far along the
   edge from its first point that is. */
typedef struct {
    int at;
    double along;
} Notch;

typedef struct {
    char *name;
    int n;       /* number of edge points */
    Vec *pts;    /* edge points relative to the piece, y grows downwards */
    int notch;   /* index into pts: the notch the two edges are matched by */
    /* Every notch on the edge, that one included, in order along it. Left
       empty in a piece put together by hand, which then has just `notch`. */
    int notches;
    Notch *notch_list;
    Vec offset;  /* where the piece sits on the desk */
    bool flipped; /* turned over: mirrored left to right about its notch */
    double len_total;
    double len_before; /* along the edge from the first point to the notch */
    double len_after;  /* from the notch to the last point */
} Piece;

typedef struct {
    Piece piece[PIECE_COUNT];
    /* Seam allowance: how far each piece's cut line runs from its edge.
       0 means none. It never alters the edges themselves. */
    double allowance;
    bool allowance_swapped; /* cut lines on the other side of the seam */
    /* Which notch pair, counting along the seam from 0, the edges are matched by. */
    int match_pair;
} Pattern;

/* A stretch of an edge, as distances along it in mm from its first point. */
typedef struct {
    double from, to;
} Stretch;

/* A cut line: the line a piece is cut along, everywhere one seam allowance
   from its edge, on one side of it. Normally one unbroken run of points from
   square off the edge's first point to square off its last; an allowance too
   wide for a tight inside curve swallows part of the line, which can leave it
   short, in several runs, or with nothing left at all. The stretches of edge
   it then leaves with no cut line beside them are its gaps. A run that turns
   a corner or comes to a point on the inside of a bend leaves no gap: the
   line is unbroken there, and the piece can be cut along it. */
typedef struct {
    int n;          /* points in all the runs together */
    Vec *pts;       /* relative to the piece as it lies: add its offset for desk positions */
    int runs;
    int *run_start; /* runs + 1 entries: run r is pts[run_start[r]] up to pts[run_start[r + 1] - 1] */
    double *beside; /* for each point, how far along the edge the part of it the point lies beside is */
    int gaps;
    Stretch *gap;   /* in order along the edge, none touching */
    bool whole;     /* there is a cut line and it has no gaps */
} CutLine;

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
/* Desk positions tracing the edge from `from` to `to` mm along it, measured
   from its first point: both ends and the edge points between them. Writes
   at most `max` of them and returns how many there are, never more than the
   edge has points plus two. */
int piece_stretch(const Piece *pc, double from, double to, Vec *out, int max);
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

/* Notch pairs: the notches of the two edges pair up in order along the seam,
   the first on one edge with the first on the other. The pair the edges are
   matched by is pattern_match_pair; the functions above are about that one. */
int pattern_pairs(const Pattern *p);
int pattern_match_pair(const Pattern *p);
/* Desk position of piece i's notch of pair k, and how far along its edge it is. */
Vec pattern_pair_notch(const Pattern *p, int k, int i);
double pattern_pair_along(const Pattern *p, int k, int i);
/* pattern_notch_tick for pair k. */
Vec pattern_pair_tick(const Pattern *p, int k, int i);

/* Sets the seam allowance, kept within 0 to MAX_ALLOWANCE_MM. */
void pattern_set_allowance(Pattern *p, double mm);
/* Which side of piece i's edge its cut line takes: +1 for the side
   piece_notch_normal points to as the piece lies, -1 for the other. The first
   piece's allowance turns over with it; the second piece's goes on whichever
   side of its own edge faces the same way, so that with the notches matched
   and the edges lying together both cut lines run down one side of the seam. */
int pattern_cut_side(const Pattern *p, int i);
/* Works out piece i's cut line; empty when there is no allowance. Returns
   false, with *out empty, only when memory runs out. Free with cut_line_free. */
bool pattern_cut_line(const Pattern *p, int i, CutLine *out);
void cut_line_free(CutLine *c);
/* Where piece i's notch is carried out to its cut line `c`, to be snipped
   there once the piece is trimmed, and the unit direction `tick` in which its
   mark is drawn from that point. False when the cut line does not pass the
   notch: there is none, or the notch is in one of its gaps. `at` is relative
   to the piece, like the cut line's points.
   A notch is carried out square to its own edge. Where the two edges run
   through their notches within a twelfth of a turn of each other, both are
   carried the one way midway between the two, and the two marks take opposite
   sides of the cut line like the notch ticks do, so with the notches matched
   the marks lie on one straight line through the notch, one beyond the other. */
bool pattern_cut_notch(const Pattern *p, int i, const CutLine *c, Vec *at, Vec *tick);
/* The one cut line of the seam, for when the two pieces lie on the desk as one
   seam: their notches matched and neither edge straying from the other by more
   than a twentieth of the shorter seam's length (or 5 mm, if that is more).
   `line` holds the two pieces' own cut lines. Where those differ the seam's
   cut line follows whichever is further out, so it leaves both pieces at
   least the allowance, and where a piece's cut line stops short it follows
   the other's as far as that keeps clear of both edges.
   False, with *out empty, when the pieces do not lie as one seam, there is no
   such line, or memory runs out. Its points are desk positions, `beside` is
   roughly how far along the first piece's edge they are, and its gaps are not
   worked out: those belong to each piece's own cut line. */
bool pattern_seam_cut_line(const Pattern *p, const CutLine line[PIECE_COUNT], CutLine *out);
/* pattern_cut_notch for the seam's cut line: where piece i's notch is carried
   out to it, as a desk position, and which way its mark is drawn. */
bool pattern_seam_notch(const Pattern *p, int i, const CutLine *seam, Vec *at, Vec *tick);
/* How the two marks of a notch pair sit, as the pieces lie on the desk. With
   a seam allowance the marks are the pair's notches carried out to the cut
   line, where they are snipped; with none they are the notches themselves. */
typedef enum {
    PAIR_MEETS,   /* the two marks are on one spot (closer than MATCH_EPS_MM) */
    PAIR_APART,
    PAIR_UNMARKED /* a notch has no cut line beside it to be carried out to */
} PairState;

typedef struct {
    PairState state;
    bool on_cut;              /* the marks are on the cut line, not on the edges */
    bool marked[PIECE_COUNT]; /* whether each piece's notch has a mark */
    Vec mark[PIECE_COUNT];    /* desk positions of the marks */
    Vec tick[PIECE_COUNT];    /* unit direction each mark is drawn in */
    double gap;               /* how far apart the marks are, when both are there */
} PairCheck;

/* Checks pair k. `line` holds the two pieces' own cut lines and `seam` the
   seam's one cut line while the pieces lie as one seam, else NULL: the marks
   are taken on whichever the desk draws. Where the seam's cut line stops
   short of a notch, as at an end where that notch's edge runs on past the
   other, the notch is carried out to its own piece's cut line instead. */
void pattern_pair_check(const Pattern *p, int k, const CutLine line[PIECE_COUNT], const CutLine *seam,
                        PairCheck *out);

/* Total length of the cut line's runs. */
double cut_line_length(const CutLine *c);
/* The cut line's point closest to `p` (in the line's own coordinates) and its
   distance, or a negative distance when the line is empty. Also gives the run
   that point is in and how far along that run it lies. */
double cut_line_closest(const CutLine *c, Vec p, Vec *at, int *run, double *along);

#endif
