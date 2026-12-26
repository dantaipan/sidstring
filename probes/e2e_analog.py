#!/usr/bin/env python3
"""Pick -> sound at the C64U's analog out, through SIDstring's whole chain (tracker, voicer,
C64Link, DMA, the 6581): plays a WAV take into the real processor (the hidden hardware test,
in real time) while recording the C64U's analog out on the audio interface, both on
CLOCK_MONOTONIC_RAW.

The take must have its picks after silence (each note fades out before the next), so the
C64's notes start from silence and can be timed. Make one with --make-take.

  .venv/bin/python probes/e2e_analog.py --make-take captures/e2e_take.wav
  .venv/bin/python probes/e2e_analog.py captures/e2e_take.wav [--block 128] [--input 2]

Reports per pick: the pick (in the take) -> the C64's onset on the analog input, counted from
when the pick's block reached SIDstring (so: no interface input latency; add one buffer plus the
converters, ~1.5 ms, for live playing).
"""
from __future__ import annotations

import argparse
import os
import subprocess
import time
from pathlib import Path

import numpy as np
import sounddevice as sd
from scipy.io import wavfile

from monitor_probe import InputRecorder, level_onset, SR
from c64u import host
import pitch_probe

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / "build/release/plugin/sidstring-tests_artefacts/Release/sidstring-tests"
NOTES = [40, 45, 50, 55, 59, 64, 69, 76, 52, 57, 62, 67]


def make_take(path: str):
    rng = np.random.default_rng(3)
    parts, picks = [np.zeros(int(0.5 * SR))], []
    pos = len(parts[0])
    for n in NOTES:
        hz = 440 * 2 ** ((n - 69) / 12)
        tone = pitch_probe.karplus_strong(hz, 0.7, rng) * 0.4
        tone[-int(0.05 * SR):] *= np.linspace(1, 0, int(0.05 * SR))   # palm-muted at the end
        picks.append(pos)
        parts += [tone, np.zeros(int(0.35 * SR))]
        pos += len(tone) + int(0.35 * SR)
    x = np.concatenate(parts) + rng.normal(0, 3e-5, pos)
    wavfile.write(path, SR, (np.clip(x, -1, 1) * 32767).astype(np.int16))
    np.savetxt(path + ".picks", np.array(picks), fmt="%d")
    print(f"wrote {path}: {len(NOTES)} picks, {pos / SR:.1f} s")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("take", nargs="?")
    ap.add_argument("--make-take")
    ap.add_argument("--block", type=int, default=128)
    ap.add_argument("--input", type=int, default=2)
    ap.add_argument("--device", default="Scarlett 2i2 4th Gen")
    args = ap.parse_args()
    if args.make_take:
        make_take(args.make_take)
        return
    picks = np.loadtxt(args.take + ".picks", dtype=int)
    secs = wavfile.read(args.take)[1].shape[0] / SR
    clock = ROOT / "captures/e2e_clock.txt"
    env = dict(os.environ, SIDSTRING_HW_HOST=host(), SIDSTRING_HW_WAV=args.take,
               SIDSTRING_HW_OUT=str(ROOT / "captures/e2e_stream.wav"), SIDSTRING_HW_SECONDS=str(secs),
               SIDSTRING_HW_BLOCK=str(args.block), SIDSTRING_HW_CLOCKLOG=str(clock))
    nin = sd.query_devices(args.device)["max_input_channels"]
    with InputRecorder(args.device, nin) as rec:
        time.sleep(0.3)
        r = subprocess.run([str(TESTS), "hardware: a guitar take plays the C64U"], env=env,
                           capture_output=True, text=True)
        time.sleep(0.5)
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        raise SystemExit("the hardware test failed")
    t0, x = rec.signal()
    print(f"input: {rec.dropped} samples dropped by the interface, filled with silence")
    log = np.loadtxt(clock)
    starts, times = log[:, 0].astype(int), log[:, 1]
    ch = x[:, args.input - 1]
    lat = []
    for s in picks:
        b = int(np.searchsorted(starts, s, side="right")) - 1
        if b < 0 or b >= len(starts):
            continue
        block_end = starts[b] + args.block
        t_pick = times[b] - (block_end - s) / SR      # the pick's sample, as if the interface had no latency
        i = int(round((times[b] - t0) * SR))           # look from when SIDstring got it
        k = level_onset(ch, i, int(0.25 * SR))
        lat.append((t0 + k / SR - t_pick) * 1000 if k is not None else np.nan)
    lat = np.array(lat)
    names = [pitch_probe.NOTE_NAMES[n % 12] + str(n // 12 - 1) for n in NOTES]
    print("pick -> C64U analog out (ms, no interface latency):")
    print("  " + "  ".join(f"{n}:{v:.1f}" for n, v in zip(names, lat)))
    ok = lat[~np.isnan(lat)]
    print(f"  median {np.median(ok):.1f} ms, min {ok.min():.1f}, max {ok.max():.1f}  ({len(ok)}/{len(lat)} found)")
    print(f"  + interface input at {args.block} samples ~ {1000 * args.block / SR + 1.5:.1f} ms when playing live")


if __name__ == "__main__":
    main()
