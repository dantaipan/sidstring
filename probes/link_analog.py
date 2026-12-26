#!/usr/bin/env python3
"""Note-on pushed into C64Link (engine, flusher, DMA) -> onset at the C64U's analog out. No tracker:
isolates the link and the chip. Rotates SIDs like the voicer.

  .venv/bin/python probes/link_analog.py [--notes 40] [--hold 0.25] [--gap 0.25]
"""
import argparse, os, subprocess, time
from pathlib import Path
import numpy as np
import sounddevice as sd
from monitor_probe import InputRecorder, level_onset, SR
from c64u import host

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / "build/release/plugin/sidstring-tests_artefacts/Release/sidstring-tests"

ap = argparse.ArgumentParser()
ap.add_argument("--notes", type=int, default=40)
ap.add_argument("--hold", type=float, default=0.25)
ap.add_argument("--gap", type=float, default=0.25)
ap.add_argument("--input", type=int, default=2)
ap.add_argument("--device", default="Scarlett 2i2 4th Gen")
args = ap.parse_args()
clock = ROOT / "captures/link_clock.txt"
seq = [57, 64, 60, 67, 62, 69, 55, 52]
notes = ",".join(str(seq[i % len(seq)]) for i in range(args.notes))
env = dict(os.environ, SIDSTRING_HW_HOST=host(), SIDSTRING_HW_OUT=str(ROOT / "captures/link_stream.wav"),
           SIDSTRING_HW_NOTES=notes, SIDSTRING_HW_ROTATE="1", SIDSTRING_HW_HOLD=str(args.hold),
           SIDSTRING_HW_GAP=str(args.gap), SIDSTRING_HW_CLOCKLOG=str(clock))
nin = sd.query_devices(args.device)["max_input_channels"]
with InputRecorder(args.device, nin) as rec:
    time.sleep(0.3)
    r = subprocess.run([str(TESTS), "hardware: fixed notes without the tracker"], env=env, capture_output=True, text=True)
    time.sleep(0.5)
if r.returncode != 0:
    print(r.stdout[-2000:]); raise SystemExit("hardware test failed")
t0, x = rec.signal()
print(f"input: {rec.dropped} samples dropped by the interface, filled with silence")
pushes = np.atleast_1d(np.loadtxt(clock))
ch = x[:, args.input - 1]
lat = []
for t in pushes:
    k = level_onset(ch, int(round((t - t0) * SR)), int(0.2 * SR))
    lat.append((t0 + k / SR - t) * 1000 if k is not None else np.nan)
lat = np.array(lat)
print("push -> analog out (ms): " + " ".join(f"{v:.1f}" for v in lat))
ok = lat[~np.isnan(lat)]
print(f"median {np.median(ok):.1f}, min {ok.min():.1f}, max {ok.max():.1f}; over 20 ms: {int(np.sum(ok > 20))}/{len(ok)}")
# the sound's decay at the analog out: the level just after the attack against late in the note
# (RMS over 10 ms; whole periods enough for these notes). SoftDecay steps the chip's sustain down.
early, late = [], []
for t, l in zip(pushes, lat):
    if np.isnan(l):
        continue
    k = int(round((t + l / 1000 - t0) * SR))
    rms = lambda a, b: float(np.sqrt(np.mean(ch[k + int(a * SR):k + int(b * SR)] ** 2)))
    early.append(rms(0.003, 0.013))
    late.append(rms(args.hold - 0.03, args.hold - 0.02))
if early:
    d = 20 * np.log10(np.array(late) / np.array(early))
    print(f"level late in the note vs just after the attack: median {np.median(d):+.1f} dB (min {d.min():+.1f}, max {d.max():+.1f})")
# each SID's level on this input (the notes alternate SIDs): with C64 audio Mono the C64U's pans
# are Center, so both should match; Left 3 / Right 3 put SID 1 about 10 dB lower on the right
if len(early) >= 4:
    e = 20 * np.log10(np.array(early))
    print(f"level just after the attack: SID 1 notes {np.median(e[0::2]):.1f} dBFS, SID 2 notes {np.median(e[1::2]):.1f} dBFS")
