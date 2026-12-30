"""Functional test of the built VST3 on the CI runner: the drums make sound and the web UI loads.

Usage: python smoke_test.py <DrumGroover.vst3> <output folder>
The output folder gets the rendered hits (drums.wav) and a screenshot of the editor (editor.png).
"""
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import numpy as np
from pedalboard import load_plugin
from pedalboard.io import AudioFile

RATE = 48000
# Notes of the 808 kit (the default engine) that are calculated live, so they need no sound cache: each one has to be heard.
LIVE = {36: "Kick", 38: "Snare", 40: "Rim Shot", 48: "Rack Tom 1", 41: "Floor Tom 2"}
# These play from the sound cache; their level is only reported.
CACHED = {22: "Closed Hi-Hat", 49: "Cymbal 2", 51: "Ride"}

plugin_path, out = sys.argv[1], Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
log = Path(tempfile.gettempdir()) / "DrumGroover.log"   # written by the plugin, one line per UI load
log.unlink(missing_ok=True)

plugin = load_plugin(plugin_path)
failures = []


def hit(note):
    messages = [(bytes([0x99, note, 110]), 0.05), (bytes([0x89, note, 0]), 0.15)]
    return plugin(messages, duration=1.0, sample_rate=RATE, reset=False)


hits = []
for note, name in {**LIVE, **CACHED}.items():
    audio = hit(note)
    hits.append(audio[:2])
    peak = float(np.max(np.abs(audio[:2])))
    finite = bool(np.all(np.isfinite(audio)))
    print(f"{name:14s} note {note:3d}  peak {peak:.4f}")
    if not finite:
        failures.append(f"{name}: output is not finite")
    if note in LIVE and peak < 0.01:
        failures.append(f"{name}: silent")

with AudioFile(str(out / "drums.wav"), "w", RATE, 2) as f:
    f.write(np.concatenate(hits, axis=1))

# The editor: open it for a while, take a screenshot, close it.
close = threading.Event()


def screenshot_and_close():
    time.sleep(40)
    subprocess.run(["screencapture", "-x", str(out / "editor.png")], check=False)
    close.set()


threading.Thread(target=screenshot_and_close, daemon=True).start()
plugin.show_editor(close)

text = log.read_text(errors="replace") if log.exists() else ""
print(text)
if "UI loaded" not in text:
    failures.append("the web UI did not report that it has loaded")

for failure in failures:
    print("FAIL", failure)
print("FAILED" if failures else "PASSED")
sys.exit(1 if failures else 0)
