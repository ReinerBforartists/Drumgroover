"""Drags a block chip out of the editor of the built VST3 with simulated mouse input (macOS CI runner).

Usage: python drag_test.py <DrumGroover.vst3> <drag_target binary> <output folder>
First drag: released over the drop target, which has to receive a MIDI file.
Second drag: released over nothing that accepts files, so the plugin has to remove its temporary file.
The output folder gets the dropped file, screenshots and the plugin log.
"""
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

LOG = Path(tempfile.gettempdir()) / "DrumGroover.log"
PLUGIN_W, PLUGIN_H = 1440, 810
# --block-1 .. --block-10 of style.css: the colors of the block chips.
CHIP_COLORS = [(0x3D, 0x7B, 0xFF), (0x27, 0xA8, 0x4A), (0xEC, 0x3D, 0x94), (0x0C, 0x9D, 0xB0), (0xF4, 0x48, 0x3F),
               (0x9D, 0x4B, 0xEB), (0xEE, 0x73, 0x16), (0xC4, 0x4B, 0xD0), (0x5E, 0x60, 0xEE), (0xC9, 0x8A, 0x00)]

if sys.argv[1] == "--host":
    from pedalboard import load_plugin
    load_plugin(sys.argv[2]).show_editor()
    sys.exit(0)

import numpy as np
import Quartz
from PIL import Image

plugin_path, target_bin, out = sys.argv[1], sys.argv[2], Path(sys.argv[3])
out.mkdir(parents=True, exist_ok=True)
dropped = out / "dropped.mid"
dropped.unlink(missing_ok=True)
LOG.unlink(missing_ok=True)


def screenshot(name):
    path = out / name
    subprocess.run(["screencapture", "-x", str(path)], check=True)
    return np.asarray(Image.open(path).convert("RGB")).astype(int)


def plugin_window(pid):
    """Bounds of the host's largest window as (x, y, width, height) in screen points."""
    windows = Quartz.CGWindowListCopyWindowInfo(Quartz.kCGWindowListOptionOnScreenOnly, Quartz.kCGNullWindowID)
    bounds = [w["kCGWindowBounds"] for w in windows if w["kCGWindowOwnerPID"] == pid]
    if not bounds:
        return None
    b = max(bounds, key=lambda r: r["Width"] * r["Height"])
    if b["Width"] < 600:
        return None
    return int(b["X"]), int(b["Y"]), int(b["Width"]), int(b["Height"])


def find_chip(window):
    """Center of the first block chip in the toolbar, in screen points, or None."""
    image = screenshot("search.png")
    scale = image.shape[1] / Quartz.CGDisplayBounds(Quartz.CGMainDisplayID()).size.width
    x, y, w, h = window
    top = y + max(h - PLUGIN_H, 0)
    area = image[int(top * scale):int((top + 90) * scale), int(x * scale):int((x + w) * scale)]
    match = np.zeros(area.shape[:2], bool)
    for color in CHIP_COLORS:
        match |= np.abs(area - np.array(color)).max(axis=2) < 40
    for row in range(match.shape[0]):
        run = 0
        for col in range(match.shape[1]):
            run = run + 1 if match[row, col] else 0
            if run >= int(30 * scale):
                return x + (col - run // 2) / scale, top + row / scale + 8
    return None


def dialog_button(window):
    """Right button (Pause, Close, OK) of the bake dialog in the last screenshot of find_chip, in screen points.

    The dialog is centered in the web view, 440 wide; its height follows the text, so its lower edge is
    searched downwards in the empty left margin.
    """
    image = np.asarray(Image.open(out / "search.png").convert("RGB")).astype(int)
    scale = image.shape[1] / Quartz.CGDisplayBounds(Quartz.CGMainDisplayID()).size.width
    x, y, w, h = window
    cx, cy = x + w / 2, y + max(h - PLUGIN_H, 0) + PLUGIN_H / 2
    column = image[:, int((cx - 210) * scale)]
    bottom = int(cy * scale)
    box = column[bottom]
    while bottom + 1 < len(column) and np.abs(column[bottom + 1] - box).max() <= 3:
        bottom += 1
    return cx + 170, bottom / scale - 37


def mouse(kind, point):
    event = Quartz.CGEventCreateMouseEvent(None, kind, point, Quartz.kCGMouseButtonLeft)
    Quartz.CGEventPost(Quartz.kCGHIDEventTap, event)
    time.sleep(0.03)


def drag(start, end, steps=25):
    for i in range(1, steps + 1):
        mouse(Quartz.kCGEventLeftMouseDragged,
              (start[0] + (end[0] - start[0]) * i / steps, start[1] + (end[1] - start[1]) * i / steps))


def log_text():
    return LOG.read_text(errors="replace") if LOG.exists() else ""


def drag_chip_out(chip, title, destination):
    """Press on the chip, leave the web view upwards (the title bar), then move to the destination and release."""
    # Activate the window first: in an inactive one the press only activates it and does not reach the chip.
    mouse(Quartz.kCGEventLeftMouseDown, title)
    mouse(Quartz.kCGEventLeftMouseUp, title)
    time.sleep(1.0)   # longer than the double-click time: a double click on the title bar would zoom
    mouse(Quartz.kCGEventMouseMoved, chip)
    time.sleep(0.5)
    mouse(Quartz.kCGEventLeftMouseDown, chip)
    drag(chip, title)
    # The request goes from the web view to the plugin; keep the button down and moving meanwhile.
    for _ in range(20):
        drag(title, (title[0] + 6, title[1]), 2)
        drag((title[0] + 6, title[1]), title, 2)
    drag(title, destination, 60)
    time.sleep(1.0)
    mouse(Quartz.kCGEventLeftMouseUp, destination)
    time.sleep(3.0)


failures = []
print("may post events:", Quartz.CGPreflightPostEventAccess())
print("screen:", Quartz.CGDisplayBounds(Quartz.CGMainDisplayID()).size)

target_log = open(out / "target.txt", "w")
target = subprocess.Popen([target_bin, str(dropped.resolve())], stdout=target_log, stderr=subprocess.STDOUT)
host = subprocess.Popen([sys.executable, __file__, "--host", plugin_path])
try:
    window = chip = None
    # The first start of the editor bakes the sound cache behind a dialog (about 10 minutes on the runner).
    # The test does not need the sounds: it ends the bake with the dialog's Pause and Close.
    deadline = time.time() + 600
    while time.time() < deadline and host.poll() is None:
        time.sleep(5)
        window = plugin_window(host.pid)
        if window and "UI loaded" in log_text():
            time.sleep(5)
            chip = find_chip(window)
            if chip:
                break
            button = dialog_button(window)
            mouse(Quartz.kCGEventMouseMoved, button)
            mouse(Quartz.kCGEventLeftMouseDown, button)
            mouse(Quartz.kCGEventLeftMouseUp, button)
    if not chip:
        screenshot("no_chip.png")
        raise RuntimeError(f"no block chip found (window {window})")

    x, y, w, h = window
    title = (x + w / 2, y + max(h - PLUGIN_H, 28) / 2)
    center = next(line for line in (out / "target.txt").read_text().splitlines() if line.startswith("center"))
    destination = tuple(float(v) for v in center.split()[1:3])
    print(f"window {window}  chip {chip}  title {title}  target {destination}")

    drag_chip_out(chip, title, destination)
    screenshot("after_drop.png")
    if not dropped.exists():
        failures.append("the drop target received no file")
    else:
        data = dropped.read_bytes()
        notes = sum(1 for i in range(len(data) - 2) if data[i] == 0x99 and data[i + 2] > 0)
        print(f"dropped.mid: {len(data)} bytes, {notes} note-on events with status byte")
        if data[:4] != b"MThd" or b"MTrk" not in data:
            failures.append("the dropped file is not a MIDI file")

    # The plugin's temporary file (same name for the same block). The first drag leaves it for the target;
    # the second one writes it again and has to remove it. The release build logs nothing about drags.
    lines = (out / "target.txt").read_text().splitlines()
    sources = [Path(line.split(" ", 1)[1]) for line in lines if line.startswith("dropped ")]
    if sources:
        written = sources[0].stat().st_mtime_ns
        drag_chip_out(chip, title, title)
        screenshot("after_cancel.png")
        if sources[0].exists():
            if sources[0].stat().st_mtime_ns == written:
                # Try once more: does only the first press after a drag get lost?
                drag_chip_out(chip, title, title)
                again = "did not start either" if sources[0].exists() and sources[0].stat().st_mtime_ns == written else "started"
                failures.append(f"the second drag did not start (the plugin did not write the file again); a third {again}")
            else:
                failures.append("a drag released over no target did not remove its file")
        else:
            print("released over no target: temporary file removed")
except Exception as error:
    failures.append(repr(error))
finally:
    host.kill()
    target.kill()
    target_log.close()
    if LOG.exists():
        shutil.copy(LOG, out / "DrumGroover.log")

print((out / "target.txt").read_text())
print(log_text())
for failure in failures:
    print("FAIL", failure)
print("FAILED" if failures else "PASSED")
sys.exit(1 if failures else 0)
