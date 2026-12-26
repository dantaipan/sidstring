#!/usr/bin/env python3
"""Phase 0 probe for Spectral SID: can a held SID voice change its loudness?

A SID voice has no volume of its own; the envelope's sustain level is the only per-voice level.
This plays a triangle on SID 1 voice 1 ($D400) and, while the gate stays on, changes the sustain
level up and down, then re-gates. It records the C64U audio stream and prints the level of each
step, so we know which moves work on the real 6581:

  step                      expected if the datasheet folklore holds
  S=6 gated                 level L6
  raise S to 15 (no gate)   stays at L6 (the envelope never climbs in sustain)
  lower S to 3              falls to L3
  raise S to 10 (no gate)   stays at L3
  re-gate with S=10         jumps to L10 (attack again)

  .venv/bin/python probes/sustain_probe.py [--sid D400] [--out captures/sustain.wav]
"""
from __future__ import annotations

import argparse
import time
from pathlib import Path

import numpy as np

from c64u import Dma, Lock, host, listen

PAL_CLOCK = 985248
STEP = 1.0


def freq_word(hz: float) -> int:
    return round(hz * 16777216 / PAL_CLOCK)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sid", default="D400")
    ap.add_argument("--hz", type=float, default=440.0)
    ap.add_argument("--out", default="captures/sustain.wav")
    args = ap.parse_args()
    base = int(args.sid, 16)
    h = host()
    with Lock(h):
        dma = Dma(h)
        f = freq_word(args.hz)

        def regs(off: int, *vals: int):
            dma.write(base + off, bytes(vals))
            dma.identify()          # wait until it has landed

        regs(0x15, 0, 0, 0, 0x0F)                 # no filter, volume 15
        regs(0x00, f & 0xFF, f >> 8, 0, 8, 0x10)  # freq, pw, triangle, gate off
        regs(0x05, 0x00, 0x60)                    # A0 D0, S6 R0
        rec = listen.Recorder(h).start()
        dma.sleep(0.5)
        marks = []

        def mark(label: str, *writes):
            for off, vals in writes:
                regs(off, *vals)
            marks.append((time.perf_counter(), label))
            dma.sleep(STEP)

        try:
            run_steps(mark, regs, dma)
        finally:
            regs(0x04, 0x10)                       # never leave the voice droning
            regs(0x00, 0, 0)
        stereo = rec.stop()
        dma.close()
        return finish(args, stereo, marks)


def run_steps(mark, regs, dma):
    if True:
        regs(0x06, 0xA0)
        mark("S=10 gated", (0x04, (0x11,)))
        mark("lower S to 6", (0x06, (0x60,)))
        mark("lower S to 3", (0x06, (0x30,)))
        mark("raise S to 10", (0x06, (0xA0,)))
        regs(0x04, 0x10)                           # gate off (release 0: about 6 ms)
        dma.sleep(0.03)
        mark("re-gate (30ms), S=10", (0x04, (0x11,)))
        mark("lower S to 3", (0x06, (0x30,)))
        regs(0x06, 0xA0)                           # quick re-gate: S up, gate off/on back to back
        regs(0x04, 0x10)
        mark("re-gate (fast), S=10", (0x04, (0x11,)))
        mark("gate off", (0x04, (0x10,)))


def finish(args, stereo, marks):
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    listen.save_wav(args.out, stereo)
    x = listen.mono(stereo).astype(np.float64)   # already -1..1
    rate = listen.RATE
    # the stream is about 40 ms late; find the first onset to align
    env = np.sqrt(np.convolve(x * x, np.ones(480) / 480, mode="same"))
    onset = int(np.argmax(env > 0.2 * env.max()))
    print(f"{'step':<22} {'rms dBFS':>9}  (middle 0.6 s)   level, 10 ms frames, first 60 ms")
    for k, (t, label) in enumerate(marks):
        start = onset + int((t - marks[0][0]) * rate)
        seg = x[start + int(0.2 * rate): start + int(0.8 * rate)]
        rms = float(np.sqrt(np.mean(seg * seg))) if len(seg) else 0.0
        db = 20 * np.log10(max(rms, 1e-9))
        fr = [20 * np.log10(max(1e-9, float(np.sqrt(np.mean(x[start + i:start + i + 480] ** 2)))))
              for i in range(0, 6 * 480, 480)]
        print(f"{label:<22} {db:9.1f}   " + " ".join(f"{v:6.1f}" for v in fr))
    print(f"saved {args.out}")


if __name__ == "__main__":
    main()
