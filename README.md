# Seam Pattern Desk

A drafting desk for walking and adjusting garment seams before cutting fabric.

The desk lays two seam edges side by side, lets you drag them together, and
snaps them into place when their notches meet. A side panel shows each seam's
length on either side of its notch, so you can see where the two edges disagree.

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
| Undo / redo a move | `Ctrl+Z` / `Ctrl+Shift+Z`. |
| Lay the edges side by side again | **Reset layout** (`R`). This also turns both edges the right way up. |
| Zoom | Scroll wheel, `+` / `-`, or the toolbar. **Fit** (`F`) shows both edges. |
| Pan | Drag empty desk, or drag with the middle button. |
| Open another pattern | **Open…** (`Ctrl+O`). |

Each notch is drawn as half a dot with a short tick, on opposite sides of the
edge for the two pieces. Both marks are always drawn above the edge lines, so
when the edges lie together the halves close into one two-coloured dot and the
ticks form one straight line, whichever edge is on top. The dashed line
between the notches shows how far apart they still are.

An edge that has been turned over is labelled "turned over" on the desk and in
the panel. It keeps its seam lengths, can be dragged, nudged and matched like
any other, and the notch ticks still take opposite sides so both stay visible.

The desk remembers where you left both edges and whether either is turned
over. Closing it and opening the same pattern file again shows the same seam;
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
make test       # model checks: file loading, seam lengths, snapping, flipping
make gui-test   # drags the edges in the real window under Xvfb, checks what is drawn, reopens it
make check      # both
```

`make gui-test` starts its own Xvfb display and closes it again, and keeps its
remembered layouts in a temporary directory rather than yours. It reads the
desk's state through `seam-desk --report FILE`, which rewrites `FILE` with the
current layout whenever it changes.
