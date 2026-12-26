#!/usr/bin/env python3
"""Run the streaming tracker over a DI take and list every detected note:
onset time, pick -> first accepted pitch, the first note, the settled note (60-250 ms), and the
octave/semitone disagreement between them."""
import sys, math
import numpy as np
import pitch_probe as p

NAMES = p.NOTE_NAMES

def name(hz):
    if not hz: return "-"
    m = 69 + 12 * math.log2(hz / 440)
    r = round(m)
    return f"{NAMES[r % 12]}{r // 12 - 1}{(m - r) * 100:+.0f}c"

x = p.load_wav(sys.argv[1])
ev = p.run(x)
print(f"{len(ev)} onsets")
print(f"{'t (s)':>7} {'->pitch':>8}  {'first':>10}  {'settled':>10}  note")
for e in ev:
    t = e["onset"] / p.SR
    f = e["first"]
    settled = [hz for s, hz in e["track"] if s - e["onset"] > 0.06 * p.SR]
    sh = float(np.median(settled)) if settled else 0.0
    flag = ""
    if f and sh:
        d = 1200 * math.log2(f[1] / sh)
        if abs(d) > 50: flag = f"first off by {d:+.0f}c"
    if not f: flag = "no pitch"
    ms = f"{1000 * (f[0] - e['onset']) / p.SR:6.1f}ms" if f else "      -"
    print(f"{t:7.2f} {ms:>8}  {name(f[1]) if f else '-':>10}  {name(sh):>10}  {flag}")
