#!/usr/bin/env python3
"""Drives the real Seam Pattern Desk window on a private Xvfb display.

Drags one pocket edge onto the other with xdotool and checks, through the
app's --report file, that the notches snap together, that undo, nudging, Esc
and the keyboard shortcuts behave, that both notch marks stay visible when the
edges lie on top of each other, that an edge can be turned over onto the other
one's notch, that closing and reopening the desk brings both edges back as
they were left, and that a seam allowance typed or nudged in the side panel
draws a cut line beside each edge at once without moving the edges, with each
notch carried out to it as a tick that lines up with the other edge's when the
notches are matched, with any stretch of seam the cut line cannot run beside
marked on the desk and listed in the panel, that the two cut lines are drawn
as one across the seam while the notches are matched and as two again once the
edges part, and that the "Notches matched" badge covers no cut line on either
side of the seam, and that the seam can be walked from notch pair to notch
pair with the arrow keys or by clicking the ticks of the seam strip, which
lights the pair on both edges and says how far apart its marks sit, without
moving the edges or the cut lines. Run with `make gui-test`.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build", "seam-desk")
GRAB = os.path.join(ROOT, "build", "grab")
# The two edges' colours as drawn on the desk (PIECE_RGB in src/main.c).
EDGE_COLOURS = ((29, 95, 166), (204, 81, 23))
SEAM_COLOUR = (33, 38, 51)  # the seam's one cut line (SEAM_RGB in src/main.c)
FIXTURE = os.path.join(ROOT, "fixtures", "pocket.json")
MIRRORED = os.path.join(ROOT, "fixtures", "pocket-mirrored.json")  # bag drawn the other way round
NOTCHED = os.path.join(ROOT, "fixtures", "pocket-notches.json")  # the pocket with three notch pairs
DEADLINE = time.monotonic() + 420  # hard stop for the whole run


class Failure(Exception):
    pass


def read_report(path):
    try:
        with open(path) as f:
            return dict(line.rstrip("\n").split("=", 1) for line in f if "=" in line)
    except FileNotFoundError:
        return {}


def pair(text):
    a, b = text.split(",")
    return float(a), float(b)


class Desk:
    def __init__(self, report_path, env):
        self.report_path = report_path
        self.env = env

    def xdo(self, *args):
        subprocess.run(["xdotool", *map(str, args)], env=self.env, check=True, timeout=10)

    def wait(self, what, predicate, timeout=4.0):
        """Polls the report until predicate(report) holds; returns the report."""
        end = min(time.monotonic() + timeout, DEADLINE)
        report = {}
        while time.monotonic() < end:
            report = read_report(self.report_path)
            try:
                if report and predicate(report):
                    return report
            except KeyError:
                pass
            time.sleep(0.05)
        raise Failure(f"{what}: not reached; last report was {report}")

    def notch(self, piece):
        x, y = pair(read_report(self.report_path)[f"piece{piece}.notch_screen"])
        return int(x), int(y)

    def drag(self, start, end, release=True, steps=12):
        self.xdo("mousemove", *start)
        time.sleep(0.1)
        self.xdo("mousedown", 1)
        for i in range(1, steps + 1):
            x = start[0] + (end[0] - start[0]) * i // steps
            y = start[1] + (end[1] - start[1]) * i // steps
            self.xdo("mousemove", x, y)
            time.sleep(0.02)
        if release:
            self.xdo("mouseup", 1)

    def key(self, *keys):
        self.xdo("key", *keys)

    def click(self, point):
        self.xdo("mousemove", *point)
        time.sleep(0.1)
        self.xdo("click", 1)

    def control(self, name):
        """Screen position of a side panel control, from the report."""
        x, y = pair(read_report(self.report_path)[name])
        return int(x), int(y)

    def grab(self, left, top, width, height):
        """The screen pixels of a rectangle, as RGB bytes row by row."""
        out = self.report_path + ".ppm"
        subprocess.run([GRAB, *map(str, (left, top, width, height)), out], env=self.env, check=True, timeout=10)
        with open(out, "rb") as f:
            header = [f.readline().split() for _ in range(3)]
            pixels = f.read()
        if (header[0] != [b"P6"] or header[1] != [str(width).encode(), str(height).encode()]
                or len(pixels) != width * height * 3):
            raise Failure("could not read the screen grab")
        return pixels

    def drawn_along(self, path, colour, tolerance=75, clear_of=None):
        """Walks a line across the screen in 2 px steps and tells, for each step,
        whether a pixel of the given colour lies on it (within 1 px). Steps
        within 16 px of `clear_of`, where notch ticks are drawn, are left out."""
        left = min(x for x, _ in path) - 3
        top = min(y for _, y in path) - 3
        width = max(x for x, _ in path) + 4 - left
        height = max(y for _, y in path) + 4 - top
        pixels = self.grab(left, top, width, height)

        def inked(x, y):
            for row in range(y - 1, y + 2):
                for col in range(x - 1, x + 2):
                    at = ((row - top) * width + (col - left)) * 3
                    if all(abs(a - b) <= tolerance for a, b in zip(pixels[at:at + 3], colour)):
                        return True
            return False

        hits = []
        for (x0, y0), (x1, y1) in zip(path, path[1:]):
            steps = max(1, int(((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5 / 2))
            for i in range(steps):
                x, y = round(x0 + (x1 - x0) * i / steps), round(y0 + (y1 - y0) * i / steps)
                if clear_of is None or (x - clear_of[0]) ** 2 + (y - clear_of[1]) ** 2 > 16 ** 2:
                    hits.append(inked(x, y))
        return hits

    def marked_along(self, path, clear_of=None, reach=6):
        """Walks a line across the screen in 2 px steps and counts, at each
        step, the pixels within `reach` of it that are in the colour that
        marks seam with no cut line beside it (GAP_RGB in src/main.c): a pink
        that neither edge, their glow, the paper nor the grid comes near, nor
        the red stretch of an open notch pair where an edge or its glow
        crosses it.
        Steps close to `clear_of`, where a notch mark lies on top, are left out."""
        left = min(x for x, _ in path) - reach - 1
        top = min(y for _, y in path) - reach - 1
        width = max(x for x, _ in path) + reach + 2 - left
        height = max(y for _, y in path) + reach + 2 - top
        pixels = self.grab(left, top, width, height)

        def marked(x, y):
            count = 0
            for row in range(y - reach, y + reach + 1):
                for col in range(x - reach, x + reach + 1):
                    at = ((row - top) * width + (col - left)) * 3
                    red, green, blue = pixels[at:at + 3]
                    count += red > 160 and red > green + 40 and blue > green + 16
            return count

        counts = []
        for (x0, y0), (x1, y1) in zip(path, path[1:]):
            steps = max(1, int(((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5 / 2))
            for i in range(steps):
                x, y = round(x0 + (x1 - x0) * i / steps), round(y0 + (y1 - y0) * i / steps)
                if clear_of is None or (x - clear_of[0]) ** 2 + (y - clear_of[1]) ** 2 > 22 ** 2:
                    counts.append(marked(x, y))
        return counts

    def colours_near(self, centre, radius):
        """Counts the screen pixels of each edge's colour within radius of centre."""
        size = 2 * radius + 1
        pixels = self.grab(centre[0] - radius, centre[1] - radius, size, size)
        counts = [0] * len(EDGE_COLOURS)
        for row in range(size):
            for col in range(size):
                if (row - radius) ** 2 + (col - radius) ** 2 > radius ** 2:
                    continue
                pixel = pixels[(row * size + col) * 3:(row * size + col) * 3 + 3]
                for i, colour in enumerate(EDGE_COLOURS):
                    if all(abs(a - b) <= 30 for a, b in zip(pixel, colour)):
                        counts[i] += 1
        return counts


def wait_shown(desk):
    """Waits for the window to be laid out with both edges; returns the report."""
    desk.wait("window shown with both edges",
              lambda r: r["loaded"] == "1" and pair(r["canvas"].split(",", 2)[2])[0] > 100
              and "piece1.notch_screen" in r)
    time.sleep(0.5)  # let the first layout settle before reading positions
    return read_report(desk.report_path)


def on_canvas(report, piece):
    x, y = pair(report[f"piece{piece}.notch_screen"])
    left, top, width, height = map(float, report["canvas"].split(","))
    return left < x < left + width and top < y < top + height


def run_checks(desk):
    start = wait_shown(desk)
    assert_that(start["matched"] == "0", "edges start apart")
    assert_that(float(start["notch_gap"]) > 50, "edges start well apart")
    bag_home = start["piece1.offset"]

    # Drag the pocket bag by its notch to a few pixels short of the facing's notch.
    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 7, facing[1] - 4), release=False)
    held = desk.wait("notches snap while still dragging",
                     lambda r: r["matched"] == "1" and r["dragging"] == "1")
    assert_that(held["selected"] == "1", "the dragged edge becomes the selected one")
    assert_that(held["piece0.offset"] == start["piece0.offset"], "the other edge stays put")
    desk.xdo("mouseup", 1)
    dropped = desk.wait("match kept after release",
                        lambda r: r["matched"] == "1" and r["dragging"] == "0" and r["undo"] == "1")
    assert_that(float(dropped["notch_gap"]) == 0.0, "notches coincide exactly")
    assert_that(desk.notch(0) == desk.notch(1), "notches drawn on the same spot")
    assert_that(dropped["scale"] == start["scale"], "view does not jump while dragging")

    # With the edges together, both notch marks stay visible whichever edge is on top.
    spot = desk.notch(0)
    desk.xdo("mousemove", spot[0] + 200, spot[1] + 250)  # keep the pointer and hover glow away
    for top in ("1", "0"):
        desk.key("1" if top == "0" else "2")
        desk.wait(f"edge {top} selected, so drawn on top", lambda r: r["selected"] == top)
        time.sleep(0.3)
        counts = desk.colours_near(spot, 5)
        assert_that(min(counts) >= 12,
                    f"both notch marks visible at the matched notch with edge {top} on top "
                    f"(pixels per colour: {counts})")
    assert_that(read_report(desk.report_path)["undo"] == "1", "choosing an edge is not an undo step")

    check_flip(desk, start)

    # Undo and redo the drag.
    desk.key("ctrl+z")
    desk.wait("undo puts the bag back", lambda r: r["piece1.offset"] == bag_home and r["undo"] == "0")
    desk.key("ctrl+shift+z")
    desk.wait("redo matches again", lambda r: r["matched"] == "1" and r["undo"] == "1")

    # Arrow keys nudge the selected edge: 1 mm, or 0.1 mm with Shift.
    desk.key("Right")
    r = desk.wait("1 mm nudge breaks the match", lambda r: r["matched"] == "0")
    assert_that(abs(float(r["notch_gap"]) - 1.0) < 1e-6, "nudge moved exactly 1 mm")
    desk.key("shift+Left")
    r = desk.wait("fine nudge", lambda r: abs(float(r["notch_gap"]) - 0.9) < 1e-6)

    # M brings the selected edge's notch back onto the other one.
    desk.key("m")
    desk.wait("M matches the notches", lambda r: r["matched"] == "1")

    # Dragging with Ctrl held places freely, and Esc abandons the drag.
    desk.key("r")
    desk.wait("reset lays the edges apart", lambda r: r["piece1.offset"] == bag_home and r["matched"] == "0")
    time.sleep(0.2)
    undo_before = read_report(desk.report_path)["undo"]
    facing, bag = desk.notch(0), desk.notch(1)
    desk.xdo("keydown", "ctrl")
    try:
        desk.drag(facing, (bag[0] + 4, bag[1]), release=False)
        r = desk.wait("Ctrl-drag does not snap",
                      lambda r: r["dragging"] == "1" and 0.05 < float(r["notch_gap"]) < 3.0)
        assert_that(r["matched"] == "0", "Ctrl-drag leaves the notches apart")
    finally:
        desk.xdo("keyup", "ctrl")
    desk.key("Escape")
    r = desk.wait("Esc cancels the drag", lambda r: r["dragging"] == "0")
    assert_that(r["piece0.offset"] == start["piece0.offset"], "Esc puts the edge back")
    desk.xdo("mouseup", 1)
    time.sleep(0.2)
    assert_that(read_report(desk.report_path)["undo"] == undo_before, "a cancelled drag is not an undo step")

    # Scrolling zooms about the pointer, so the notch under it stays put.
    desk.xdo("mousemove", *bag)
    desk.xdo("click", 4)
    r = desk.wait("scroll zooms in", lambda r: float(r["scale"]) > float(start["scale"]) * 1.05)
    near = desk.notch(1)
    assert_that(abs(near[0] - bag[0]) <= 1 and abs(near[1] - bag[1]) <= 1, "zoom keeps the point under the pointer")


def check_flip(desk, start):
    """H turns the selected edge over and brings its notch onto the other one."""
    spot = desk.notch(0)
    before = read_report(desk.report_path)
    assert_that(before["piece1.flipped"] == "0" and before["matched"] == "1", "bag starts the right way up, matched")
    bag_start = tuple(map(int, before["piece1.ends_screen"].split(",")[:2]))
    assert_that(bag_start[0] < spot[0], "bag's first point starts left of its notch")
    desk.xdo("mousemove", spot[0] + 200, spot[1] + 250)
    time.sleep(0.3)
    assert_that(desk.colours_near(bag_start, 6)[1] >= 10, "bag's first point is drawn where reported")

    desk.key("2")
    desk.wait("bag selected", lambda r: r["selected"] == "1")
    desk.key("h")
    flipped = desk.wait("bag turned over", lambda r: r["piece1.flipped"] == "1")
    assert_that(flipped["matched"] == "1" and desk.notch(1) == spot, "its notch is on the facing's notch")
    assert_that(flipped["piece0.flipped"] == "0" and flipped["piece0.offset"] == start["piece0.offset"],
                "the facing is left alone")
    x0, y0, x1, y1 = map(int, flipped["piece1.ends_screen"].split(","))
    assert_that(abs((x0 - spot[0]) - (spot[0] - bag_start[0])) <= 1 and abs(y0 - bag_start[1]) <= 1,
                "the bag's first point is mirrored across its notch")
    # The turned-over edge is really drawn there, and no longer where it was.
    time.sleep(0.3)
    assert_that(desk.colours_near((x0, y0), 6)[1] >= 10, "turned-over bag drawn on its new side")
    assert_that(desk.colours_near(bag_start, 6)[1] == 0, "bag no longer drawn on its old side")
    # Both notch marks still show where the two edges now cross.
    for top in ("0", "1"):
        desk.key("1" if top == "0" else "2")
        desk.wait(f"edge {top} on top", lambda r: r["selected"] == top)
        time.sleep(0.3)
        counts = desk.colours_near(spot, 5)
        assert_that(min(counts) >= 12,
                    f"both notch marks visible with the bag turned over and edge {top} on top "
                    f"(pixels per colour: {counts})")

    # The turned-over edge can be dragged by its new shape, and snaps back on.
    desk.drag((x0, y0), (x0 + 90, y0 + 20))
    moved = desk.wait("turned-over bag dragged away", lambda r: r["matched"] == "0" and r["dragging"] == "0")
    assert_that(moved["piece1.flipped"] == "1" and moved["selected"] == "1", "it stays turned over while moved")
    desk.drag(desk.notch(1), (spot[0] - 6, spot[1] + 5))
    desk.wait("turned-over bag snaps onto the facing's notch",
              lambda r: r["matched"] == "1" and r["dragging"] == "0" and r["piece1.flipped"] == "1")

    # Undo steps back through the drags and the flip, to where this check began.
    for _ in range(3):
        desk.key("ctrl+z")
    back = desk.wait("undo turns the bag back", lambda r: r["piece1.flipped"] == "0" and r["undo"] == before["undo"])
    assert_that(back["piece1.offset"] == before["piece1.offset"] and back["matched"] == "1",
                "undo restores the bag exactly")
    desk.key("ctrl+shift+z", "ctrl+shift+z", "ctrl+shift+z")
    desk.wait("redo turns it over again", lambda r: r["piece1.flipped"] == "1" and r["redo"] == "0")
    desk.key("h")
    desk.wait("H again turns it back", lambda r: r["piece1.flipped"] == "0" and r["matched"] == "1")
    for _ in range(4):
        desk.key("ctrl+z")
    desk.wait("back to the single drag",
              lambda r: r["undo"] == before["undo"] and r["piece1.flipped"] == "0" and r["matched"] == "1")


def check_reopening(launch, close, fixture_copy):
    """Closing the desk must keep where both edges were left, per pattern file."""
    app, desk = launch(FIXTURE)
    start = wait_shown(desk)
    home = (start["piece0.offset"], start["piece1.offset"])

    # Move both edges: match the bag onto the facing, then shift the facing away.
    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 5, facing[1] + 3))
    desk.wait("bag matched onto the facing", lambda r: r["matched"] == "1" and r["dragging"] == "0")
    desk.key("1")
    desk.wait("facing selected", lambda r: r["selected"] == "0")
    desk.key("Down", "Down", "Down", "shift+Right")
    left = desk.wait("facing nudged away", lambda r: r["piece0.offset"] != home[0] and r["undo"] == "5")
    assert_that(left["piece1.offset"] != home[1], "both edges are away from the start")
    close(app, desk, "keyboard")

    app, desk = launch(FIXTURE)
    back = wait_shown(desk)
    for key in ("piece0.offset", "piece1.offset", "selected", "notch_gap"):
        assert_that(back[key] == left[key], f"{key} is the same after reopening ({back[key]} vs {left[key]})")
    assert_that(on_canvas(back, 0) and on_canvas(back, 1), "reopened view shows both edges")

    # Turn the facing over and stop the desk from outside straight away: still remembered.
    desk.key("h")
    matched = desk.wait("facing turned over before stopping",
                        lambda r: r["matched"] == "1" and r["piece0.flipped"] == "1")
    close(app, desk, "signal")
    app, desk = launch(FIXTURE)
    back = wait_shown(desk)
    assert_that(back["matched"] == "1", "a match is still a match after reopening")
    assert_that(back["piece0.flipped"] == "1" and back["piece1.flipped"] == "0",
                "the turned-over edge is still turned over after reopening")
    for key in ("piece0.offset", "piece1.offset"):
        assert_that(back[key] == matched[key], f"{key} kept when stopped by a signal")
    x0, _, x1, _ = map(int, back["piece0.ends_screen"].split(","))
    assert_that(x0 > x1, "the reopened facing is drawn turned over")
    assert_that(on_canvas(back, 0) and all(0 < x < 829 for x in (x0, x1)), "and fits in the reopened view")
    close(app, desk, "keyboard")

    # Another pattern file has its own layout and starts side by side.
    app, desk = launch(fixture_copy)
    other = wait_shown(desk)
    assert_that((other["piece0.offset"], other["piece1.offset"]) == home, "a different file starts laid out apart")
    close(app, desk, "keyboard")

    # Reset layout is remembered too.
    app, desk = launch(FIXTURE)
    wait_shown(desk)
    desk.key("r")
    desk.wait("reset", lambda r: (r["piece0.offset"], r["piece1.offset"]) == home and r["piece0.flipped"] == "0")
    close(app, desk, "keyboard")
    app, desk = launch(FIXTURE)
    back = wait_shown(desk)
    assert_that((back["piece0.offset"], back["piece1.offset"]) == home and back["piece0.flipped"] == "0",
                "reset layout kept after reopening")
    close(app, desk, "keyboard")


def check_mirrored_flow(launch, close):
    """A bag drawn mirrored: drag it on, snap, turn it over to lie along the facing, reopen."""
    app, desk = launch(MIRRORED)
    start = wait_shown(desk)
    assert_that(start["matched"] == "0" and start["piece1.flipped"] == "0", "mirrored pocket starts apart")

    def ends(report, piece):
        x0, y0, x1, y1 = map(int, report[f"piece{piece}.ends_screen"].split(","))
        return (x0, y0), (x1, y1)

    def apart(p, q):
        return max(abs(p[0] - q[0]), abs(p[1] - q[1]))

    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 8, facing[1] - 5))
    snapped = desk.wait("mirrored bag snaps onto the facing's notch",
                        lambda r: r["matched"] == "1" and r["dragging"] == "0")
    px_per_mm = float(snapped["scale"])
    # Still the wrong way round: its ends are far from the facing's ends.
    assert_that(apart(ends(snapped, 1)[0], ends(snapped, 0)[0]) > 40 * px_per_mm,
                "before turning over, the bag runs off the other way")

    desk.key("h")
    turned = desk.wait("bag turned over", lambda r: r["piece1.flipped"] == "1")
    assert_that(turned["matched"] == "1" and desk.notch(1) == facing, "notches still together after turning over")
    # Now it lies along the facing: both pairs of ends within a few millimetres.
    for which, name in ((0, "first"), (1, "last")):
        gap = apart(ends(turned, 1)[which], ends(turned, 0)[which])
        assert_that(gap <= 4 * px_per_mm, f"turned-over bag's {name} point lies by the facing's ({gap} px apart)")
    desk.xdo("mousemove", facing[0] + 200, facing[1] + 250)
    time.sleep(0.3)
    counts = desk.colours_near(facing, 5)
    assert_that(min(counts) >= 12, f"both notch marks visible on the lined-up seam (pixels per colour: {counts})")
    close(app, desk, "keyboard")

    app, desk = launch(MIRRORED)
    back = wait_shown(desk)
    for key in ("piece0.offset", "piece1.offset", "piece0.flipped", "piece1.flipped", "matched", "selected"):
        assert_that(back[key] == turned[key], f"{key} is the same after reopening ({back[key]} vs {turned[key]})")
    for which in (0, 1):
        assert_that(apart(ends(back, 1)[which], ends(back, 0)[which]) <= 4 * float(back["scale"]),
                    "reopened bag still lies along the facing")
    close(app, desk, "keyboard")


def cut_points(report, piece):
    """Where a piece's cut line starts, passes its notch and stops, on screen."""
    x0, y0, xm, ym, x1, y1 = map(int, report[f"piece{piece}.cut_screen"].split(","))
    return (x0, y0), (xm, ym), (x1, y1)


def edge_points(report, piece):
    x0, y0, x1, y1 = map(int, report[f"piece{piece}.ends_screen"].split(","))
    xn, yn = map(int, report[f"piece{piece}.notch_screen"].split(","))
    return (x0, y0), (xn, yn), (x1, y1)


def span(p, q):
    return ((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2) ** 0.5


def cut_notch(report, piece):
    """Where a piece's notch mark on its cut line starts and stops, on screen."""
    x0, y0, x1, y1 = map(float, report[f"piece{piece}.cut_notch"].split(","))
    return (x0, y0), (x1, y1)


def off_line(point, a, b):
    """How far a point lies from the straight line through a and b."""
    return abs((b[0] - a[0]) * (point[1] - a[1]) - (b[1] - a[1]) * (point[0] - a[0])) / span(a, b)


def off_path(point, path):
    """How far a point lies from a line drawn through the points of path."""
    best = None
    for a, b in zip(path, path[1:]):
        length2 = span(a, b) ** 2
        t = ((point[0] - a[0]) * (b[0] - a[0]) + (point[1] - a[1]) * (b[1] - a[1])) / length2 if length2 else 0.0
        t = max(0.0, min(1.0, t))
        d = span(point, (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])))
        best = d if best is None else min(best, d)
    return best


CLEAR_SPOT = (780, 110)  # a place on the desk to park the pointer, away from everything drawn

EDGE_KEYS = ("piece0.offset", "piece1.offset", "piece0.ends_screen", "piece1.ends_screen",
             "piece0.notch_screen", "piece1.notch_screen", "piece0.flipped", "piece1.flipped",
             "matched", "notch_gap", "scale")


def dashed_along(desk, path, colour, what):
    """A line through the points of path is drawn as dashes in the colour all the
    way along: about half of every stretch of it is inked."""
    hits = desk.drawn_along(path, colour)
    for part in range(6):
        stretch = hits[len(hits) * part // 6:len(hits) * (part + 1) // 6]
        inked = sum(stretch) / len(stretch)
        assert_that(0.3 <= inked <= 0.85, f"{what} is dashed along sixth {part + 1} of its length ({inked:.0%} inked)")


def check_cut_lines_drawn(desk, report, width, what, lying_together=False):
    """Both edges have a cut line `width` mm from them, end to end, each with its
    notch carried out to it. Apart, each is drawn in its edge's colour; lying
    together with the notches matched, the two are drawn as one for the seam."""
    px = width * float(report["scale"])
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    assert_that(report["seam_cut"] == ("1" if lying_together else "0"),
                f"{what}: {'one cut line for the seam' if lying_together else 'a cut line for each edge'}")
    seam = screen_path(report["seam_cut_path"]) if lying_together else None
    own = [screen_path(report[f"piece{piece}.cut_path"]) for piece in (0, 1)]
    if lying_together:
        # The seam's cut line: one unbroken line, drawn as dashes in a colour
        # of its own, that keeps to one or other of the two edges' cut lines
        # and so stays the allowance clear of both edges.
        assert_that(report["seam_cut_runs"] == "1", f"{what}: the seam's cut line is unbroken")
        dashed_along(desk, seam, SEAM_COLOUR, f"{what}: the seam's cut line")
        for point in seam:
            assert_that(min(off_path(point, path) for path in own) <= 1.5,
                        f"{what}: the seam's cut line follows the edges' own at {point}")
            for piece in (0, 1):
                clear = off_path(point, screen_path(report[f"piece{piece}.path"]))
                assert_that(clear >= px - 2, f"{what}: the seam's cut line is {width} mm clear of edge {piece} "
                                             f"at {point} ({clear:.1f} px, want {px:.1f})")
        for end, name in ((0, "start"), (-1, "end")):
            assert_that(min(span(seam[end], path[end]) for path in own) <= 2.5 + 0.3 * float(report["scale"]),
                        f"{what}: the seam's cut line runs to the {name} of the seam")
        # Neither edge's own cut line is drawn as well.
        ticks_at = cut_notch(report, 0)[0]
        for piece in (0, 1):
            hits = desk.drawn_along(own[piece], EDGE_COLOURS[piece], tolerance=40, clear_of=ticks_at)
            assert_that(sum(hits) == 0, f"{what}: edge {piece}'s own cut line is not drawn too ({sum(hits)} steps)")
    for piece in (0, 1):
        assert_that(report[f"piece{piece}.cut_runs"] == "1" and report[f"piece{piece}.cut_whole"] == "1",
                    f"{what}: edge {piece} has one unbroken cut line")
        cut, edge = cut_points(report, piece), edge_points(report, piece)
        # It starts square off the edge's first point and stops square off its
        # last, so it runs the whole seam, past the notch in both directions.
        for which, name in ((0, "first"), (2, "last")):
            assert_that(abs(span(cut[which], edge[which]) - px) <= 2.5,
                        f"{what}: edge {piece}'s cut line reaches its {name} point, {width} mm off "
                        f"({span(cut[which], edge[which]):.1f} px, want {px:.1f})")
        gap = float(report[f"piece{piece}.cut_from_notch"])
        assert_that(width - 0.001 <= gap <= width * 1.03 + 0.001,
                    f"{what}: edge {piece}'s cut line passes its notch {width} mm away ({gap})")
        assert_that(span(cut[0], cut[1]) > 100 and span(cut[1], cut[2]) > 100,
                    f"{what}: edge {piece}'s cut line runs on well past its notch both ways")
        path = own[piece]
        assert_that(path[0] == cut[0] and path[-1] == cut[2], f"{what}: edge {piece}'s cut line listed end to end")
        if not lying_together:
            # It is really drawn there, as dashes in that edge's colour, and
            # nothing is drawn along it in the colour of a seam's one cut line.
            dashed_along(desk, path, EDGE_COLOURS[piece], f"{what}: edge {piece}'s cut line")
            # (The dark line and label between two unmatched notches may cross it.)
            hits = desk.drawn_along(path, SEAM_COLOUR)
            assert_that(sum(hits) <= len(hits) // 10,
                        f"{what}: no seam cut line along edge {piece}'s ({sum(hits)} of {len(hits)} steps)")
        else:
            path = seam
        # The edge itself is still drawn where it was.
        for point in edge:
            count = desk.colours_near(point, 6)[piece]
            assert_that(count >= 10, f"{what}: edge {piece} itself is still drawn at {point} ({count} px)")
        # Its notch is carried out to the cut line: a short tick that starts on
        # the cut line, in line with the notch, and is drawn in the edge's colour.
        start, stop = cut_notch(report, piece)
        assert_that(off_path(start, path) <= 1.5, f"{what}: edge {piece}'s notch tick starts on the cut line")
        assert_that(7 <= span(start, stop) <= 12, f"{what}: edge {piece}'s notch tick is a small one")
        assert_that(abs(span(start, edge[1]) - px) <= 0.03 * px + 2,
                    f"{what}: edge {piece}'s notch tick is {width} mm out from its notch")
        assert_that(off_line(edge[1], start, stop) <= 1.5, f"{what}: edge {piece}'s notch tick points at its notch")
        inner = (round(start[0] + 0.3 * (stop[0] - start[0])), round(start[1] + 0.3 * (stop[1] - start[1])))
        hits = desk.drawn_along([inner, (round(stop[0]), round(stop[1]))], EDGE_COLOURS[piece])
        assert_that(sum(hits) >= len(hits) - 1 and len(hits) >= 3,
                    f"{what}: edge {piece}'s notch tick is drawn on its cut line ({hits})")
    # The two ticks take opposite sides of the cut line, so both show.
    ticks = [cut_notch(report, piece) for piece in (0, 1)]
    ways = [(stop[0] - start[0], stop[1] - start[1]) for start, stop in ticks]
    assert_that(ways[0][0] * ways[1][0] + ways[0][1] * ways[1][1] < 0,
                f"{what}: the two notch ticks point opposite ways from the cut line")
    if lying_together:
        # With the notches matched they make one straight line through the notch.
        notch = edge_points(report, 0)[1]
        far = max((point for tick in ticks for point in tick), key=lambda point: span(point, notch))
        for point in (point for tick in ticks for point in tick):
            assert_that(off_line(point, notch, far) <= 1.5,
                        f"{what}: the two notch ticks line up ({point} is {off_line(point, notch, far):.1f} px off)")
        assert_that(ticks[0][0] == ticks[1][0], f"{what}: the two notch ticks meet on the seam's cut line")


def check_allowance(launch, close):
    """A seam allowance set in the panel draws cut lines at once and leaves the edges alone."""
    app, desk = launch(FIXTURE)
    start = wait_shown(desk)
    assert_that(start["allowance"] == "0.000" and start["panel_cut_line"] == "none",
                "a pattern starts with no seam allowance")
    assert_that(start["piece0.cut_runs"] == "0" and "piece0.cut_screen" not in start, "and no cut line")
    assert_that(start["width_box_text"] == "0.0", "the width box shows 0.0")

    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 6, facing[1] + 4))
    matched = desk.wait("bag matched onto the facing", lambda r: r["matched"] == "1" and r["dragging"] == "0")

    # Type a width: the cut lines follow each keystroke, before Enter is pressed.
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard", lambda r: r["width_box_focus"] == "1")
    desk.key("ctrl+a")
    desk.xdo("type", "1")
    one = desk.wait("cut lines appear at the first digit",
                    lambda r: r["allowance"] == "1.000" and "piece1.cut_screen" in r)
    assert_that(one["width_box_text"] == "1" and one["width_box_focus"] == "1", "typing is not interrupted")
    assert_that(one["panel_cut_line"] == "1.0 mm from the seam", "the panel shows the width so far")
    desk.xdo("type", "2")
    typed = desk.wait("cut lines follow the second digit", lambda r: r["allowance"] == "12.000")
    assert_that(typed["width_box_text"] == "12" and typed["width_box_focus"] == "1", "still typing")
    assert_that(typed["panel_cut_line"] == "12.0 mm from the seam", "the panel shows the width typed")
    for key in EDGE_KEYS:
        assert_that(typed[key] == matched[key], f"{key} unchanged by the allowance ({typed[key]} vs {matched[key]})")
    check_cut_lines_drawn(desk, typed, 12.0, "typed 12", lying_together=True)
    # With the notches matched the two cut lines run down the same side of the seam.
    mids = [cut_points(typed, piece)[1] for piece in (0, 1)]
    assert_that(span(*mids) <= 3 * float(typed["scale"]), f"the cut lines pass the matched notch together ({mids})")

    # Enter gives the keyboard back to the desk and tidies the box.
    desk.key("Return")
    done = desk.wait("Enter leaves the width box", lambda r: r["width_box_focus"] == "0")
    assert_that(done["width_box_text"] == "12.0" and done["allowance"] == "12.000", "the box shows 12.0")
    assert_that(done["undo"] == str(int(matched["undo"]) + 1), "typing a width is one undo step")

    # A width too wide for the view refits it to keep the cut lines on show;
    # coming back to an ordinary width puts the view back exactly as it was.
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard", lambda r: r["width_box_focus"] == "1")
    desk.key("ctrl+a")
    desk.xdo("type", "40")
    wide = desk.wait("40 mm allowance", lambda r: r["allowance"] == "40.000")
    assert_that(wide["scale"] != matched["scale"], "the view is refitted for a wide allowance")
    left, top, width, height = map(int, wide["canvas"].split(","))
    for piece in (0, 1):
        for x, y in cut_points(wide, piece):
            assert_that(left + 38 <= x <= left + width and top + 22 <= y <= top + height,
                        f"edge {piece}'s wide cut line is on show at {x},{y}")
    assert_that(wide["piece0.offset"] == matched["piece0.offset"] and wide["matched"] == "1",
                "the edges have not moved on the desk")
    desk.key("ctrl+a")
    desk.xdo("type", "12")
    narrow = desk.wait("back to 12 mm", lambda r: r["allowance"] == "12.000")
    for key in EDGE_KEYS:
        assert_that(narrow[key] == matched[key], f"{key} is back as it was ({narrow[key]} vs {matched[key]})")
    desk.key("Return")
    done = desk.wait("Enter leaves the width box again",
                     lambda r: r["width_box_focus"] == "0" and r["undo"] == done["undo"])

    # Undo takes the typed allowance away again, cut lines and all; redo brings it back.
    desk.key("ctrl+z")
    undone = desk.wait("undo removes the allowance", lambda r: r["allowance"] == "0.000" and r["width_box_text"] == "0.0")
    assert_that(undone["piece0.cut_runs"] == "0" and undone["matched"] == "1", "only the allowance is undone")
    desk.key("ctrl+shift+z")
    desk.wait("redo restores the allowance", lambda r: r["allowance"] == "12.000" and r["width_box_text"] == "12.0")

    # Something that is not a width changes nothing and is put right on leaving.
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard again", lambda r: r["width_box_focus"] == "1")
    desk.key("ctrl+a", "BackSpace")
    desk.xdo("type", "wide")
    time.sleep(0.3)
    odd = read_report(desk.report_path)
    assert_that(odd["allowance"] == "12.000" and odd["width_box_text"] == "wide", "words are not a width")
    desk.key("Escape")
    back = desk.wait("Esc leaves the width box", lambda r: r["width_box_focus"] == "0")
    assert_that(back["width_box_text"] == "12.0" and back["allowance"] == "12.000", "the box shows 12.0 again")
    assert_that(back["undo"] == done["undo"], "nothing to undo from that")

    # Nudging: ] and [ from the desk, 1 mm or 0.1 mm with Shift; the panel's
    # buttons; Up and Down in the box. The cut lines follow every step.
    desk.key("bracketright")
    r = desk.wait("] widens by 1 mm", lambda r: r["allowance"] == "13.000")
    assert_that(r["panel_cut_line"] == "13.0 mm from the seam" and r["width_box_text"] == "13.0",
                "the panel follows the nudge")
    check_cut_lines_drawn(desk, r, 13.0, "nudged to 13", lying_together=True)
    desk.key("braceleft")
    desk.wait("Shift+[ narrows by 0.1 mm", lambda r: r["allowance"] == "12.900" and r["width_box_text"] == "12.9")
    desk.click(desk.control("width_plus"))
    r = desk.wait("+ widens by 1 mm", lambda r: r["allowance"] == "13.900")
    assert_that(r["width_box_focus"] == "0", "the + button leaves the arrow keys with the desk")
    desk.click(desk.control("width_minus"))
    desk.click(desk.control("width_minus"))
    desk.wait("\u2212 narrows by 1 mm a click", lambda r: r["allowance"] == "11.900")
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard", lambda r: r["width_box_focus"] == "1")
    desk.key("Up", "shift+Up")
    r = desk.wait("Up in the box nudges too", lambda r: r["allowance"] == "13.000" and r["width_box_text"] == "13.0")
    for key in EDGE_KEYS:
        assert_that(r[key] == matched[key], f"{key} unchanged by nudging the allowance")
    desk.key("Return")
    nudged = desk.wait("back to the desk", lambda r: r["width_box_focus"] == "0")

    # The cut line belongs to its edge: dragging the edge takes it along.
    before = cut_points(nudged, 1)
    grab = edge_points(nudged, 1)[2]
    desk.drag(grab, (grab[0] + 120, grab[1] - 40))
    moved = desk.wait("bag dragged away", lambda r: r["matched"] == "0" and r["dragging"] == "0")
    shift = (desk.notch(1)[0] - facing[0], desk.notch(1)[1] - facing[1])
    after = cut_points(moved, 1)
    for was, now in zip(before, after):
        assert_that(abs(now[0] - was[0] - shift[0]) <= 1 and abs(now[1] - was[1] - shift[1]) <= 1,
                    "the bag's cut line moves with the bag")
    assert_that(cut_points(moved, 0) == cut_points(nudged, 0), "the facing's cut line stays with the facing")
    for was, now in zip(cut_notch(nudged, 1), cut_notch(moved, 1)):
        assert_that(abs(now[0] - was[0] - shift[0]) <= 1 and abs(now[1] - was[1] - shift[1]) <= 1,
                    "the bag's notch tick moves with the bag")
    assert_that(cut_notch(moved, 0) == cut_notch(nudged, 0), "the facing's notch tick stays with the facing")
    assert_that(moved["allowance"] == "13.000", "dragging does not change the allowance")
    check_cut_lines_drawn(desk, moved, 13.0, "edges apart")

    # Swap side puts both cut lines on the other side of their edges.
    desk.click(desk.control("swap_side"))
    swapped = desk.wait("cut lines swap sides", lambda r: r["allowance_swapped"] == "1")
    for piece in (0, 1):
        notch = desk.notch(piece)
        was, now = cut_points(moved, piece)[1], cut_points(swapped, piece)[1]
        across = (was[0] - notch[0]) * (now[0] - notch[0]) + (was[1] - notch[1]) * (now[1] - notch[1])
        assert_that(across < 0, f"edge {piece}'s cut line is now on the other side of its notch")
    for key in EDGE_KEYS:
        if key != "scale":
            assert_that(swapped[key] == moved[key], f"{key} unchanged by swapping sides")
    desk.key("ctrl+z")
    desk.wait("undo swaps back", lambda r: r["allowance_swapped"] == "0" and r["allowance"] == "13.000")
    desk.key("ctrl+z")
    desk.wait("undo puts the bag back, allowance kept",
              lambda r: r["matched"] == "1" and r["allowance"] == "13.000")
    desk.key("ctrl+z")
    desk.wait("undo takes back one nudge", lambda r: r["allowance"] == "12.900")
    desk.key("ctrl+shift+z", "ctrl+shift+z", "ctrl+shift+z")
    left = desk.wait("redo brings it all back",
                     lambda r: r["allowance_swapped"] == "1" and r["matched"] == "0" and r["redo"] == "0")

    # Reset layout lays the edges out again but keeps the allowance.
    desk.key("r")
    reset = desk.wait("reset layout", lambda r: r["piece1.offset"] == start["piece1.offset"])
    assert_that(reset["allowance"] == "13.000" and reset["allowance_swapped"] == "1", "reset keeps the allowance")
    desk.key("ctrl+z")
    desk.wait("undo the reset", lambda r: r["piece1.offset"] == left["piece1.offset"])
    close(app, desk, "keyboard")

    # The allowance and its side are remembered with the layout.
    app, desk = launch(FIXTURE)
    back = wait_shown(desk)
    for key in ("allowance", "allowance_swapped", "piece0.offset", "piece1.offset", "panel_cut_line"):
        assert_that(back[key] == left[key], f"{key} is the same after reopening ({back[key]} vs {left[key]})")
    assert_that(back["width_box_text"] == "13.0", "the width box shows the remembered width")
    check_cut_lines_drawn(desk, back, 13.0, "reopened")

    # Width 0 takes the cut lines away again.
    was_drawn = screen_path(back["piece0.cut_path"])
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard", lambda r: r["width_box_focus"] == "1")
    desk.key("ctrl+a")
    desk.xdo("type", "0")
    gone = desk.wait("no allowance", lambda r: r["allowance"] == "0.000")
    assert_that(gone["piece0.cut_runs"] == "0" and gone["piece1.cut_runs"] == "0" and gone["panel_cut_line"] == "none",
                "no cut lines at width 0")
    assert_that("piece0.cut_notch" not in gone and "piece1.cut_notch" not in gone, "and no notch ticks for them")
    desk.key("Return")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    assert_that(not any(desk.drawn_along(was_drawn, EDGE_COLOURS[0])), "the cut line is no longer drawn")
    close(app, desk, "keyboard")

    # A bag drawn the other way round: once turned over along the facing, its
    # cut line lies along the facing's, on the same side of the seam.
    app, desk = launch(MIRRORED)
    wait_shown(desk)
    desk.key("r")  # an earlier check left this pattern matched and turned over
    desk.wait("mirrored pocket laid out afresh", lambda r: r["matched"] == "0" and r["piece1.flipped"] == "0")
    time.sleep(0.3)
    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] - 5, facing[1] + 6))
    desk.wait("mirrored bag matched", lambda r: r["matched"] == "1" and r["dragging"] == "0")
    desk.key(*["bracketright"] * 10)
    desk.wait("10 mm allowance", lambda r: r["allowance"] == "10.000")
    desk.key("h")
    turned = desk.wait("bag turned over", lambda r: r["piece1.flipped"] == "1" and r["matched"] == "1")
    check_cut_lines_drawn(desk, turned, 10.0, "mirrored bag turned over", lying_together=True)
    for which, name in ((0, "start"), (1, "notch"), (2, "end")):
        gap = span(cut_points(turned, 0)[which], cut_points(turned, 1)[which])
        assert_that(gap <= 4 * float(turned["scale"]),
                    f"the two cut lines lie together at the {name} ({gap:.1f} px apart)")
    close(app, desk, "keyboard")


def screen_path(text):
    return [tuple(map(int, point.split(","))) for point in text.split(";")]


def along_path(path, distance):
    """The point `distance` px along a line through the points of path."""
    for a, b in zip(path, path[1:]):
        length = span(a, b)
        if distance <= length or b is path[-1]:
            t = min(distance / length, 1.0) if length else 0.0
            return (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]))
        distance -= length


def rest_of(path, start, skip):
    """What is left of a line through the points of path beyond `start`, a point on it, less `skip` px."""
    for i, (a, b) in enumerate(zip(path, path[1:])):
        if abs(span(a, start) + span(start, b) - span(a, b)) < 0.5:
            walked = sum(span(p, q) for p, q in zip(path[:i + 1], path[1:i + 1])) + span(a, start) + skip
            total = sum(span(p, q) for p, q in zip(path, path[1:]))
            if walked >= total:
                return []
            first = along_path(path, walked)
            return [(round(first[0]), round(first[1]))] + [p for p in path[i + 1:]]
    raise Failure(f"{start} is not on the edge {path}")


def set_width(desk, text):
    """Types a seam allowance into the panel and returns the report once it has taken."""
    desk.click(desk.control("width_box"))
    desk.wait("width box takes the keyboard", lambda r: r["width_box_focus"] == "1")
    desk.key("ctrl+a")
    desk.xdo("type", text)
    desk.key("Return")
    report = desk.wait(f"{text} mm allowance",
                       lambda r: float(r["allowance"]) == float(text) and r["width_box_focus"] == "0")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    return read_report(desk.report_path)


def check_gap_marks(desk, report, piece, what):
    """A piece's gap is marked on its edge from the edge's first point to exactly
    where the report says it ends, and nowhere else. Returns where it ends, in mm."""
    name = ("Pocket facing", "Pocket bag")[piece]
    gaps = report[f"piece{piece}.gaps"].split(";")
    assert_that(len(gaps) == 1 and gaps[0].startswith("0.000-"), f"{what}: {name} has one gap, from its first point")
    end_mm = float(gaps[0].split("-")[1])
    edge = screen_path(report[f"piece{piece}.path"])
    marked = screen_path(report[f"piece{piece}.gaps_screen"])
    assert_that(marked[0] == edge[0], f"{what}: {name}'s mark starts at its first point")
    want = along_path(edge, end_mm * float(report["scale"]))
    assert_that(span(marked[-1], want) <= 1.5,
                f"{what}: {name}'s mark stops {end_mm} mm along its edge ({marked[-1]} vs {want})")
    assert_that(marked[1:-1] == edge[1:len(marked) - 1], f"{what}: {name}'s mark follows its edge")
    assert_that(report[f"piece{piece}.cut_whole"] == "0", f"{what}: {name}'s cut line is not whole")
    assert_that(f"{name}: the first {end_mm:.1f} mm" in report["panel_cut_note"],
                f"{what}: the panel says which stretch of {name} ({report['panel_cut_note']})")
    counts = desk.marked_along(marked, clear_of=desk.notch(piece))
    assert_that(min(counts) >= 12, f"{what}: {name}'s gap is marked all along (fewest marked pixels: {min(counts)})")
    beyond = rest_of(edge, marked[-1], 12)
    if beyond and len(beyond) > 1:
        counts = desk.marked_along(beyond)
        assert_that(max(counts) == 0, f"{what}: the rest of {name} is not marked ({max(counts)} px)")
    return end_mm


def check_seam_line(launch, close, pattern):
    """With the notches matched the two cut lines are drawn as one for the seam;
    it splits back into two as soon as the edges part."""
    app, desk = launch(pattern)
    start = wait_shown(desk)
    assert_that(start["allowance"] == "0.000" and start["matched"] == "0", "this pattern starts apart with no allowance")
    assert_that(start["seam_cut"] == "0", "and no cut line of any kind")
    apart = set_width(desk, "12")
    check_cut_lines_drawn(desk, apart, 12.0, "laid out apart")

    # Drag the bag onto the facing: the two cut lines become one the moment the
    # notches snap together, while the button is still down...
    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 6, facing[1] - 5), release=False)
    held = desk.wait("one cut line as the notches snap", lambda r: r["matched"] == "1" and r["dragging"] == "1")
    assert_that(held["seam_cut"] == "1", "the cut lines are one while the snapped edge is still held")
    # ...split again as it is pulled on past, and join once more when it comes back.
    desk.xdo("mousemove", facing[0] + 60, facing[1] - 20)
    pulled = desk.wait("two cut lines as the edge is pulled away", lambda r: r["matched"] == "0" and r["dragging"] == "1")
    assert_that(pulled["seam_cut"] == "0", "the cut lines split while the edge is still held")
    desk.xdo("mousemove", facing[0] - 4, facing[1] + 6)
    desk.wait("one cut line again", lambda r: r["matched"] == "1" and r["seam_cut"] == "1")
    desk.xdo("mouseup", 1)
    joined = desk.wait("dropped with the notches matched", lambda r: r["matched"] == "1" and r["dragging"] == "0")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    joined = read_report(desk.report_path)
    check_cut_lines_drawn(desk, joined, 12.0, "notches matched", lying_together=True)
    for key in ("piece0.cut_screen", "piece0.offset", "piece0.ends_screen", "allowance", "panel_cut_line"):
        assert_that(joined[key] == apart[key], f"{key} is unchanged by the cut lines becoming one")
    # It is about as long as the edges' own cut lines.
    lengths = sorted(float(joined[f"piece{piece}.cut_length"]) for piece in (0, 1))
    assert_that(lengths[0] - 0.5 <= float(joined["seam_cut_length"]) <= lengths[1] + 0.5,
                f"the seam's cut line is as long as the edges' own ({joined['seam_cut_length']} vs {lengths})")

    # A nudge of a millimetre parts the notches: two cut lines. M brings them back to one.
    desk.key("Right")
    nudged = desk.wait("nudged apart", lambda r: r["matched"] == "0")
    assert_that(nudged["seam_cut"] == "0", "two cut lines when the notches are a millimetre apart")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    for piece in (0, 1):
        dashed_along(desk, screen_path(nudged[f"piece{piece}.cut_path"]), EDGE_COLOURS[piece],
                     f"nudged apart: edge {piece}'s own cut line")
    desk.key("m")
    desk.wait("matched again, one cut line", lambda r: r["matched"] == "1" and r["seam_cut"] == "1")

    # The width still follows: the one cut line moves out as it is nudged wider.
    desk.key("bracketright", "bracketright", "bracketright")
    wider = desk.wait("15 mm", lambda r: r["allowance"] == "15.000")
    check_cut_lines_drawn(desk, wider, 15.0, "widened to 15", lying_together=True)

    # An edge turned over crosses the other at the notch: matched, but not one
    # seam, so each edge keeps its own cut line until it is turned back.
    desk.key("h")
    crossed = desk.wait("bag turned over", lambda r: r["piece1.flipped"] == "1" and r["matched"] == "1")
    assert_that(crossed["seam_cut"] == "0", "edges that cross keep a cut line each")
    desk.key("h")
    desk.wait("bag turned back", lambda r: r["piece1.flipped"] == "0" and r["seam_cut"] == "1")

    # On the other side of the seam it is one cut line too.
    desk.click(desk.control("swap_side"))
    swapped = desk.wait("cut line on the other side", lambda r: r["allowance_swapped"] == "1")
    assert_that(swapped["seam_cut"] == "1" and swapped["seam_cut_runs"] == "1", "one cut line on the other side")
    notch = desk.notch(0)
    was, now = screen_path(wider["seam_cut_path"]), screen_path(swapped["seam_cut_path"])
    middle = lambda path: path[len(path) // 2]
    across = ((middle(was)[0] - notch[0]) * (middle(now)[0] - notch[0])
              + (middle(was)[1] - notch[1]) * (middle(now)[1] - notch[1]))
    assert_that(across < 0, "it is on the other side of the seam")
    desk.click(desk.control("swap_side"))
    desk.wait("cut line back on the first side", lambda r: r["allowance_swapped"] == "0" and r["seam_cut"] == "1")
    close(app, desk, "keyboard")

    # One cut line again when the matched pattern is opened again.
    app, desk = launch(pattern)
    back = wait_shown(desk)
    assert_that(back["seam_cut"] == "1" and back["seam_cut_length"] == wider["seam_cut_length"],
                "the seam's one cut line is back after reopening")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    dashed_along(desk, screen_path(back["seam_cut_path"]), SEAM_COLOUR, "reopened matched: the seam's cut line")
    close(app, desk, "keyboard")


MATCH_COLOUR = (26, 127, 69)  # the matched ring and badge (MATCH_RGB in src/main.c)


def check_badge_clear(desk, report, what):
    """The "Notches matched" badge is drawn where the report says, wholly on
    the desk, and covers no cut line, notch mark on one, or edge."""
    assert_that(report["matched"] == "1" and "badge" in report, f"{what}: there is a matched badge")
    left, top, width, height = map(int, report["badge"].split(","))
    desk_left, desk_top, desk_width, desk_height = map(int, report["canvas"].split(","))
    assert_that(desk_left < left and left + width < desk_left + desk_width
                and desk_top < top and top + height < desk_top + desk_height,
                f"{what}: the whole badge is on the desk ({report['badge']} in {report['canvas']})")

    def clear_of(path, room, name):
        for a, b in zip(path, path[1:]):
            steps = max(1, int(span(a, b)))
            for i in range(steps + 1):
                x, y = a[0] + (b[0] - a[0]) * i / steps, a[1] + (b[1] - a[1]) * i / steps
                assert_that(not (left - room < x < left + width + room and top - room < y < top + height + room),
                            f"{what}: the badge at {report['badge']} keeps off {name} at {x:.0f},{y:.0f}")

    cut_lines = []
    if report["seam_cut"] == "1":
        cut_lines.append((screen_path(report["seam_cut_path"]), "the seam's cut line"))
    for piece in (0, 1):
        if report["seam_cut"] == "0" and f"piece{piece}.cut_path" in report:
            cut_lines.append((screen_path(report[f"piece{piece}.cut_path"]), f"edge {piece}'s cut line"))
    for path, name in cut_lines:
        clear_of(path, 3, name)
    for piece in (0, 1):
        if f"piece{piece}.cut_notch" in report:
            clear_of(list(cut_notch(report, piece)), 2, f"edge {piece}'s notch mark on the cut line")
        clear_of(screen_path(report[f"piece{piece}.path"]), 3, f"edge {piece}")
    notch = desk.notch(0)
    near = (min(max(notch[0], left), left + width), min(max(notch[1], top), top + height))
    assert_that(span(notch, near) >= 13 + 3, f"{what}: the badge keeps off the ring round the notches")
    assert_that(span(notch, near) <= 200, f"{what}: the badge stays by the notches ({span(notch, near):.0f} px away)")

    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    pixels = desk.grab(left, top, width, height)
    green = sum(all(abs(a - b) <= 30 for a, b in zip(pixels[at:at + 3], MATCH_COLOUR))
                for at in range(0, len(pixels), 3))
    assert_that(green >= 0.5 * width * height,
                f"{what}: the badge is drawn at {report['badge']} ({green} of {width * height} px green)")
    # Nothing in the badge's green lies on a cut line anywhere along it.
    for path, name in cut_lines:
        covered = sum(desk.drawn_along(path, MATCH_COLOUR, tolerance=30))
        assert_that(covered == 0, f"{what}: no part of {name} is under the badge ({covered} steps of it are)")


def check_badge(launch, close, pattern, turn_over):
    """The "Notches matched" badge never lies on a cut line, whichever side of
    the seam the allowance is on, and is not cut off by the side of the desk."""
    app, desk = launch(pattern)
    start = wait_shown(desk)
    assert_that(start["matched"] == "0" and "badge" not in start, "no badge while the notches are apart")
    facing, bag = desk.notch(0), desk.notch(1)
    desk.drag(bag, (facing[0] + 6, facing[1] - 5))
    matched = desk.wait("bag matched onto the facing", lambda r: r["matched"] == "1" and r["dragging"] == "0")
    check_badge_clear(desk, matched, "matched, no allowance")
    if turn_over:
        # Matched but crossing at the notch: a cut line for each edge, both kept clear.
        crossed = set_width(desk, "15")
        assert_that(crossed["seam_cut"] == "0", "edges that cross keep a cut line each")
        check_badge_clear(desk, crossed, "crossing edges, 15 mm")
        desk.key("h")
        desk.wait("bag turned over", lambda r: r["piece1.flipped"] == "1" and r["matched"] == "1")

    for width in ("4", "15", "30"):
        for swapped in ("0", "1"):
            report = set_width(desk, width)
            assert_that(report["allowance_swapped"] == swapped and report["seam_cut"] == "1",
                        f"{width} mm: one cut line for the seam")
            what = f"{width} mm, {'second' if swapped == '1' else 'first'} side"
            check_badge_clear(desk, report, what)
            # The badge is on the side of the seam the cut line is not on.
            notch = desk.notch(0)
            left, top, wide, high = map(int, report["badge"].split(","))
            cut = cut_notch(report, 0)[0]
            towards = ((left + wide / 2 - notch[0]) * (cut[0] - notch[0])
                       + (top + high / 2 - notch[1]) * (cut[1] - notch[1]))
            assert_that(towards < 0, f"{what}: the badge is across the seam from the cut line")
            desk.click(desk.control("swap_side"))
            desk.wait("cut line on the other side", lambda r: r["allowance_swapped"] != swapped)

    # Matched at the side of the desk, where there is no room beyond the notch:
    # the badge moves round rather than run off the desk.
    desk.key("r")
    desk.wait("laid out afresh", lambda r: r["matched"] == "0" and "badge" not in r)
    desk.key("1")
    desk.wait("facing selected", lambda r: r["selected"] == "0")
    desk.key("m")
    desk.wait("facing brought to the bag", lambda r: r["matched"] == "1")
    check_badge_clear(desk, read_report(desk.report_path), "matched at the side of the desk")
    close(app, desk, "keyboard")


def check_gaps(launch, close, pattern):
    """Seam the cut line cannot run beside is marked on the desk and listed in the panel."""
    app, desk = launch(pattern)
    start = wait_shown(desk)
    assert_that(start["allowance"] == "0.000" and start["allowance_swapped"] == "0" and start["matched"] == "0",
                "this pattern starts apart with no allowance")

    # An allowance the inside of the pocket curve has room for: nothing marked.
    fits = set_width(desk, "40")
    for piece in (0, 1):
        assert_that(f"piece{piece}.gaps" not in fits and fits[f"piece{piece}.cut_whole"] == "1",
                    "40 mm leaves no gap")
        assert_that(max(desk.marked_along(screen_path(fits[f"piece{piece}.path"]))) == 0,
                    "nothing is marked at 40 mm")
    assert_that(fits["panel_cut_note"] == "", "and the panel has nothing to add")

    # 70 mm is too wide for the facing but not for the bag: only the facing is marked.
    tight = set_width(desk, "70")
    end = check_gap_marks(desk, tight, 0, "70 mm")
    assert_that(60 < end < 80, "most of the facing's seam has no cut line at 70 mm")
    assert_that("piece1.gaps" not in tight and tight["piece1.cut_whole"] == "1", "the bag still has its whole cut line")
    assert_that("Pocket bag" not in tight["panel_cut_note"], "the panel does not list the bag")
    assert_that(max(desk.marked_along(screen_path(tight["piece1.path"]))) == 0, "the bag is not marked")
    for key in ("piece0.offset", "piece1.offset", "matched"):
        assert_that(tight[key] == start[key], f"{key} unchanged")

    # 80 mm is too wide for both, each over its own stretch.
    wide = set_width(desk, "80")
    ends = [check_gap_marks(desk, wide, piece, "80 mm") for piece in (0, 1)]
    assert_that(ends[0] > end and abs(ends[0] - ends[1]) > 1, "each edge has its own stretch to trim")
    # What is left of each cut line lies beside the rest of its edge.
    for piece in (0, 1):
        total = sum(span(a, b) for a, b in zip(screen_path(wide[f"piece{piece}.path"]),
                                               screen_path(wide[f"piece{piece}.path"])[1:]))
        left = total / float(wide["scale"]) - ends[piece]
        assert_that(abs(float(wide[f"piece{piece}.cut_length"]) - left) < 0.5,
                    f"edge {piece}'s cut line is as long as the seam left unmarked ({left:.1f} mm)")

    # The mark belongs to its edge: it goes along when the edge is matched onto the other.
    desk.key("2")
    desk.key("m")
    matched = desk.wait("bag matched onto the facing", lambda r: r["matched"] == "1" and r["selected"] == "1")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    matched = read_report(desk.report_path)
    assert_that(matched["piece0.gaps"] == wide["piece0.gaps"] and matched["piece1.gaps"] == wide["piece1.gaps"],
                "moving an edge does not change what has to be trimmed")
    assert_that(screen_path(matched["piece1.gaps_screen"])[0] == screen_path(matched["piece1.path"])[0],
                "the bag's mark moved with the bag")
    for piece in (0, 1):
        counts = desk.marked_along(screen_path(matched[f"piece{piece}.gaps_screen"]), clear_of=desk.notch(piece))
        assert_that(min(counts) >= 12, f"edge {piece}'s gap is still marked with the notches matched")

    # On the outside of the curve nothing is in the way: no gaps, nothing marked.
    desk.click(desk.control("swap_side"))
    desk.wait("cut lines swap sides", lambda r: r["allowance_swapped"] == "1")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    outside = read_report(desk.report_path)
    for piece in (0, 1):
        assert_that(f"piece{piece}.gaps" not in outside and outside[f"piece{piece}.cut_whole"] == "1",
                    "no gap on the outside of the curve")
        assert_that(max(desk.marked_along(screen_path(outside[f"piece{piece}.path"]))) == 0,
                    "nothing is marked on the outside of the curve")
    assert_that(outside["panel_cut_note"] == "", "the panel note is gone")
    desk.key("ctrl+z")
    desk.wait("undo brings the gaps back", lambda r: r["allowance_swapped"] == "0" and "piece0.gaps" in r)
    close(app, desk, "keyboard")

    # Still marked when the pattern is opened again.
    app, desk = launch(pattern)
    back = wait_shown(desk)
    assert_that(back["piece0.gaps"] == wide["piece0.gaps"] and back["piece1.gaps"] == wide["piece1.gaps"],
                "the gaps are the same after reopening")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    for piece in (0, 1):
        counts = desk.marked_along(screen_path(back[f"piece{piece}.gaps_screen"]), clear_of=desk.notch(piece))
        assert_that(min(counts) >= 12, f"edge {piece}'s gap is marked after reopening")
    close(app, desk, "keyboard")


def walk_pair(report, k, key):
    """A notch pair's two screen positions from the report: its notches or its marks."""
    x0, y0, x1, y1 = map(int, report[f"pair{k}.{key}_screen"].split(","))
    return (x0, y0), (x1, y1)


def lit_near(desk, centre, radius):
    """Counts the screen pixels within radius of centre that the walk has lit: its
    yellow (WALK_RGB in src/main.c), full or thinned over the paper, which
    nothing else on the desk comes near."""
    size = 2 * radius + 1
    pixels = desk.grab(centre[0] - radius, centre[1] - radius, size, size)
    count = 0
    for row in range(size):
        for col in range(size):
            if (row - radius) ** 2 + (col - radius) ** 2 <= radius ** 2:
                red, green, blue = pixels[(row * size + col) * 3:(row * size + col) * 3 + 3]
                count += red > 235 and green > 190 and blue < 175
    return count


def tick_lit(desk, report, k):
    """Counts the pixels round pair k's tick on the seam strip that are lit: the
    strip's own colour with the walk's light over it."""
    x, y = map(int, report[f"pair{k}.tick"].split(","))
    pixels = desk.grab(x - 7, y - 10, 15, 21)
    return sum(pixels[i] > 225 and 180 < pixels[i + 1] < 215 and pixels[i + 2] < 150
               for i in range(0, len(pixels), 3))


APART_COLOUR = (199, 41, 26)  # a pair that does not meet (APART_RGB in src/main.c)


def check_open(desk, report, count, text, what):
    """The count beside the seam strip says how many notch pairs are still open,
    written in the colour of an open pair, or of a matched one when none is."""
    assert_that(report["open"] == str(count) and report["open_text"] == text,
                f"{what}: {text} beside the strip ({report['open']}, {report['open_text']})")
    x, y = pair(report["open_count"])
    pixels = desk.grab(int(x) - 60, int(y) - 10, 120, 21)
    colour = APART_COLOUR if count else MATCH_COLOUR
    written = sum(all(abs(pixels[i + c] - colour[c]) <= 40 for c in range(3)) for i in range(0, len(pixels), 3))
    assert_that(written >= 40, f"{what}: the count is written in its colour ({written} pixels)")


def coloured_near(desk, centre, radius, colours, tolerance):
    """Counts the screen pixels within radius of centre that are in one of the colours."""
    centre = (round(centre[0]), round(centre[1]))
    size = 2 * radius + 1
    pixels = desk.grab(centre[0] - radius, centre[1] - radius, size, size)
    count = 0
    for row in range(size):
        for col in range(size):
            if (row - radius) ** 2 + (col - radius) ** 2 <= radius ** 2:
                at = (row * size + col) * 3
                count += any(all(abs(a - b) <= tolerance for a, b in zip(pixels[at:at + 3], colour)) for colour in colours)
    return count


def red_near(desk, centre, radius):
    """Counts the screen pixels within radius of centre that are the red of an
    open pair's stretch, plain or under the glow of the selected edge: a red
    with next to no green or blue in it, which the orange edge is not."""
    centre = (round(centre[0]), round(centre[1]))
    size = 2 * radius + 1
    pixels = desk.grab(centre[0] - radius, centre[1] - radius, size, size)
    count = 0
    for row in range(size):
        for col in range(size):
            if (row - radius) ** 2 + (col - radius) ** 2 <= radius ** 2:
                red, green, blue = pixels[(row * size + col) * 3:(row * size + col) * 3 + 3]
                count += red > 150 and red - green > 80 and abs(green - blue) < 30
    return count


def line_over_stretch(desk, path, colour, ends):
    """Follows a line drawn through the points of path where it runs along the
    middle of a stretch (within 1 px of it, and 3 px in from its ends) and
    tells, for each 1 px step, whether the line is there in its own colour:
    it is not where the stretch's red lies over it."""
    length = span(*ends)
    inner = [(end[0] + (other[0] - end[0]) * 3 / length, end[1] + (other[1] - end[1]) * 3 / length)
             for end, other in (ends, ends[::-1])]
    left, top = round(min(x for x, _ in ends)) - 4, round(min(y for _, y in ends)) - 4
    width, height = round(max(x for x, _ in ends)) + 5 - left, round(max(y for _, y in ends)) + 5 - top
    pixels = desk.grab(left, top, width, height)
    hits = []
    for (x0, y0), (x1, y1) in zip(path, path[1:]):
        steps = max(1, int(span((x0, y0), (x1, y1))))
        for i in range(steps):
            at = (x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps)
            if off_path(at, inner) > 1.0:
                continue
            x, y = round(at[0]), round(at[1])
            hits.append(any(all(abs(a - b) <= 60 for a, b in zip(
                pixels[((row - top) * width + col - left) * 3:((row - top) * width + col - left) * 3 + 3], colour))
                for row in range(y - 1, y + 2) for col in range(x - 1, x + 2)))
    return hits


def check_stretches(desk, report, what):
    """Every notch pair that does not meet has a red stretch on the desk from
    one of its marks to the other, running a little way on past both, with the
    cut line, the edges and the marks drawn over it; a pair that meets has no
    red about it at all."""
    for k in range(int(report["pairs"])):
        state, stretch = report[f"pair{k}.state"], report.get(f"pair{k}.stretch")
        assert_that((stretch is not None) == (state == "apart"),
                    f"{what}: pair {k + 1} ({state}) {'has' if state == 'apart' else 'has no'} stretch")
        if state == "unmarked":
            continue
        marks = walk_pair(report, k, "mark")
        if stretch is None:
            for i, at in enumerate(marks + walk_pair(report, k, "notch")):
                red = coloured_near(desk, at, 12, (APART_COLOUR,), 25)
                assert_that(red == 0, f"{what}: pair {k + 1} meets and is left bare ({red} red pixels by mark {i})")
            continue
        x0, y0, x1, y1 = map(int, stretch.split(","))
        ends = ((x0, y0), (x1, y1))
        length = span(*ends)
        assert_that(all(off_path(mark, list(ends)) <= 1.5 for mark in marks)
                    and span(ends[0], marks[0]) < span(ends[0], marks[1]) and length >= span(*marks) + 8,
                    f"{what}: pair {k + 1}'s stretch runs from one mark to the other and on past both "
                    f"({stretch} past {marks})")
        for i, (end, other) in enumerate((ends, ends[::-1])):
            inside = (end[0] + (other[0] - end[0]) * 3 / length, end[1] + (other[1] - end[1]) * 3 / length)
            red = red_near(desk, inside, 4)
            assert_that(red >= 6, f"{what}: pair {k + 1}'s stretch is red at its end by mark {i} ({red} red pixels)")
        if length > 150:
            quarter = ((3 * x0 + x1) / 4, (3 * y0 + y1) / 4)
            red = red_near(desk, quarter, 4)
            assert_that(1 <= red <= 24, f"{what}: pair {k + 1}'s long stretch is a thin line between its ends ({red})")
        over = sum(coloured_near(desk, mark, 5, (*EDGE_COLOURS, SEAM_COLOUR), 3) for mark in marks)
        assert_that(over >= 3, f"{what}: the marks and lines at pair {k + 1} are drawn over its stretch ({over} pixels)")
        if report[f"pair{k}.on_cut"] == "1" and "seam_cut_path" in report:
            # The seam's cut line runs through the stretch with its dashes as
            # they are everywhere else: the red lies under them.
            hits = line_over_stretch(desk, screen_path(report["seam_cut_path"]), SEAM_COLOUR, ends)
            assert_that(len(hits) >= 6 and sum(hits) >= 0.3 * len(hits),
                        f"{what}: the cut line is drawn over pair {k + 1}'s stretch, dashes and all "
                        f"({sum(hits)} of {len(hits)} steps along it inked)")


def notch_distances(pattern):
    """How far along each edge of a pattern file its notches sit, pair by pair, in mm."""
    with open(pattern) as f:
        pieces = json.load(f)["pieces"]
    along = []
    for piece in pieces:
        run, walked = [0.0], 0.0
        for (x0, y0), (x1, y1) in zip(piece["edge"], piece["edge"][1:]):
            walked += ((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5
            run.append(walked)
        along.append([run[i] for i in sorted(piece.get("notches", [piece["notch_vertex"]]))])
    return list(zip(*along))


def check_pair_rows(desk, report, pattern, walk, what):
    """The side panel lists the notch pairs in order along the seam, one row
    each: how far along each edge the pair sits, and whether its marks meet
    as the edges lie at this allowance. Only the row of the pair the walk is
    at is lit."""
    left, top, width, height = map(int, report["pair_list"].split(","))
    cx, cy, cw, ch = map(int, report["canvas"].split(","))
    assert_that(left >= cx + cw and top > cy, f"{what}: the list of notch pairs is in the side panel")
    rows = []
    for k, (facing, bag) in enumerate(notch_distances(pattern)):
        state = report[f"pair{k}.state"]
        sits = {"meets": "\u2713 meets", "unmarked": "no mark"}.get(state) or f"{float(report[f'pair{k}.gap']):.1f} mm apart"
        reads = f"{facing:.1f} \u00b7 {bag:.1f} mm, {sits}"
        assert_that(report[f"pair{k}.row_text"] == reads,
                    f"{what}: pair {k + 1}'s row reads {reads} ({report[f'pair{k}.row_text']})")
        x, y = map(int, report[f"pair{k}.row"].split(","))
        assert_that(left < x < left + width and top < y < top + height, f"{what}: pair {k + 1}'s row is in the list")
        rows.append(y)
        pixels = desk.grab(x - 100, y - 7, 200, 15)
        lit = sum(pixels[i] > 235 and pixels[i + 1] > 190 and pixels[i + 2] < 175 for i in range(0, len(pixels), 3))
        assert_that(lit >= 1500 if k == walk else lit == 0,
                    f"{what}: pair {k + 1}'s row is {'lit' if k == walk else 'not lit'} ({lit} lit pixels)")
    assert_that(len(rows) == int(report["pairs"]) and rows == sorted(rows) and len(set(rows)) == len(rows),
                f"{what}: one row for each pair, in order along the seam")


def desk_pixels(desk, report):
    left, top, width, height = map(int, report["canvas"].split(","))
    return desk.grab(left, top, width, height), (left, top, width, height)


def changed_pixels(before, after, box):
    """Screen positions of the pixels that differ between two grabs of the same rectangle."""
    left, top, width, height = box
    changed = []
    for row in range(height):
        a, b = before[row * width * 3:(row + 1) * width * 3], after[row * width * 3:(row + 1) * width * 3]
        if a != b:
            changed += [(left + col, top + row) for col in range(width) if a[col * 3:col * 3 + 3] != b[col * 3:col * 3 + 3]]
    return changed


def check_walk_adds_only(desk, plain, box, report, k, what):
    """With the walk at pair k, the desk may differ from the same desk not being
    walked only by what the walk puts on it: the light round the pair's notches
    and marks, and its badge with the line out to it. Elsewhere every pixel
    is as it was, the red stretches of the open pairs too, and the edges and
    the cut lines are as they were everywhere, under the walk's light too."""
    walked, _ = desk_pixels(desk, report)
    notches, marks = walk_pair(report, k, "notch"), walk_pair(report, k, "mark")
    left, top, width, height = map(int, report["walk_badge"].split(","))
    middle = ((marks[0][0] + marks[1][0]) / 2, (marks[0][1] + marks[1][1]) / 2)
    nearest = (min(max(middle[0], left), left + width), min(max(middle[1], top), top + height))
    stray = [p for p in changed_pixels(plain, walked, box)
             if not (any(span(p, n) <= 20 for n in notches) or any(span(p, m) <= 12 for m in marks)
                     or (left - 2 <= p[0] <= left + width + 2 and top - 2 <= p[1] <= top + height + 2)
                     or off_path(p, [middle, nearest]) <= 3)]
    assert_that(not stray, f"{what}: the walk changes nothing on the desk but its own marks "
                           f"({len(stray)} other pixels differ, first at {stray[:3]})")

    def redrawn(point):
        """Whether a pixel that an edge or a cut line fills has changed by more
        than the trace its soft rim takes from what lies under it."""
        at = ((point[1] - box[1]) * box[2] + point[0] - box[0]) * 3
        was, now = plain[at:at + 3], walked[at:at + 3]
        return (any(all(abs(a - b) <= 3 for a, b in zip(was, colour)) for colour in (*EDGE_COLOURS, SEAM_COLOUR))
                and any(abs(a - b) > 12 for a, b in zip(was, now)))

    over = [p for p in changed_pixels(plain, walked, box) if redrawn(p)]
    assert_that(not over, f"{what}: no pixel filled by an edge or a cut line is drawn differently "
                          f"({len(over)} are, first at {over[:3]})")


def check_walk(launch, close, single_copy):
    """The seam walk: W, the arrow keys and the ticks of the seam strip step from
    notch pair to notch pair; each stop lights the pair and says how its marks sit."""
    app, desk = launch(NOTCHED)
    start = wait_shown(desk)
    assert_that(start["pairs"] == "3" and start["match_pair"] == "1", "the notched pocket has three notch pairs")
    assert_that(start["walk"] == "-1", "the seam is not being walked to begin with")
    sx, sy, sw, sh = map(int, start["strip"].split(","))
    cx, cy, cw, ch = map(int, start["canvas"].split(","))
    assert_that(sy == cy + ch and sx == cx and sw > cw // 2, "the seam strip runs along the bottom of the desk")
    count_at, next_at = pair(start["open_count"]), pair(start["next_open_button"])
    assert_that(sx + sw < count_at[0] < next_at[0] < cx + cw and all(sy < y < sy + sh for _, y in (count_at, next_at)),
                "the count of open pairs and the way to the next one stand beside the strip, under the desk")
    ticks = [pair(start[f"pair{k}.tick"]) for k in range(3)]
    assert_that(sx < ticks[0][0] < ticks[1][0] < ticks[2][0] < sx + sw and all(sy < y < sy + sh for _, y in ticks),
                "one tick per pair on the strip, in order along the seam")
    assert_that(all(start[f"pair{k}.state"] == "apart" and float(start[f"pair{k}.gap"]) > 50 for k in range(3)),
                "laid out apart, no pair meets")
    time.sleep(0.3)
    check_open(desk, start, 3, "3 of 3 open", "laid out apart")
    check_pair_rows(desk, start, NOTCHED, -1, "laid out apart")
    check_stretches(desk, start, "laid out apart")
    # The strip and what stands beside it are drawn the same to the pixel
    # whatever is redrawn along with them, such as the rows of the list.
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    strip_row = desk.grab(sx, sy, cw, sh)
    desk.key("w")
    desk.wait("a walk started to redraw the strip", lambda r: r["walk"] == "0")
    desk.key("Escape")
    desk.wait("and ended again", lambda r: r["walk"] == "-1")
    time.sleep(0.3)
    assert_that(desk.grab(sx, sy, cw, sh) == strip_row, "the strip, its ticks and the count are drawn exactly as before")
    assert_that(start["next_open_enabled"] == "1", "there is an open pair to go to")

    # Match the edges at the middle pair, then walk: W starts at the first pair.
    desk.key("m")
    desk.wait("notches matched", lambda r: r["matched"] == "1")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.4)
    still = read_report(desk.report_path)
    check_open(desk, still, 2, "2 of 3 open", "matched at the middle pair")
    check_pair_rows(desk, still, NOTCHED, -1, "matched at the middle pair")
    check_stretches(desk, still, "matched at the middle pair")
    assert_that(still["pair0.row_text"].endswith(", 1.4 mm apart") and still["pair1.row_text"].endswith(", \u2713 meets")
                and still["pair2.row_text"].endswith(", 2.0 mm apart"), "the list says which pairs meet")
    assert_that([pair(still[f"pair{k}.tick"]) for k in range(3)] == ticks,
                "the ticks keep their places on the strip as the count changes")
    plain, box = desk_pixels(desk, still)
    kept = ("piece0.offset", "piece1.offset", "piece0.path", "piece1.path", "piece0.flipped", "piece1.flipped",
            "scale", "undo", "redo", "matched", "selected", "allowance", "seam_cut", "canvas")

    def unmoved(report, what, keys=kept, since=still):
        for key in keys:
            assert_that(report.get(key) == since.get(key),
                        f"{what}: {key} is as it was ({report.get(key)} vs {since.get(key)})")

    desk.key("w")
    r = desk.wait("W starts the walk at the first pair", lambda r: r["walk"] == "0")
    unmoved(r, "starting the walk")
    assert_that(r["pair0.state"] == "apart" and abs(float(r["pair0.gap"]) - 2 ** 0.5) < 1e-3,
                "the first pair's notches sit 1.4 mm apart")
    assert_that(r["pair1.state"] == "meets" and float(r["pair1.gap"]) == 0.0, "the matched pair meets")
    assert_that(r["pair2.state"] == "apart" and abs(float(r["pair2.gap"]) - 2.0) < 1e-3,
                "the last pair's notches sit 2.0 mm apart")
    assert_that(r["walk_badge_text"] == "Pair 1 \u00b7 1.4 mm apart", f"the desk says so ({r['walk_badge_text']})")
    assert_that(r["hint"].startswith("Pair 1 of 3: the notches sit 1.4 mm apart"), f"and so does the hint ({r['hint']})")

    # The pair is lit on both edges, and only that pair; its tick is lit on the strip.
    def check_lit(report, k, what):
        time.sleep(0.3)
        for other in range(3):
            for i, notch in enumerate(walk_pair(report, other, "notch")):
                lit = lit_near(desk, notch, 20)
                assert_that(lit >= 150 if other == k else lit == 0,
                            f"{what}: pair {other + 1}'s notch on edge {i} is {'lit' if other == k else 'not lit'} "
                            f"({lit} lit pixels)")
            lit = tick_lit(desk, report, other)
            assert_that(lit >= 60 if other == k else lit == 0,
                        f"{what}: tick {other + 1} on the strip is {'lit' if other == k else 'not lit'} ({lit})")

    check_lit(r, 0, "at the first pair")
    check_walk_adds_only(desk, plain, box, r, 0, "at the first pair")
    check_stretches(desk, r, "walking at the first pair")

    # The arrow keys step, in order, and stop at either end of the seam.
    for keys, lands in (("Right", "1"), ("Right", "2"), ("Right", "2"), ("Left", "1"), ("Down", "2"),
                        ("Up", "1"), ("Home", "0"), ("End", "2"), ("Left", "1")):
        desk.key(keys)
        time.sleep(0.15)
        r = desk.wait(f"{keys} puts the walk at pair {int(lands) + 1}", lambda r: r["walk"] == lands)
        unmoved(r, f"stepping with {keys}")
    assert_that(r["walk_badge_text"] == "Pair 2 \u2713 notches meet", f"the matched pair meets ({r['walk_badge_text']})")
    check_lit(r, 1, "at the matched pair")
    check_walk_adds_only(desk, plain, box, r, 1, "at the matched pair")
    # With Shift they neither step nor nudge.
    desk.key("shift+Right", "shift+Down")
    time.sleep(0.3)
    r = read_report(desk.report_path)
    assert_that(r["walk"] == "1", "Shift with an arrow key does not step")
    unmoved(r, "Shift with an arrow key while walking")

    # N goes straight to the next pair that does not meet, passing over the
    # matched one and on round the end of the seam; Shift+N goes back the same way.
    for keys, lands in (("n", "2"), ("n", "0"), ("n", "2"), ("shift+n", "0"), ("shift+n", "2")):
        desk.key(keys)
        time.sleep(0.15)
        r = desk.wait(f"{keys} puts the walk at open pair {int(lands) + 1}", lambda r: r["walk"] == lands)
        unmoved(r, f"jumping with {keys}")
        assert_that(r["open"] == "2", "jumping leaves the count as it was")
    assert_that(r["walk_badge_text"] == "Pair 3 \u00b7 2.0 mm apart", f"the desk says how it sits ({r['walk_badge_text']})")
    check_lit(r, 2, "at the last open pair")
    # So does the button beside the strip, and the arrow keys carry on from there.
    for lands in ("0", "2"):
        desk.click(desk.control("next_open_button"))
        r = desk.wait(f"Next open puts the walk at pair {int(lands) + 1}", lambda r: r["walk"] == lands)
        unmoved(r, "jumping with Next open")
    desk.key("Left")
    desk.wait("an arrow key after Next open", lambda r: r["walk"] == "1")
    desk.xdo("mousemove", *CLEAR_SPOT)

    # Clicking a tick goes straight to that pair.
    desk.click(ticks[2])
    r = desk.wait("clicking the last tick", lambda r: r["walk"] == "2")
    unmoved(r, "clicking a tick")
    desk.click((ticks[0][0] + 4, ticks[0][1] + 12))
    r = desk.wait("clicking by the first tick", lambda r: r["walk"] == "0")
    desk.click(((ticks[0][0] + ticks[1][0]) // 2, ticks[0][1]))
    time.sleep(0.3)
    assert_that(read_report(desk.report_path)["walk"] == "0", "a click between two ticks goes nowhere")
    # The arrow keys carry on from there, though the click was not on the desk.
    desk.key("Right")
    desk.wait("an arrow key after a click on the strip", lambda r: r["walk"] == "1")

    # Esc ends the walk; the light goes and the arrow keys nudge again.
    desk.xdo("mousemove", *CLEAR_SPOT)
    desk.key("Escape")
    r = desk.wait("Esc ends the walk", lambda r: r["walk"] == "-1")
    unmoved(r, "ending the walk")
    time.sleep(0.3)
    after, _ = desk_pixels(desk, r)
    assert_that(not changed_pixels(plain, after, box), "the desk is drawn exactly as before the walk")
    assert_that(all(tick_lit(desk, r, k) == 0 for k in range(3)), "no tick is lit once the walk is over")
    desk.key("Right")
    r = desk.wait("an arrow key nudges once the walk is over",
                  lambda r: r["matched"] == "0" and r["undo"] == str(int(still["undo"]) + 1))
    assert_that(r["walk"] == "-1", "and does not start the walk")
    desk.key("ctrl+z")
    desk.wait("the nudge undone", lambda r: r["matched"] == "1" and r["undo"] == still["undo"])

    # Not walking, N starts the walk at the first open pair and Shift+N at the
    # last; neither is a step to undo.
    rested = read_report(desk.report_path)
    for keys, lands in (("n", "0"), ("shift+n", "2")):
        desk.key(keys)
        r = desk.wait(f"{keys} starts the walk at open pair {int(lands) + 1}", lambda r: r["walk"] == lands)
        unmoved(r, f"starting the walk with {keys}", since=rested)
        desk.key("Escape")
        desk.wait("that walk ended", lambda r: r["walk"] == "-1")

    # Clicking a pair's row in the side panel starts the walk at that pair and
    # lights its row; the strip's ticks and the count beside it stay as they
    # are, and the arrow keys carry on from there.
    for k in (2, 0):
        desk.click(tuple(map(int, rested[f"pair{k}.row"].split(","))))
        r = desk.wait(f"clicking pair {k + 1}'s row puts the walk there", lambda r: r["walk"] == str(k))
        unmoved(r, f"clicking pair {k + 1}'s row", since=rested)
        desk.xdo("mousemove", *CLEAR_SPOT)
        time.sleep(0.3)
        check_pair_rows(desk, r, NOTCHED, k, f"walking at pair {k + 1}")
        check_lit(r, k, f"after clicking pair {k + 1}'s row")
        check_open(desk, r, 2, "2 of 3 open", f"after clicking pair {k + 1}'s row")
        for key in [f"pair{j}.tick" for j in range(3)] + ["strip", "open_count", "next_open_button", "next_open_enabled"]:
            assert_that(r[key] == rested[key], f"clicking a row leaves {key} as it was")
    desk.key("Right")
    r = desk.wait("an arrow key after a click on a row", lambda r: r["walk"] == "1")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    check_pair_rows(desk, r, NOTCHED, 1, "stepped on by an arrow key")
    desk.key("Escape")
    r = desk.wait("the walk from the list ended", lambda r: r["walk"] == "-1")
    time.sleep(0.3)
    check_pair_rows(desk, r, NOTCHED, -1, "once the walk is over")

    # Clicking a tick starts the walk there.
    desk.click(ticks[1])
    desk.wait("a click on a tick starts the walk at its pair", lambda r: r["walk"] == "1")

    # With a seam allowance the marks are the notches carried out to the cut
    # line, and the walk says whether those meet. Setting it is no step of the walk.
    r = set_width(desk, "10")
    assert_that(r["walk"] == "1" and r["seam_cut"] == "1", "the walk stays where it is while the allowance is set")
    for key in ("piece0.offset", "piece1.offset", "piece0.path", "piece1.path", "scale"):
        assert_that(r[key] == still[key], f"{key} is untouched by the allowance")
    assert_that(r["pair1.state"] == "meets" and r["pair1.on_cut"] == "1", "the matched pair's marks meet on the cut line")
    assert_that(r["walk_badge_text"] == "Pair 2 \u2713 marks meet", f"the desk says so ({r['walk_badge_text']})")
    assert_that(r["hint"].startswith("Pair 2 of 3: the marks meet on the cut line, 10.0 mm from the seam"),
                f"and so does the hint ({r['hint']})")
    scale = float(r["scale"])
    for k in range(3):
        x0, y0, x1, y1 = map(float, r[f"pair{k}.mark"].split(","))
        gap = ((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5
        assert_that(abs(gap - float(r[f"pair{k}.gap"])) < 2e-3,
                    f"pair {k + 1}'s gap is the distance between its two marks ({gap} vs {r[f'pair{k}.gap']})")
        for i, (notch, mark) in enumerate(zip(walk_pair(r, k, "notch"), walk_pair(r, k, "mark"))):
            away = span(notch, mark) / scale
            assert_that(9.5 < away < 12.5, f"pair {k + 1}'s mark on edge {i} is a seam allowance from its notch ({away})")
    assert_that(r["pair0.state"] == "apart" and r["pair2.state"] == "apart" and float(r["pair2.gap"]) > 0.3,
                "the other two pairs' marks do not meet")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    check_open(desk, r, 2, "2 of 3 open", "at a 10 mm allowance")
    check_pair_rows(desk, r, NOTCHED, 1, "at a 10 mm allowance")
    with_lines = dict(r)
    lined = kept + ("seam_cut_path", "seam_cut_length", "piece0.cut_path", "piece1.cut_path",
                    "piece0.cut_notch", "piece1.cut_notch")
    desk.key("Escape")
    r = desk.wait("walk ended to look at the bare desk", lambda r: r["walk"] == "-1")
    time.sleep(0.3)
    plain, box = desk_pixels(desk, r)
    # The open pairs' stretches lie along the cut line, under it: the line
    # is dashed all the way along as ever, and the matched pair is bare.
    check_stretches(desk, r, "with a cut line")
    assert_that("pair0.stretch" in r and "pair2.stretch" in r and "pair1.stretch" not in r,
                "the two pairs whose marks sit apart on the cut line are marked, the matched one is not")
    dashed_along(desk, screen_path(r["seam_cut_path"]), SEAM_COLOUR, "with the open pairs marked: the seam's cut line")
    for k in (2, 0, 1):
        desk.click(ticks[k])
        r = desk.wait(f"walk at pair {k + 1} with the cut line drawn", lambda r: r["walk"] == str(k))
        desk.xdo("mousemove", *CLEAR_SPOT)
        unmoved(r, f"walking to pair {k + 1} with a cut line", keys=lined, since=with_lines)
        check_lit(r, k, f"at pair {k + 1} with a cut line")
        for i, mark in enumerate(walk_pair(r, k, "mark")):
            assert_that(lit_near(desk, mark, 9) >= 60, f"pair {k + 1}'s mark on the cut line is lit (edge {i})")
        check_walk_adds_only(desk, plain, box, r, k, f"at pair {k + 1} with a cut line")
        check_stretches(desk, r, f"walking at pair {k + 1} with a cut line")
        shown = f"{float(r[f'pair{k}.gap']):.1f} mm apart"
        assert_that(r["walk_badge_text"] == (f"Pair {k + 1} \u00b7 {shown}" if k != 1 else "Pair 2 \u2713 marks meet"),
                    f"the desk says how pair {k + 1} sits ({r['walk_badge_text']})")
        left, top, width, height = map(int, r["walk_badge"].split(","))
        assert_that(cx + 38 <= left and left + width <= cx + cw and cy + 22 <= top and top + height <= cy + ch,
                    f"pair {k + 1}'s badge is wholly on the desk")

    # Moving an edge is still done by dragging; the walk follows what it finds.
    walked = desk.wait("walk at the matched pair", lambda r: r["walk"] == "1")
    grip = tuple(map(int, walked["piece1.ends_screen"].split(",")[2:]))
    desk.drag(grip, (grip[0] + 70, grip[1] - 30))
    r = desk.wait("bag dragged away while walking",
                  lambda r: r["matched"] == "0" and r["dragging"] == "0" and r["walk"] == "1")
    assert_that(r["pair1.state"] == "apart" and float(r["pair1.gap"]) > 5, "the walk sees the marks part")
    assert_that(r["open"] == "3" and r["open_text"] == "3 of 3 open", "and counts the pair as open again")
    assert_that(r["pair1.row_text"].endswith(f", {float(r['pair1.gap']):.1f} mm apart"),
                f"and its row in the list says how far apart ({r['pair1.row_text']})")
    assert_that(r["walk_badge_text"].startswith("Pair 2 \u00b7 ") and r["walk_badge_text"].endswith(" mm apart"),
                f"and says how far ({r['walk_badge_text']})")
    desk.key("ctrl+z")
    r = desk.wait("drag undone while walking", lambda r: r["matched"] == "1" and r["walk"] == "1")
    assert_that(r["pair1.state"] == "meets", "the marks meet again")
    assert_that(r["open"] == "2" and r["open_text"] == "2 of 3 open", "and the count is back at two")

    # Zoomed in on one pair, stepping brings the next onto the desk without
    # moving an edge or changing the zoom.
    spot = walk_pair(r, 1, "notch")[0]
    desk.xdo("mousemove", *spot)
    for _ in range(9):
        desk.xdo("click", 4)
    zoomed = desk.wait("zoomed in on the matched pair", lambda r: float(r["scale"]) > 3 * float(still["scale"]))
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    zoomed = read_report(desk.report_path)

    def on_show(report, k):
        return all(cx + 38 < x < cx + cw and cy + 22 < y < cy + ch
                   for x, y in walk_pair(report, k, "notch") + walk_pair(report, k, "mark"))

    assert_that(not on_show(zoomed, 0) and not on_show(zoomed, 2), "the other pairs are off the desk at this zoom")
    for keys, k in (("Right", 2), ("Home", 0), ("Right", 1)):
        desk.key(keys)
        r = desk.wait(f"{keys} at this zoom", lambda r: r["walk"] == str(k))
        assert_that(on_show(r, k), f"pair {k + 1} is brought onto the desk")
        unmoved(r, f"stepping to pair {k + 1} zoomed in", since=zoomed,
                keys=("piece0.offset", "piece1.offset", "scale", "undo", "matched", "allowance"))
        left, top, width, height = map(int, r["walk_badge"].split(","))
        assert_that(cx + 38 <= left and left + width <= cx + cw and cy + 22 <= top and top + height <= cy + ch,
                    f"pair {k + 1}'s badge is on the desk at this zoom")
    close(app, desk, "keyboard")

    # The walk is not part of the layout: the pattern reopens as it was left, not walking.
    app, desk = launch(NOTCHED)
    back = wait_shown(desk)
    assert_that(back["walk"] == "-1", "a reopened pattern is not being walked")
    for key in ("piece0.offset", "piece1.offset", "allowance", "matched"):
        assert_that(back[key] == with_lines[key], f"{key} is the same after reopening")
    # The toolbar button starts and ends the walk too.
    desk.click(desk.control("walk_button"))
    desk.wait("the Walk seam button starts the walk", lambda r: r["walk"] == "0")
    desk.key("Right")
    desk.wait("arrow keys step after the button", lambda r: r["walk"] == "1")
    desk.click(desk.control("walk_button"))
    desk.wait("the Walk seam button ends the walk", lambda r: r["walk"] == "-1")
    close(app, desk, "keyboard")

    # A pattern with the one notch pair has the one tick, and the walk stays on it.
    app, desk = launch(single_copy)
    start = wait_shown(desk)
    assert_that(start["pairs"] == "1" and start["walk"] == "-1", "the plain pocket has one notch pair")
    desk.key("w")
    r = desk.wait("W walks the one pair", lambda r: r["walk"] == "0")
    assert_that(r["walk_badge_text"].startswith("Pair 1 \u00b7 ") and r["pair0.gap"] == start["notch_gap"],
                "its gap is the gap between the notches")
    desk.key("Right", "Left", "End")
    time.sleep(0.3)
    r = read_report(desk.report_path)
    assert_that(r["walk"] == "0" and r["piece0.offset"] == start["piece0.offset"] and r["undo"] == "0",
                "the arrow keys leave the walk on it and the edges alone")
    # Its one pair is open, and the walk is on it: there is no other to jump to.
    assert_that(r["open_text"] == "1 of 1 open" and r["next_open_enabled"] == "0",
                "the only open pair is the one the walk is at")
    desk.key("n", "shift+n")
    time.sleep(0.3)
    assert_that(read_report(desk.report_path)["walk"] == "0", "N stays on the only open pair")
    desk.key("w")
    r = desk.wait("W ends the walk", lambda r: r["walk"] == "-1")
    assert_that(r["next_open_enabled"] == "1", "not walking, the open pair can be jumped to")
    # Matched, no pair is open: the count says so and N has nowhere to go.
    desk.key("m")
    r = desk.wait("the one pair matched", lambda r: r["matched"] == "1" and r["open"] == "0")
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.3)
    check_open(desk, r, 0, "Pair meets", "with its one pair matched")
    check_pair_rows(desk, r, single_copy, -1, "with its one pair matched")
    check_stretches(desk, r, "with its one pair matched")
    assert_that(r["next_open_enabled"] == "0", "Next open is greyed out")
    desk.key("n")
    desk.click(desk.control("next_open_button"))
    time.sleep(0.3)
    r = read_report(desk.report_path)
    assert_that(r["walk"] == "-1" and r["undo"] == "1", "N and Next open do not start a walk with nothing open")
    close(app, desk, "keyboard")


PLAIN_TICK = (84, 82, 74)  # the tick of a pair that meets: the strip's own ink (STRIP_INK_RGB in src/main.c)


def tick_colours(desk, report, k):
    """How many pixels of pair k's tick on the strip, clear of the seam it
    stands on, are plain, red and green."""
    x, y = map(int, report[f"pair{k}.tick"].split(","))
    pixels = desk.grab(x - 1, y - 6, 3, 13)
    return {name: sum(all(abs(pixels[(row * 3 + col) * 3 + c] - colour[c]) <= 45 for c in range(3))
                      for row in (0, 1, 2, 3, 9, 10, 11, 12) for col in range(3))
            for name, colour in (("plain", PLAIN_TICK), ("red", APART_COLOUR), ("green", MATCH_COLOUR))}


def check_in_step(desk, report, pattern, what):
    """The seam strip, the panel's list and the count beside the strip say the
    same thing as each other and as the desk: each pair's tick is in the
    colour of how its row says it sits, the count is the number of rows that
    do not meet, and the marker on the strip and the lit row are at the pair
    the walk is at, with that row in view."""
    pairs, walk = int(report["pairs"]), int(report["walk"])
    states = [report[f"pair{k}.state"] for k in range(pairs)]
    # The list against the desk, and its lit row against the walk.
    check_pair_rows(desk, report, pattern, walk, what)
    # The count against the list.
    open_now = sum(state != "meets" for state in states)
    text = (f"{open_now} of {pairs} open" if open_now else "Pair meets" if pairs == 1 else f"All {pairs} meet")
    check_open(desk, report, open_now, text, what)
    # (Nothing can be jumped to while an edge is in the hand.)
    elsewhere = any(state != "meets" for k, state in enumerate(states) if k != walk) and report["dragging"] == "0"
    assert_that(report["next_open_enabled"] == ("1" if elsewhere else "0"),
                f"{what}: Next open is {'live' if elsewhere else 'greyed out'}, as the count and the walk have it")
    # The strip against the list and the count: a red tick for each pair
    # that is open, a plain one for each that meets, and where the marker is.
    for k, state in enumerate(states):
        inked = tick_colours(desk, report, k)
        shown = "plain" if state == "meets" else "red"
        assert_that(inked[shown] >= 6 and all(count == 0 for name, count in inked.items() if name != shown),
                    f"{what}: pair {k + 1} is {state}, so its tick on the strip is {shown} ({inked})")
        lit = tick_lit(desk, report, k)
        assert_that(lit >= 60 if k == walk else lit == 0,
                    f"{what}: the strip's marker is {'at' if k == walk else 'not at'} pair {k + 1} ({lit})")
    if walk >= 0:
        left, top, width, height = map(int, report["panel"].split(","))
        x, y = map(int, report[f"pair{walk}.row"].split(","))
        assert_that(left < x < left + width and top + 8 <= y <= top + height - 8,
                    f"{what}: the row of the pair the walk is at is in view in the panel (at {y}, panel {top} to {top + height})")
        assert_that(report["walk_badge_text"].startswith(f"Pair {walk + 1} "), f"{what}: the desk's badge is that pair's")


def check_walk_in_step(launch, close, one_pair, notched):
    """Open a pattern, walk to the first pair that does not meet, and from there
    on the strip, the list and the count keep in step with each other through
    everything that changes how the pairs sit or where the walk is."""
    app, desk = launch(one_pair)
    wait_shown(desk)
    desk.key("w")
    desk.wait("the first pattern walked", lambda r: r["walk"] == "0")
    # Open the pattern over one that is being walked: nothing of that walk is left.
    desk.key("ctrl+o")
    time.sleep(1.5)
    desk.xdo("type", "--delay", "40", os.path.basename(notched))
    time.sleep(0.6)
    desk.key("Return")
    r = desk.wait("the notched pattern opened from the dialog", lambda r: r["pairs"] == "3" and r["dragging"] == "0",
                  timeout=8.0)
    desk.xdo("mousemove", *CLEAR_SPOT)
    time.sleep(0.5)
    r = read_report(desk.report_path)
    assert_that(r["walk"] == "-1" and r["walk_button"] and "walk_badge" not in r, "a pattern just opened is not being walked")
    check_in_step(desk, r, notched, "just opened")

    def settle(what, predicate):
        report = desk.wait(what, predicate)
        desk.xdo("mousemove", *CLEAR_SPOT)
        time.sleep(0.35)
        report = read_report(desk.report_path)
        check_in_step(desk, report, notched, what)
        return report

    # Lay the edges so that the first pair meets and the other two do not:
    # the walk goes to the second pair, the first that is open.
    desk.key("m")
    desk.wait("matched at the middle pair", lambda r: r["matched"] == "1")
    desk.key("Left", "Up")
    r = settle("the first pair brought together", lambda r: r["pair0.state"] == "meets" and r["undo"] == "3")
    assert_that([r[f"pair{k}.state"] for k in range(3)] == ["meets", "apart", "apart"] and r["open_text"] == "2 of 3 open",
                "the first pair meets and the other two are open")
    desk.key("n")
    r = settle("N walks to the first pair that does not meet", lambda r: r["walk"] == "1")
    assert_that(r["walk_badge_text"] == "Pair 2 \u00b7 1.4 mm apart", f"which is the second ({r['walk_badge_text']})")

    # Pointing at a tick says how far along each edge its pair sits and how
    # far apart its marks are; a tip with that comes up by the tick.
    lengths = notch_distances(notched)
    for k, sits in ((0, "the notches meet on the seam"), (2, "the notches sit 3.2 mm apart on the seam")):
        x, y = map(int, r[f"pair{k}.tick"].split(","))
        left, top = max(x - 260, 0), y - 110
        before = desk.grab(left, top, 520, 180)
        desk.xdo("mousemove", x, y)
        tip = desk.wait(f"pointing at tick {k + 1}", lambda r: r["strip_hover"] == str(k))["strip_tip"]
        reads = (f"Pair {k + 1} of 3: {sits} (no seam allowance set)./"
                 f"{lengths[k][0]:.1f} mm along Pocket facing, {lengths[k][1]:.1f} mm along Pocket bag.")
        assert_that(tip == reads, f"pointing at tick {k + 1} gives its distances ({tip})")
        time.sleep(1.6)
        after = desk.grab(left, top, 520, 180)
        shown = len(changed_pixels(before, after, (left, top, 520, 180)))
        assert_that(shown >= 3000, f"a tip comes up by tick {k + 1} ({shown} pixels changed)")
        desk.xdo("mousemove", *CLEAR_SPOT)
        desk.wait("pointer off the strip", lambda r: r["strip_hover"] == "-1")
        time.sleep(0.4)
        assert_that(desk.grab(left, top, 520, 180) == before, "and goes when the pointer leaves")

    # Stepping, by key, by tick and by row, onto pairs that meet and pairs that do not.
    desk.key("Right")
    settle("stepped on to the last pair", lambda r: r["walk"] == "2")
    desk.key("Home")
    r = settle("stepped back to the pair that meets", lambda r: r["walk"] == "0")
    assert_that(r["walk_badge_text"] == "Pair 1 \u2713 notches meet", "the walk is at the pair that meets")
    desk.click(pair(r["pair2.tick"]))
    r = settle("walked to the last pair by its tick", lambda r: r["walk"] == "2")
    desk.click(pair(r["pair1.row"]))
    r = settle("walked to the second pair by its row", lambda r: r["walk"] == "1")
    desk.click(desk.control("next_open_button"))
    r = settle("walked on to the next open pair by Next open", lambda r: r["walk"] == "2")

    # Whatever moves the marks: undo and redo, the allowance, an edge turned over.
    desk.key("ctrl+z", "ctrl+z")
    r = settle("the two nudges undone while walking", lambda r: r["undo"] == "1" and r["matched"] == "1")
    assert_that([r[f"pair{k}.state"] for k in range(3)] == ["apart", "meets", "apart"], "the middle pair meets again")
    desk.key("ctrl+shift+z")
    settle("one nudge redone", lambda r: r["undo"] == "2")
    desk.key("ctrl+z")
    settle("and undone again", lambda r: r["undo"] == "1" and r["matched"] == "1")
    r = set_width(desk, "10")
    check_in_step(desk, r, notched, "with a 10 mm allowance typed while walking")
    assert_that(r["walk"] == "2" and r["open_text"] == "2 of 3 open", "the walk stays at its pair as the allowance is set")
    desk.key("bracketright")
    settle("the allowance nudged wider", lambda r: r["allowance"] == "11.000")

    # An allowance too wide for any cut line to pass the notches: no pair has
    # marks to check, the panel grows a note above the list, and the row of
    # the pair the walk is at is still on show, wherever the walk goes.
    r = set_width(desk, "70")
    assert_that(all(r[f"pair{k}.state"] == "unmarked" for k in range(3)) and r["panel_cut_note"] != "",
                "at 70 mm no pair has both its marks")
    check_in_step(desk, r, notched, "with no cut line passing the notches")
    assert_that(r["open_text"] == "3 of 3 open", "pairs with no mark to check count as open")
    for keys, lands in (("Home", "0"), ("n", "1"), ("n", "2"), ("shift+n", "1"), ("End", "2")):
        desk.key(keys)
        settle(f"{keys} with the note above the list", lambda r: r["walk"] == lands)
    r = set_width(desk, "0")
    check_in_step(desk, r, notched, "with the allowance taken off again")

    # An edge dragged away: all three keep up while it moves, and after.
    desk.key("Home")
    r = settle("walk back at the first pair", lambda r: r["walk"] == "0")
    grip = tuple(map(int, r["piece1.ends_screen"].split(",")[2:]))
    desk.drag(grip, (grip[0] + 60, grip[1] - 25), release=False)
    r = desk.wait("the bag on its way", lambda r: r["dragging"] == "1" and r["pair1.state"] == "apart")
    time.sleep(0.35)
    r = read_report(desk.report_path)
    assert_that(r["open_text"] == "3 of 3 open" and r["walk"] == "0", "the count follows the edge while it is dragged")
    check_in_step(desk, r, notched, "in the middle of a drag")
    desk.xdo("mouseup", 1)
    settle("the bag let go", lambda r: r["dragging"] == "0" and r["matched"] == "0")
    desk.key("ctrl+z")
    r = settle("the drag undone", lambda r: r["matched"] == "1")
    assert_that(r["open_text"] == "2 of 3 open", "two pairs are open again")
    desk.key("h")
    settle("an edge turned over while walking", lambda r: r["piece0.flipped"] != r["piece1.flipped"])
    desk.key("ctrl+z")
    settle("and turned back", lambda r: r["piece0.flipped"] == r["piece1.flipped"] and r["matched"] == "1")

    # The walk over: no marker, no lit row, the count as it was.
    desk.key("Escape")
    r = settle("the walk ended", lambda r: r["walk"] == "-1")
    assert_that(r["open_text"] == "2 of 3 open", "the count stays when the walk ends")
    close(app, desk, "keyboard")


def assert_that(condition, what):
    if not condition:
        raise Failure(f"{what}: failed")


def main():
    for tool in ("Xvfb", "xdotool"):
        if not shutil.which(tool):
            print(f"gui-test: {tool} is not installed", file=sys.stderr)
            return 2
    for built in (APP, GRAB):
        if not os.path.exists(built):
            print(f"gui-test: {os.path.relpath(built, ROOT)} is missing; run `make gui-test`", file=sys.stderr)
            return 2

    tmp = tempfile.mkdtemp(prefix="seam-desk-test-")
    report_path = os.path.join(tmp, "report.txt")
    fixture_copy = os.path.join(tmp, "pocket-copy.json")
    shutil.copy(FIXTURE, fixture_copy)
    second_copy = os.path.join(tmp, "pocket-copy-2.json")
    shutil.copy(FIXTURE, second_copy)
    third_copy = os.path.join(tmp, "pocket-copy-3.json")
    shutil.copy(FIXTURE, third_copy)
    mirrored_copy = os.path.join(tmp, "pocket-mirrored-copy.json")
    shutil.copy(MIRRORED, mirrored_copy)
    fifth_copy = os.path.join(tmp, "pocket-copy-5.json")
    shutil.copy(FIXTURE, fifth_copy)
    notched_copy = os.path.join(tmp, "pocket-notches-copy.json")
    shutil.copy(NOTCHED, notched_copy)
    fourth_copy = os.path.join(tmp, "pocket-copy-4.json")
    shutil.copy(FIXTURE, fourth_copy)
    xvfb = None
    apps = []
    read_fd, write_fd = os.pipe()
    try:
        # -displayfd lets the server pick a free display, so other sessions are left alone.
        xvfb = subprocess.Popen(
            ["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1280x800x24", "-nolisten", "tcp"],
            pass_fds=[write_fd], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(write_fd)
        write_fd = None
        with os.fdopen(read_fd) as f:
            read_fd = None
            display = f.readline().strip()
        if not display:
            raise Failure("Xvfb did not start")

        # XDG_STATE_HOME keeps the remembered layouts of this run out of the user's own.
        env = dict(os.environ, DISPLAY=f":{display}", GDK_BACKEND="x11", GSETTINGS_BACKEND="memory",
                   NO_AT_BRIDGE="1", XDG_STATE_HOME=os.path.join(tmp, "state"))
        env.pop("WAYLAND_DISPLAY", None)

        def launch(pattern):
            if os.path.exists(report_path):
                os.remove(report_path)
            app = subprocess.Popen([APP, "--report", report_path, pattern], env=env, cwd=ROOT)
            apps.append(app)
            return app, Desk(report_path, env)

        def close(app, desk, how):
            if app.poll() is not None:
                raise Failure(f"the app exited early with status {app.returncode}")
            if how == "keyboard":
                desk.xdo("mousemove", 400, 400)
                desk.key("ctrl+q")
            else:
                app.terminate()
            try:
                status = app.wait(timeout=5)
            except subprocess.TimeoutExpired:
                raise Failure(f"the app did not close ({how})")
            if status != 0:
                raise Failure(f"the app closed with status {status} ({how})")

        app, desk = launch(FIXTURE)
        run_checks(desk)
        close(app, desk, "keyboard")
        print("gui-test: drag, snap, notch marks, flip, undo, nudge, Esc and zoom all behaved")
        check_reopening(launch, close, fixture_copy)
        print("gui-test: both edges come back where they were left after reopening")
        check_mirrored_flow(launch, close)
        print("gui-test: a mirrored bag drags on, snaps, turns over along the facing and reopens that way")
        check_allowance(launch, close)
        print("gui-test: a typed or nudged seam allowance draws both cut lines at once, edges untouched, "
              "notches carried out to them in line, and is remembered")
        check_gaps(launch, close, fixture_copy)
        print("gui-test: seam with no room for a cut line beside it is marked on the desk and listed in the panel")
        check_seam_line(launch, close, second_copy)
        print("gui-test: matched notches draw one cut line across the seam, which splits in two when the edges part")
        check_badge(launch, close, third_copy, turn_over=False)
        check_badge(launch, close, mirrored_copy, turn_over=True)
        print("gui-test: the matched badge keeps off the cut lines on either side of the seam and stays on the desk")
        check_walk(launch, close, fourth_copy)
        print("gui-test: the seam walk steps from notch pair to notch pair by key and by tick, lights the pair "
              "and shows its gap, edges and cut lines untouched; N and Next open jump to the pairs still open, "
              "counted beside the strip; the panel lists the pairs and a click on a row walks to it; "
              "each open pair has a red stretch between its marks, under the cut line")
        check_walk_in_step(launch, close, fifth_copy, notched_copy)
        print("gui-test: a pattern opened and walked to its first open pair keeps the strip, the list and the "
              "count in step through steps, undo, the allowance, a drag and a flip")
        return 0
    except (Failure, subprocess.SubprocessError) as e:
        print(f"gui-test: FAILED - {e}", file=sys.stderr)
        return 1
    finally:
        for fd in (read_fd, write_fd):
            if fd is not None:
                os.close(fd)
        for proc in (*apps, xvfb):
            if proc and proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
