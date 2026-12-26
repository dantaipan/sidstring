#!/usr/bin/env python3
"""Phase 0 probe: how soon after a pick can we know the note?

Runs an onset detector and a streaming McLeod (MPM) pitch tracker, hop by hop, as the plugin
would, and reports per note: onset detection delay, time to the first accepted pitch estimate
(onset -> estimate), its error, and the settled error.

  .venv/bin/python probes/pitch_probe.py                    # synthetic plucks (Karplus-Strong)
  .venv/bin/python probes/pitch_probe.py take.wav [--notes E2,A2,...]   # a real DI recording

With a WAV, onsets come from the detector only (no ground truth unless --notes gives the
played notes in order).
"""
from __future__ import annotations

import argparse
import math
import wave

import numpy as np

SR = 48000
HOP = 64                 # 1.33 ms: the plugin's block granularity
MAX_WIN = 2048           # 42.7 ms: never look further back than this
MIN_HZ, MAX_HZ = 70.0, 1400.0
CLARITY = 0.88           # MPM key-maximum threshold (relative to the best peak)
ACCEPT = 0.70            # clarity needed to accept an estimate (with two stable hops)
PERIODS = 3.0            # once a pitch is known, the window is this many periods
STABLE_CENTS = 30.0      # two consecutive estimates within this -> accept

NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def note_hz(name: str) -> float:
    n, octave = name[:-1], int(name[-1])
    midi = NOTE_NAMES.index(n) + 12 * (octave + 1)
    return 440.0 * 2 ** ((midi - 69) / 12)


def cents(a: float, b: float) -> float:
    return 1200.0 * math.log2(a / b)


# --- synthetic guitar --------------------------------------------------------------------

def karplus_strong(hz: float, seconds: float, rng: np.random.Generator, bright: float = 0.5) -> np.ndarray:
    n = int(seconds * SR)
    period = SR / hz
    p = int(period)
    frac = period - p                      # fractional delay via first-order allpass
    c = (1 - frac) / (1 + frac)
    buf = rng.uniform(-1, 1, p)
    # pluck position comb (roughly 1/5 of the string): makes the spectrum guitar-like
    pos = max(1, p // 5)
    buf = buf - np.roll(buf, pos)
    out = np.zeros(n)
    idx, prev_x, prev_y = 0, 0.0, 0.0
    damp = 0.996 + 0.003 * bright
    for i in range(n):
        x = buf[idx]
        out[i] = x
        nxt = buf[(idx + 1) % p]
        avg = damp * (bright * x + (1 - bright) * 0.5 * (x + nxt))
        y = c * avg + prev_x - c * prev_y   # allpass for the fractional part
        prev_x, prev_y = avg, y
        buf[idx] = y
        idx = (idx + 1) % p
    return out / (np.max(np.abs(out)) + 1e-9)


def synth_take(notes: list[str], gap: float = 0.8, seed: int = 1):
    rng = np.random.default_rng(seed)
    total = int((0.3 + gap * len(notes) + 0.5) * SR)
    sig = rng.normal(0, 0.002, total)      # interface noise floor, about -54 dBFS
    truth = []
    for k, name in enumerate(notes):
        t0 = int((0.3 + gap * k) * SR)
        tone = karplus_strong(note_hz(name), gap + 0.3, rng) * 0.5
        end = min(total, t0 + len(tone))
        # mute the previous note (palm on strings) just before the next pick
        sig[t0 - 96:t0] *= np.linspace(1, 0.05, 96)
        sig[t0:] *= 0.05
        sig[t0:end] += tone[: end - t0]
        truth.append((t0, note_hz(name), name))
    return sig.astype(np.float64), truth


# --- onset detector ----------------------------------------------------------------------

class OnsetDetector:
    """High-passed energy, short vs long average, per hop. Fires at most every 50 ms."""

    def __init__(self, ratio: float = 6.0, floor: float = 3e-8):
        self.short = 0.0
        self.long = 1e-6
        self.prev = 0.0
        self.ratio, self.floor = ratio, floor
        self.hold = 0

    def process(self, hop: np.ndarray) -> bool:
        hp = np.diff(np.concatenate(([self.prev], hop)))      # first difference = crude HPF
        self.prev = hop[-1]
        e = float(np.mean(hp * hp))
        self.short = 0.5 * self.short + 0.5 * e
        fired = False
        if self.hold > 0:
            self.hold -= 1
        elif self.short > self.ratio * self.long and self.short > self.floor:
            fired = True
            self.hold = int(0.05 * SR / HOP)
        self.long = 0.97 * self.long + 0.03 * e
        return fired


# --- MPM pitch ---------------------------------------------------------------------------

def mpm(x: np.ndarray) -> tuple[float, float]:
    """McLeod pitch method on x. Returns (hz, clarity); hz 0 when no pitch."""
    n = len(x)
    max_lag = min(n // 2, int(SR / MIN_HZ) + 2)
    min_lag = int(SR / MAX_HZ)
    if max_lag <= min_lag + 2:
        return 0.0, 0.0
    x = x - x.mean()
    # autocorrelation and m' via FFT / cumulative sums
    size = 1 << (2 * n - 1).bit_length()
    f = np.fft.rfft(x, size)
    acf = np.fft.irfft(f * np.conj(f), size)[:max_lag + 1]
    sq = x * x
    cs = np.concatenate(([0.0], np.cumsum(sq)))
    lags = np.arange(max_lag + 1)
    m = cs[n - lags] + (cs[n] - cs[lags])           # sum x[i]^2 + x[i+tau]^2
    nsdf = 2 * acf / np.maximum(m, 1e-12)
    # key maxima: highest point between each positive-going and negative-going zero crossing
    peaks = []
    pos = False
    best_i, best_v = 0, -1.0
    for i in range(1, max_lag):
        if nsdf[i - 1] <= 0 < nsdf[i]:
            pos, best_i, best_v = True, i, nsdf[i]
        elif pos and nsdf[i - 1] > 0 >= nsdf[i]:
            if best_i >= min_lag:
                peaks.append((best_i, best_v))
            pos = False
        elif pos and nsdf[i] > best_v:
            best_i, best_v = i, nsdf[i]
    if not peaks:
        return 0.0, 0.0
    top = max(v for _, v in peaks)
    for i, v in peaks:
        if v >= CLARITY * top:
            a, b, c = nsdf[i - 1], nsdf[i], nsdf[i + 1]
            d = a - 2 * b + c
            shift = 0.5 * (a - c) / d if d != 0 else 0.0
            return SR / (i + shift), float(v)
    return 0.0, 0.0


# --- streaming run -----------------------------------------------------------------------

def run(sig: np.ndarray):
    det = OnsetDetector()
    events = []          # dicts: onset sample, first estimate (sample, hz), settled hz
    cur = None
    last_est = None
    for h in range(0, len(sig) - HOP, HOP):
        hop = sig[h:h + HOP]
        end = h + HOP
        if det.process(hop):
            cur = {"onset": end, "first": None, "track": []}
            events.append(cur)
            last_est = None
        if cur is None:
            continue
        since = end - cur["onset"]
        n = min(since, MAX_WIN)
        if last_est:                                   # slide off the pick transient
            n = min(n, max(256, int(PERIODS * SR / last_est) + HOP))
        if last_est:
            hz, clar = mpm(sig[end - n:end])
        else:
            # no pitch yet: the onset may have been pick noise before the tone, so also try
            # shorter windows ending now and keep the clearest
            hz, clar = 0.0, 0.0
            for m in sorted({k for k in (512, 768, 1024, 1400) if k < n} | {n}):
                h2, c2 = mpm(sig[end - m:end])
                if h2 and c2 > clar:
                    hz, clar = h2, c2
        if hz and clar >= ACCEPT:
            if cur["first"] is None and last_est and abs(cents(hz, last_est)) < STABLE_CENTS:
                cur["first"] = (end, hz)
            last_est = hz
            if end - cur["onset"] < int(0.25 * SR):
                cur["track"].append((end, hz))
        else:
            last_est = None
    return events


def report(events, truth=None):
    ms = lambda s: 1000.0 * s / SR
    rows = []
    for k, ev in enumerate(events):
        t = truth[k] if truth and k < len(truth) else None
        first = ev["first"]
        settled = [hz for s, hz in ev["track"] if s - ev["onset"] > 0.06 * SR]
        settled_hz = float(np.median(settled)) if settled else 0.0
        line = {
            "name": t[2] if t else f"#{k+1}",
            "det_ms": ms(ev["onset"] - t[0]) if t else float("nan"),
            "first_ms": ms(first[0] - ev["onset"]) if first else float("nan"),
            "first_c": cents(first[1], t[1]) if (first and t) else float("nan"),
            "settled_c": cents(settled_hz, t[1]) if (settled_hz and t) else float("nan"),
            "hz": first[1] if first else 0.0,
        }
        rows.append(line)
    print(f"{'note':>5} {'onset det':>10} {'onset->pitch':>13} {'first err':>10} {'settled err':>12}")
    for r in rows:
        print(f"{r['name']:>5} {r['det_ms']:>8.1f}ms {r['first_ms']:>11.1f}ms "
              f"{r['first_c']:>8.1f}c {r['settled_c']:>10.1f}c   ({r['hz']:.1f} Hz)")
    if truth and len(events) != len(truth):
        print(f"!! {len(events)} onsets detected for {len(truth)} notes")
    return rows


def load_wav(path: str, channel: int | None = None) -> np.ndarray:
    """Integer PCM WAV (16/24/32-bit) -> float -1..1. Picks the louder channel unless given."""
    global SR
    with wave.open(path) as w:
        SR = w.getframerate()
        ch, width = w.getnchannels(), w.getsampwidth()
        raw = w.readframes(w.getnframes())
    if width == 3:
        b = np.frombuffer(raw, np.uint8).reshape(-1, 3)
        i = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8)
             | (b[:, 2].astype(np.int32) << 16))
        a = np.where(i >= 1 << 23, i - (1 << 24), i).astype(np.float64) / float(1 << 23)
    else:
        dtype = {2: np.int16, 4: np.int32}[width]
        a = np.frombuffer(raw, dtype).astype(np.float64) / float(np.iinfo(dtype).max)
    a = a.reshape(-1, ch)
    if channel is None:
        channel = int(np.argmax(np.sqrt(np.mean(a * a, axis=0))))
    return a[:, channel]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("wav", nargs="?")
    ap.add_argument("--notes", help="comma-separated notes played, in order (for a WAV)")
    args = ap.parse_args()
    if args.wav:
        sig = load_wav(args.wav)
        events = run(sig)
        truth = None
        if args.notes:
            # ground truth onset unknown in a recording: use the detected onset (det = 0)
            names = args.notes.split(",")
            truth = [(ev["onset"], note_hz(n), n) for ev, n in zip(events, names)]
        report(events, truth)
        return
    notes = ["E2", "A2", "D3", "G3", "B3", "E4", "A4", "E5", "B5", "F2", "C3", "F#4"]
    sig, truth = synth_take(notes)
    report(run(sig), truth)


if __name__ == "__main__":
    main()
