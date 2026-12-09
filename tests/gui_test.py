#!/usr/bin/env python3
"""Drives the real Seam Pattern Desk window on a private Xvfb display.

Drags one pocket edge onto the other with xdotool and checks, through the
app's --report file, that the notches snap together, that undo, nudging, Esc
and the keyboard shortcuts behave, that both notch marks stay visible when the
edges lie on top of each other, that an edge can be turned over onto the other
one's notch, and that closing and reopening the desk brings both edges back as
they were left. Run with `make gui-test`.
"""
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
FIXTURE = os.path.join(ROOT, "fixtures", "pocket.json")
MIRRORED = os.path.join(ROOT, "fixtures", "pocket-mirrored.json")  # bag drawn the other way round
DEADLINE = time.monotonic() + 150  # hard stop for the whole run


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

    def colours_near(self, centre, radius):
        """Counts the screen pixels of each edge's colour within radius of centre."""
        size = 2 * radius + 1
        out = self.report_path + ".ppm"
        box = (centre[0] - radius, centre[1] - radius, size, size)
        subprocess.run([GRAB, *map(str, box), out], env=self.env, check=True, timeout=10)
        with open(out, "rb") as f:
            header = [f.readline().split() for _ in range(3)]
            pixels = f.read()
        if header[0] != [b"P6"] or header[1] != [str(size).encode()] * 2 or len(pixels) != size * size * 3:
            raise Failure("could not read the screen grab")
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
