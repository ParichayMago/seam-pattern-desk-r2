# Seam Pattern Desk

A drafting desk for walking and adjusting garment seams before cutting fabric.

The desk lays two seam edges side by side, lets you drag them together, and
snaps them into place when their notches meet. A side panel shows each seam's
length on either side of its notch, so you can see where the two edges disagree,
and lets you give the seam an allowance, which draws the line to cut along
beside each edge. A strip under the desk shows the seam with a tick for every
notch pair, and lets you walk it from pair to pair to check that the two marks
of each meet.

fixtures/pocket.json contains two named pocket edges in millimetres with intermediate notch positions.
fixtures/pocket-mirrored.json is the same pocket with the bag drawn the other way round, so it has
to be turned over (**Flip edge**) before it lies along the facing.
fixtures/pocket-notches.json is the first pocket again with a notch at each of its three inner
points, so there are three notch pairs to walk.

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
| Nudge the selected edge | Arrow keys move it 1 mm; with `Shift`, 0.1 mm. (While the seam is being walked the arrow keys step along it instead.) |
| Choose an edge from the keyboard | `1` or `2`. |
| Abandon a drag | `Esc`. |
| Set the seam allowance | Type a width in millimetres in the panel's **Width** box; the cut lines follow as you type. `Enter` or `Esc` hands the keyboard back to the desk. |
| Nudge the seam allowance | `]` widens it 1 mm and `[` narrows it; with `Shift`, 0.1 mm. The **−** and **+** buttons beside the box do the same, as do `Up` and `Down` while typing in it. |
| Put the cut lines on the other side of the seam | **Swap side** in the panel. |
| Walk the seam | **Walk seam** (`W`) starts at the first notch pair; clicking a tick on the strip under the desk starts at that pair. |
| Step to the next or the previous notch pair | `Right` or `Down`, `Left` or `Up`; they stop at the ends of the seam. `Home` and `End` go to the first and the last pair. With `Shift` the arrow keys do nothing while walking. |
| Go straight to a notch pair | Click its tick on the strip, or its row under **Notch pairs** in the panel. |
| Jump to the next notch pair that does not meet | `N`, or **Next open** beside the strip; the pairs that meet are passed over, and after the last open pair it goes round to the first. `Shift+N`, or `Shift` with the button, goes back to the open pair before. Either starts the walk if the seam is not being walked. |
| End the walk | `Esc`, `W`, or **Walk seam** again. The arrow keys nudge again. |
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

### Walking the seam

The strip along the bottom of the desk is the seam drawn out straight, from
the edges' first points on the left to their last on the right, with a tick
for every notch pair as far along it as the pair is along the seam. A tick is
red while its pair is open at the current seam allowance, its two marks
sitting apart or one of them missing, and plain, in the ink of the seam line,
once the marks meet. Pointing at a tick brings up its distances: how far apart
the pair's marks are, and how far along each edge the pair sits.

Walking the seam goes from notch pair to notch pair in order. The pair the
walk is at has a marker over its tick and its number in the strip, and is lit
on the desk: a ring of light round its notch on each of the two edges, and
round each of its marks on the cut line. A badge beside the pair and the line
under the strip say what the walk finds there:

- With a seam allowance set, the marks checked are the pair's two notches
  carried out to the cut line, the ticks drawn there: on the seam's one cut
  line while the edges lie as one seam, otherwise on each edge's own. (Where
  the seam's one cut line stops short of a notch, as at an end where one edge
  runs on past the other, that notch is carried out to its own edge's cut
  line.) They meet when they are on one spot (closer than 0.05 mm). When they
  do not, the badge gives the distance between them, for example
  "Pair 3 · 0.7 mm apart".
- With no seam allowance the pair's two notches themselves are compared, where
  they lie on the edges.
- Where an edge has no cut line beside one of the notches there is no mark to
  check, and the walk says which edge's is missing.

The distances are those between the marks as the edges lie on the desk, so
they change when an edge is dragged, turned over or matched, and when the
allowance changes; the walk follows along and stays at its pair. Walking moves
nothing itself: both edges, the cut lines, the seam allowance and the undo
history stay exactly as they are, and so does the view, unless the pair
stepped to is off the desk, when the desk is panned (never zoomed) to show it.
Where the walk is is not remembered when the desk is closed.

Every pair whose marks do not meet is marked on the desk, whether the seam is
being walked or not, with a red stretch from one of its marks to the other,
running a little way on past each so that a short one still shows. With a
seam allowance it lies along the cut line, between the pair's two ticks there;
with none, between the pair's notches on the edges. It is drawn underneath:
the cut line, the edges and the notch marks go over it exactly as they are
drawn without it. Where the marks are far apart, as when the edges are laid
side by side, the stretch is that broad only at its two ends, with a thin line
between them. A pair that meets has nothing added, and neither has one with a
mark missing, which has no two marks to join.

Beside the strip is the count of the pairs still open, for example
"2 of 5 open": those whose marks do not meet as the edges lie at this seam
allowance, together with any that have no mark to check. It follows the edges
and the allowance as they change, and reads "All 5 meet" once none is left.
**Next open** (`N`) puts the walk at the next open pair along the seam without
stopping at the ones that meet; it is greyed out when no pair is open, or the
only open one is the pair the walk is at.

The panel lists the same pairs under **Notch pairs**, one row each in order
along the seam: the pair's number, how far along each edge its notch sits
(the first edge's distance in that edge's colour, then the second's, measured
from the edge's first point), and how its marks sit at the current allowance:
"✓ meets", the distance they are apart, or "no mark". The figures follow the
edges and the allowance like the ticks do. Clicking a row puts the walk at
that pair, starting it if need be; the row of the pair the walk is at is lit.
The list takes the height left at the bottom of the panel, and a seam with
more pairs than fit scrolls within it.

The strip, the list and the count always say the same thing: a tick is red
where its row does not say "meets", the count is the number of those rows, and the marker on the strip and the lit row are at the same pair. The
lit row is kept in view as the walk moves: the list scrolls to it, and so
does the panel when the window is too short to show all of it, as it can be
once a note about the cut line has pushed the list down. (While a width is
being typed the panel stays where it is, and follows when typing is done.)
Opening another pattern ends the walk and starts its list from the top.

The notch the edges are matched by is drawn full size; a pattern's other
notches are drawn the same way, a little smaller, and are carried out to the
cut line like it.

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
- `notch_vertex` is the index (from 0) of the edge point that carries the notch the two edges are
  matched by: the one that snaps, and that **Match notches** brings together.
- `notches` is optional: the indexes of every edge point that carries a notch, for example
  `"notches": [1, 2, 3]`. The notches of the two edges pair up in order along the seam, the first on
  one edge with the first on the other, so both edges need the same number, and `notch_vertex` has
  to be the same pair on both; it counts as a notch whether it is listed or not. Without `notches`
  an edge has the one notch, and the seam the one pair.
- `units` may be `"mm"` (the default), `"cm"` or `"in"`; the desk always shows millimetres.

## Tests

```sh
make test       # model checks: file loading, seam lengths, snapping, flipping, cut lines, their notch ticks and gaps, the seam's one cut line, notch pairs
make gui-test   # drags the edges, sets an allowance, walks the seam by key, tick and list row and jumps between its open pairs in the real window under Xvfb, checks what is drawn and that strip, list and count agree, reopens it
make check      # both
```

`make gui-test` starts its own Xvfb display and closes it again, and keeps its
remembered layouts in a temporary directory rather than yours. It reads the
desk's state through `seam-desk --report FILE`, which rewrites `FILE` with the
current layout, seam allowance, cut lines and seam walk whenever they change.
