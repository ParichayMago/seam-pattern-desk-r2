# Seam Pattern Desk

A drafting desk for walking and adjusting garment seams before cutting fabric.

The desk lays two seam edges side by side, lets you drag them together, and
snaps them into place when their notches meet. A side panel shows each seam's
length on either side of its notch, so you can see where the two edges disagree,
and lets you give the seam an allowance, which draws the line to cut along
beside each edge.

fixtures/pocket.json contains two named pocket edges in millimetres with intermediate notch positions.
fixtures/pocket-mirrored.json is the same pocket with the bag drawn the other way round, so it has
to be turned over (**Flip edge**) before it lies along the facing.

## Build and run

Needs a C compiler, GTK 3 development files and `pkg-config`.

```sh
make            # builds build/seam-desk
make run        # opens the desk with fixtures/pocket.json
build/seam-desk path/to/pattern.json
```

## Using the desk

| To do this | Do this |
| --- | --- |
| Move an edge | Drag it. The edge you last touched is the selected one. |
| Match the notches | Drag one notch near the other and it snaps on, or press **Match notches** (`M`) to bring the selected edge to the other. |
| Turn an edge over | **Flip edge** (`H`) mirrors the selected edge left to right and brings its notch round onto the other edge's notch. Press it again to turn the edge back. |
| Place an edge without snapping | Hold `Ctrl` while dragging. |
| Nudge the selected edge | Arrow keys move it 1 mm; with `Shift`, 0.1 mm. |
| Choose an edge from the keyboard | `1` or `2`. |
| Abandon a drag | `Esc`. |
| Set the seam allowance | Type a width in millimetres in the panel's **Width** box; the cut lines follow as you type. `Enter` or `Esc` hands the keyboard back to the desk. |
| Nudge the seam allowance | `]` widens it 1 mm and `[` narrows it; with `Shift`, 0.1 mm. The **−** and **+** buttons beside the box do the same, as do `Up` and `Down` while typing in it. |
| Put the cut lines on the other side of the seam | **Swap side** in the panel. |
| Undo / redo a move or a change of allowance | `Ctrl+Z` / `Ctrl+Shift+Z`. |
| Lay the edges side by side again | **Reset layout** (`R`). This also turns both edges the right way up, and keeps the seam allowance. |
| Zoom | Scroll wheel, `+` / `-`, or the toolbar. **Fit** (`F`) shows both edges. |
| Pan | Drag empty desk, or drag with the middle button. |
| Open another pattern | **Open…** (`Ctrl+O`). |

Each notch is drawn as half a dot with a short tick, on opposite sides of the
edge for the two pieces. Both marks are always drawn above the edge lines, so
when the edges lie together the halves close into one two-coloured dot and the
ticks form one straight line, whichever edge is on top. The dashed line
between the notches shows how far apart they still are.

Matched notches get a green ring and a **Notches matched** badge beside them.
The badge sits just beyond a notch tick, on the side of the seam the cut line
is not on, so the seam allowance stays clear whichever side it is on. It also
keeps off the edges and their names and stays wholly on the desk; where there
is no room that close, it moves round the notch or further out, and once it
is well away a thin line joins it to the ring.

An edge that has been turned over is labelled "turned over" on the desk and in
the panel. It keeps its seam lengths, can be dragged, nudged and matched like
any other, and the notch ticks still take opposite sides so both stay visible.

With a seam allowance set, each edge gets a cut line: a dashed line in the
edge's colour that stays the allowance away from it along its whole length,
past the notch to both ends, rounding the outside of corners. The edges
themselves, the notches and the seam lengths in the panel are not changed by
it; width 0 takes the cut lines away again. Both cut lines are drawn on the
same side of their edges. Which side that is cannot be read from a pattern
file, so **Swap side** moves them across.

While the notches are matched and the two edges lie along each other, the two
cut lines are drawn as one: a single dashed line in a dark colour of its own,
since it belongs to both pieces. Where the two edges disagree it follows
whichever piece's cut line is further out, so it leaves both pieces at least
the allowance. It splits back into a cut line for each edge, in the edges' own
colours, the moment the notches part, whether by dragging, nudging or undo,
and joins again when they meet. Edges count as lying along each other when
neither strays from the other by more than a twentieth of the shorter seam's
length (5 mm for short seams); a matched edge that crosses the other at the
notch, such as a bag drawn the other way round before it is turned over,
keeps its own cut line.

Each notch is carried out to its cut line as a small tick, so that the notch
can still be snipped once the piece is trimmed to the cut line: the snip goes
where the tick meets the line. The tick lies in line with the notch, square to
the edge, and like the notch ticks the two pieces' ticks take opposite sides
of the cut line. Where the two edges run the same way through their notches
both notches are carried out along one direction, midway between the two
edges' own, so with the notches matched the two ticks meet at one point on the
seam's cut line and make one straight line that points back at the notch. Where a cut line lies
so close to its edge on the screen that the notch's own mark is in the way,
the tick on the notch's side of it is left out until you zoom in.

The panel shows the width in the box and as "Cut line … mm from the seam".
Widths run from 0 to 150 mm.

An allowance wider than the inside of a curve is round leaves no room for a
cut line beside part of the seam, so the cut line stops short there. Every
stretch of seam left without a cut line beside it is marked on the desk with a
pink band along the edge and a bar across each end of the band, so you can see
exactly where trimming by hand has to begin and stop. The panel lists the same
stretches for each edge as distances along the seam from its first point, for
example "Pocket facing: the first 75.6 mm". The marks follow the edge when it
is moved or turned over, and go when the allowance is narrowed or swapped to a
side with room. Where a cut line merely comes to a point or turns a corner on
the inside of a bend it is unbroken, and nothing is marked. A cut line too wide
for the view refits it; the view goes back as it was when the allowance is
narrowed again.

The desk remembers where you left both edges, whether either is turned over,
and the seam allowance and its side. Closing it and opening the same pattern file again shows the same seam;
**Reset layout** goes back to side by side. Each pattern file has its own remembered layout, kept in
`~/.local/state/seam-desk/layouts.ini` (or under `$XDG_STATE_HOME`), so the
pattern file itself is never changed. Undo history does not carry over.

## Pattern files

```json
{
  "units": "mm",
  "pieces": [
    { "name": "Pocket facing", "edge": [[0, 0], [18, 6], [31, 20]], "notch_vertex": 1 },
    { "name": "Pocket bag",    "edge": [[0, 0], [17, 7], [31, 22]], "notch_vertex": 1 }
  ]
}
```

- `pieces` holds exactly two edges.
- `edge` is a list of `[x, y]` points joined by straight lines; `y` grows down the desk.
- `notch_vertex` is the index (from 0) of the edge point that carries the notch.
- `units` may be `"mm"` (the default), `"cm"` or `"in"`; the desk always shows millimetres.

## Tests

```sh
make test       # model checks: file loading, seam lengths, snapping, flipping, cut lines, their notch ticks and gaps, the seam's one cut line
make gui-test   # drags the edges and sets an allowance in the real window under Xvfb, checks what is drawn, reopens it
make check      # both
```

`make gui-test` starts its own Xvfb display and closes it again, and keeps its
remembered layouts in a temporary directory rather than yours. It reads the
desk's state through `seam-desk --report FILE`, which rewrites `FILE` with the
current layout, seam allowance and cut lines whenever they change.
