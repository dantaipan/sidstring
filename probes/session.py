#!/usr/bin/env python3
"""Record a live SIDstring session, dry and wet, then report how the C64 followed the guitar.

The recorder only listens: it opens the audio interface's inputs next to SIDstring (macOS lets
two programs share an input) and never talks to the C64U.
  - dry: the guitar on input 1, as SIDstring hears it;
  - wet: the C64U's analog out on input 2.
Both come off one converter clock, so their timing lines up to the sample.

  .venv/bin/python probes/session.py check                # 8 s: are both inputs getting signal?
  .venv/bin/python probes/session.py record [--seconds 180]   # Ctrl-C (or the time) ends it
  .venv/bin/python probes/session.py analyse captures/sessions/<name>.wav [--sens high] [--hum 60]
                                                        [--set voices=Octaves ...]
  .venv/bin/python probes/session.py selftest             # the analysis on made-up audio with known answers

The analysis runs the dry guitar through SIDstring's own tracker (build/release/dsp/
sstr-track-report, the settings SIDstring last saved, or --sens/--hum), finds each note the C64
played on the wet input, and matches them: pick -> C64 latency, missing and extra notes, the
note the SID played against the guitar's, note lengths, how picking strength sets the C64's
level, and the guitar input's noise and hum.
"""
from __future__ import annotations

import argparse
import json
import re
import signal
import struct
import subprocess
import sys
import tempfile
import time
from datetime import datetime
from pathlib import Path

import numpy as np
from scipy import ndimage
from scipy import signal as sps
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parent.parent
SR = 48000
DEVICE = "Scarlett 2i2 4th Gen"
SESSIONS = ROOT / "captures" / "sessions"
REPORT_TOOL = ROOT / "build" / "release" / "dsp" / "sstr-track-report"
if sys.platform == "win32":   # %APPDATA%\SIDstring\SIDstring.settings
    import os
    SETTINGS = Path(os.environ.get("APPDATA", Path.home())) / "SIDstring" / "SIDstring.settings"
else:
    SETTINGS = Path.home() / "Library" / "Application Support" / "SIDstring.settings"

N_FFT, HOP = 1024, 48         # onset analysis: 21 ms frames every 1 ms
FLUX_WIDEN = 3                # each bin's past includes its neighbours (so a bend isn't a new note)
FLUX_LAG, FLUX_PAST = 8, 49   # flux against the loudest of 49 ms of frames ending 8 ms back
LATE_S = 0.040                # a C64 note this long after the pick is late
MATCH_S = 0.150               # a C64 note further than this after a pick isn't that pick's


def db(v: float) -> float:
    return 20 * np.log10(max(float(v), 1e-10))


# ---------------------------------------------------------------- SIDstring's saved settings

SOUNDS = ["Square Lead", "Fuzz Saw", "Thin Pulse", "Flute", "Synth Bass", "Pluck", "Organ"]
CHOICES = {"input": ["Auto", "Input 1", "Input 2"], "voices": ["Mono", "Octaves", "Fifths", "Unison"],
           "playon": ["SID 1", "SID 2", "Both"],
           "sensitivity": ["Low", "Normal", "High"], "hum": ["Off", "50 Hz", "60 Hz"],
           "c64audio": ["Mono", "Stereo"], "fade": ["Sound", "With the string"], "sound": SOUNDS}
DEFAULTS = {"sound": 0, "voices": 0, "octave": 0, "dynamics": 60, "sensitivity": 1, "hum": 0,
            "input": 0, "dry": 100, "synth": 1, "c64audio": 0, "fade": 0, "playon": 0}
JUCE_B64 = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"


def app_settings() -> dict | None:
    """The parameters SIDstring saved last (the standalone app saves them when it quits)."""
    try:
        text = SETTINGS.read_text()
    except OSError:
        return None
    m = re.search(r'name="filterState" val="([^"]+)"', text)
    if not m:
        return None
    size, enc = m.group(1).split(".", 1)
    n = pos = 0
    for c in enc:   # JUCE's MemoryBlock base64: 6 bits a character, least significant first
        n |= JUCE_B64.index(c) << pos
        pos += 6
    b = n.to_bytes((pos + 7) // 8, "little")[:int(size)]
    magic, length = struct.unpack("<II", b[:8])
    if magic != 0x21324356:
        return None
    xml = b[8:8 + length].decode("utf-8", "replace")
    raw = dict(DEFAULTS)
    for pid, val in re.findall(r'<PARAM id="(\w+)"(?: value="([^"]*)")?', xml):
        if val:   # no value: the parameter is at its default
            raw[pid] = float(val)
    out = {}
    for k, v in raw.items():
        v = int(round(v))
        out[k] = CHOICES[k][v] if k in CHOICES and 0 <= v < len(CHOICES[k]) else v
    out["synth"] = "On" if raw["synth"] else "Off"
    out["saved"] = datetime.fromtimestamp(SETTINGS.stat().st_mtime).isoformat(timespec="seconds")
    return out


def app_started() -> datetime | None:
    """When the running SIDstring app started (None: not running)."""
    try:
        out = subprocess.run(["ps", "-axo", "lstart=,command="], capture_output=True, text=True).stdout
    except OSError:
        return None
    for line in out.splitlines():
        if "SIDstring.app/Contents/MacOS/" in line:
            try:
                return datetime.strptime(" ".join(line.split()[:5]), "%a %b %d %H:%M:%S %Y")
            except ValueError:
                return None
    return None


def settings_note(settings: dict) -> str:
    """How far to trust the saved settings: SIDstring saves them only when it quits."""
    if settings.get("corrected"):
        return ", ".join(settings["corrected"]) + " as you told me, the rest as last saved"
    if settings.get("app_started"):
        return (f"OUT OF DATE? saved {settings['saved'][11:16]} when SIDstring last quit, but it has been running "
                f"since {settings['app_started'][11:16]}: changes made since then are not in them")
    return "as last saved"


def apply_overrides(settings: dict | None, sets: list[str]) -> dict | None:
    """--set voices=Octaves ...: what was really used, when the saved settings are out of date."""
    if not sets:
        return settings
    settings = dict(settings or {})
    done = list(settings.get("corrected", []))
    for item in sets:
        key, _, val = item.partition("=")
        if key not in DEFAULTS or not val:
            raise SystemExit(f"--set wants one of {', '.join(DEFAULTS)} as key=value, got {item!r}")
        if key in CHOICES:
            match = [c for c in CHOICES[key] if c.lower().replace(" ", "") == val.lower().replace(" ", "")]
            if not match:
                raise SystemExit(f"{key} is one of: {', '.join(CHOICES[key])}")
            val = match[0]
        elif key == "synth":
            val = "On" if val.lower() in ("on", "1", "yes") else "Off"
        else:
            val = int(val)
        settings[key] = val
        if key not in done:
            done.append(key)
    settings["corrected"] = done
    return settings


# ---------------------------------------------------------------- recording

def record(args) -> Path | None:
    import sounddevice as sd
    if str(args.device).isdigit():   # a device number, as sounddevice lists them
        args.device = int(args.device)
    from monitor_probe import InputRecorder

    class Recorder(InputRecorder):
        def __init__(self, device: str, channels: int):
            self.blocks = []
            self.dropped = 0
            self.overflows = 0
            # big blocks: this only listens, so it shouldn't ask the interface for tight timing
            self.stream = sd.InputStream(device=device, channels=channels, samplerate=SR, blocksize=512,
                                         dtype="float32", latency="high", callback=self._cb)

        def _cb(self, data, frames, t, status):
            if status.input_overflow:
                self.overflows += 1
            super()._cb(data, frames, t, status)

    nin = sd.query_devices(args.device)["max_input_channels"]
    di, wi = args.dry - 1, args.wet - 1
    if max(di, wi) >= nin:
        raise SystemExit(f"{args.device} has {nin} inputs")
    settings = app_settings()
    started = app_started()
    if settings and started and started.isoformat(timespec="seconds") > settings["saved"]:
        settings["app_started"] = started.isoformat(timespec="seconds")
    stop = {"now": False}
    signal.signal(signal.SIGINT, lambda *_: stop.update(now=True))
    signal.signal(signal.SIGTERM, lambda *_: stop.update(now=True))

    seconds = args.seconds
    print(f"Recording {args.device}: guitar on input {args.dry}, C64U on input {args.wet}. "
          + ("Play now." if args.check else f"Up to {seconds:.0f} s; Ctrl-C ends it."), flush=True)
    with Recorder(args.device, nin) as rec:
        start, shown = time.monotonic(), 0
        stop_file = Path(args.stop_file) if getattr(args, "stop_file", None) else None
        while not stop["now"] and time.monotonic() - start < seconds:
            time.sleep(0.25)
            if stop_file and stop_file.exists():   # for a remote shell that can't send Ctrl-C
                break
            if time.monotonic() - start >= (5 if not args.check else 2) * (shown + 1):
                blocks = rec.blocks[-int(SR * 2 / 512):]
                if blocks:
                    x = np.concatenate([b for _, b in blocks])
                    t = int(time.monotonic() - start)
                    print(f"  {t // 60}:{t % 60:02d}  guitar peak {db(np.abs(x[:, di]).max()):6.1f} dBFS   "
                          f"C64 peak {db(np.abs(x[:, wi]).max()):6.1f} dBFS", flush=True)
                shown += 1
    _, x = rec.signal()
    dry, wet = x[:, di].astype(np.float32), x[:, wi].astype(np.float32)
    secs = len(dry) / SR
    print(f"{secs:.1f} s recorded; {rec.dropped} samples the input dropped (filled with silence), "
          f"{rec.overflows} overflows")
    for name, s in (("guitar", dry), ("C64", wet)):
        clipped = int(np.sum(np.abs(s) > 0.99))
        print(f"  {name:6s} peak {db(np.abs(s).max()):6.1f} dBFS, noise {noise_db(s):6.1f} dBFS"
              + (f", {clipped} samples clipped: turn its gain down" if clipped else ""))
    if db(np.abs(wet).max()) < -60:
        print("  The C64 input got next to nothing: is the C64U's analog out plugged into input "
              f"{args.wet}, with its gain up, and is SIDstring playing the C64?")
    if db(np.abs(dry).max()) < -50:
        print(f"  The guitar input got next to nothing: is the guitar on input {args.dry}?")
    if args.check:
        return None

    SESSIONS.mkdir(parents=True, exist_ok=True)
    out = Path(args.out) if args.out else SESSIONS / f"session-{datetime.now():%Y%m%d-%H%M%S}.wav"
    wavfile.write(out, SR, np.stack([dry, wet], axis=1))
    meta = {"recorded": datetime.now().isoformat(timespec="seconds"), "seconds": secs, "device": args.device,
            "dry_input": args.dry, "wet_input": args.wet, "dropped_samples": rec.dropped,
            "overflows": rec.overflows, "settings": settings}
    out.with_suffix(".json").write_text(json.dumps(meta, indent=2))
    print(f"Saved {out} (channel 1 guitar, channel 2 C64)")
    if settings:
        print(f"SIDstring's settings, {settings_note(settings)}: "
              + ", ".join(f"{k} {settings[k]}" for k in ("sound", "voices", "playon", "octave", "dynamics", "sensitivity", "hum", "fade")))
        if settings.get("app_started"):
            print("  Say what you played with, or analyse with --set, e.g. --set voices=Octaves")
    return out


# ---------------------------------------------------------------- analysis: building blocks

def frame_rms(x: np.ndarray, n: int) -> np.ndarray:
    m = len(x) // n
    return np.sqrt(np.mean(x[:m * n].astype(np.float64).reshape(m, n) ** 2, axis=1) + 1e-20)


def noise_db(x: np.ndarray) -> float:
    """The quiet between notes: the 5th percentile of 50 ms RMS."""
    r = frame_rms(x, SR // 20)
    return db(np.percentile(r, 5)) if len(r) else -200.0


def flux_and_energy(x: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Spectral flux for note starts, and band energy; frame i starts at i*HOP.

    Each frame's log magnitudes (60 Hz-8 kHz) are compared with the loudest each bin (or its
    neighbours) has been over the FLUX_PAST frames ending FLUX_LAG back, and only rises count. A
    new note often takes over from the last at the same level, so it shows as new partials, not
    more energy; the lag catches the whole change in one step. Taking the loudest of the recent
    past means a steady note's partials, which pulse as they drift across the coarse bins, never
    count as new."""
    win = np.hanning(N_FFT).astype(np.float32)
    if len(x) < N_FFT + HOP * (FLUX_LAG + FLUX_PAST):
        return np.zeros(1), np.zeros(1)
    view = np.lib.stride_tricks.sliding_window_view(x.astype(np.float32), N_FFT)[::HOP]
    lo, hi = max(1, int(60 * N_FFT / SR)), int(8000 * N_FFT / SR)
    sigma = max(10 ** (noise_db(x) / 20), 10 ** (-90 / 20))
    ref = 2 * sigma * np.sqrt(0.375 * N_FFT)   # about the noise floor's magnitude in one bin
    L = np.empty((len(view), hi - lo), dtype=np.float32)
    energy = np.empty(len(view))
    for i0 in range(0, len(view), 8192):
        mag = np.abs(np.fft.rfft(view[i0:i0 + 8192] * win, axis=1))[:, lo:hi]
        energy[i0:i0 + len(mag)] = np.sum(mag.astype(np.float64) ** 2, axis=1)
        L[i0:i0 + len(mag)] = np.log1p(mag / ref)
    past = ndimage.maximum_filter1d(L, size=FLUX_WIDEN, axis=1) if FLUX_WIDEN > 1 else L
    past = ndimage.maximum_filter1d(past, size=FLUX_PAST, axis=0, origin=(FLUX_PAST - 1) // 2)   # frames i-PAST+1..i
    flux = np.zeros(len(L))
    d = L[FLUX_LAG:] - past[:-FLUX_LAG]
    np.maximum(d, 0, out=d)
    flux[FLUX_LAG:] = d.sum(axis=1)
    return flux, energy


def first_above_noise(x: np.ndarray, start: int, search: int) -> int | None:
    """First sample after start where the signal leaves the 20 ms of noise before it."""
    pre = x[max(0, start - 960):start]
    if len(pre) < 100 or start + search > len(x):
        return None
    seg = np.abs(x[start:start + search] - float(np.mean(pre)))
    spread = 1.4826 * float(np.median(np.abs(pre - np.median(pre))))   # a click in it doesn't raise this
    thr = max(6 * spread, 0.02 * float(np.max(seg)), 2e-4)
    hits = np.nonzero(seg > thr)[0]
    return start + int(hits[0]) if len(hits) else None


# The flux's rising edge (where it passes EDGE_FRAC of its peak) comes this long after the note
# really starts, calibrated by `selftest` on made-up audio: a pick, and a SID note taking over
# from others (its 2 ms attack, and its partials partly under the notes still sounding).
# A note from silence is timed by its samples instead, as the latency probes do.
EDGE_FRAC = 0.05
GUITAR_BIAS_S, SID_BIAS_S = 0.0027, 0.0057


def find_onsets(x: np.ndarray, min_rise_db: float | None, bias_s: float,
                min_gap_s: float = 0.03) -> list[tuple[float, float]]:
    """Note starts: peaks of the spectral flux (where the band energy also rises by min_rise_db,
    unless None). (time s, rise dB)."""
    flux, energy = flux_and_energy(x)
    med = ndimage.median_filter(flux, size=151, mode="nearest")
    resid = flux - med
    mad = 1.4826 * float(np.median(np.abs(resid - np.median(resid))))
    height = max(8 * mad, 0.04 * float(np.percentile(flux, 99.9)), 1e-3)
    peaks, _ = sps.find_peaks(resid, height=height, distance=int(min_gap_s * SR / HOP))
    out = []
    for p in peaks:
        before = energy[max(0, p - 30):max(1, p - 12)].mean()
        after = energy[p + 2:p + 20].mean() if p + 20 < len(energy) else energy[p:].mean()
        rise = 10 * np.log10((after + 1e-20) / (before + 1e-20))
        if min_rise_db is not None and rise < min_rise_db:
            continue
        thr = med[p] + EDGE_FRAC * resid[p]
        j = p
        while j > 0 and flux[j - 1] > thr and p - j < 15:
            j -= 1
        t = (j * HOP + N_FFT) / SR - bias_s
        if rise >= 15:   # from near silence: the samples say exactly where
            s = first_above_noise(x, max(0, int((t - 0.012) * SR)), int(0.03 * SR))
            if s is not None:
                t = s / SR
        out.append((t, float(rise)))
    return out


def yin_pitch(x: np.ndarray, fmin: float = 25.0, fmax: float = 2500.0) -> float:
    """YIN pitch of a short stretch (Hz, 0: none)."""
    x = x.astype(np.float64) - float(np.mean(x))
    w = len(x) // 2
    tmax = min(int(SR / fmin), w - 1)
    tmin = max(2, int(SR / fmax))
    if tmax <= tmin + 2:
        return 0.0
    # d(tau) = sum_j (x_j - x_{j+tau})^2 over j < w, by FFT
    nfft = 1 << int(np.ceil(np.log2(len(x) + w)))
    X = np.fft.rfft(x, nfft)
    corr = np.fft.irfft(X * np.conj(np.fft.rfft(x[:w], nfft)), nfft)[:tmax + 1]
    c2 = np.concatenate([[0.0], np.cumsum(x ** 2)])
    e0 = c2[w]
    taus = np.arange(tmax + 1)
    e_tau = c2[taus + w] - c2[taus]
    d = e0 + e_tau - 2 * corr
    d[0] = 0
    cm = np.ones_like(d)
    cs = np.cumsum(d[1:])
    cm[1:] = d[1:] * np.arange(1, tmax + 1) / np.maximum(cs, 1e-20)
    tau = None
    for t in range(tmin, tmax):
        if cm[t] < 0.15:
            while t + 1 < tmax and cm[t + 1] < cm[t]:
                t += 1
            tau = t
            break
    if tau is None:
        t = tmin + int(np.argmin(cm[tmin:tmax]))
        if cm[t] > 0.35:
            return 0.0
        tau = t
    if 1 <= tau < tmax:
        a, b, c = cm[tau - 1], cm[tau], cm[tau + 1]
        den = a - 2 * b + c
        frac = 0.5 * (a - c) / den if den > 0 else 0.0
    else:
        frac = 0.0
    return SR / (tau + frac)


def rms_db(x: np.ndarray, t0: float, t1: float) -> float:
    seg = x[max(0, int(t0 * SR)):max(0, int(t1 * SR))].astype(np.float64)
    return db(float(np.sqrt(np.mean(seg ** 2)))) if len(seg) else -200.0


def decay_rate(x: np.ndarray, t0: float, t1: float) -> float:
    """dB per second from the 30 ms after t0 to the 30 ms before t1 (negative: fading)."""
    return (rms_db(x, t1 - 0.03, t1) - rms_db(x, t0, t0 + 0.03)) / max(t1 - t0 - 0.03, 1e-3)


def new_note_pitch(x: np.ndarray, t: float, until: float, expect_hz: float = 0.0) -> float:
    """The pitch of a note starting at t (Hz, 0: none), heard over the notes still sounding: the
    spectrum gained between 45 ms before and 15-60 ms after, scored by harmonic sums. A note that
    adds nothing new (the same note again) is the plain pitch after. The expected note (within a
    semitone) wins if it scores at least 3/4 of the best: harmonic sums often favour an octave or
    a twelfth of the real note a little."""
    a = int(t * SR)
    n = min(int(0.045 * SR), int((until - t - 0.02) * SR))
    if n < int(0.02 * SR) or a - int(0.05 * SR) < 0:
        return 0.0
    pre = x[a - int(0.005 * SR) - n:a - int(0.005 * SR)].astype(np.float64)
    post = x[a + int(0.015 * SR):a + int(0.015 * SR) + n].astype(np.float64)
    if len(post) < n:
        return 0.0
    win = np.hanning(n)
    nfft = 16384
    P = np.abs(np.fft.rfft(post * win, nfft))
    gain = np.maximum(P - np.abs(np.fft.rfft(pre * win, nfft)), 0.0)
    if np.sum(gain ** 2) < 0.1 * np.sum(P ** 2):
        return yin_pitch(post)
    peak = ndimage.maximum_filter1d(gain, size=3)   # a partial's peak, a bin either side
    ms = np.arange(24.0, 100.0, 0.1)
    scores = np.empty(len(ms))
    for j, m in enumerate(ms):
        f = 440 * 2 ** ((m - 69) / 12)
        h = np.arange(1, 13)
        h = h[h * f < 8000]
        scores[j] = float(np.sum(peak[np.round(h * f * nfft / SR).astype(int)] / h ** 0.6))
    best = int(np.argmax(scores))
    if expect_hz > 0:
        near = np.nonzero(np.abs(ms - midi(expect_hz)) <= 1.0)[0]
        if len(near):
            j = near[int(np.argmax(scores[near]))]
            if scores[j] >= 0.75 * scores[best]:
                best = j
    return float(440 * 2 ** ((ms[best] - 69) / 12))


def midi(hz: float) -> float:
    return 69 + 12 * np.log2(hz / 440.0) if hz > 0 else float("nan")


NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def name(m: float) -> str:
    if not np.isfinite(m):
        return "-"
    k = int(round(m))
    return f"{NAMES[k % 12]}{k // 12 - 1}"


def track(dry: np.ndarray, sens: str, hum: str) -> list[dict]:
    """SIDstring's own tracker on the dry guitar: every onset it finds."""
    if not REPORT_TOOL.exists():
        raise SystemExit(f"Build the tracker report first: cmake --build --preset release ({REPORT_TOOL} is missing)")
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "dry.wav"
        wavfile.write(p, SR, dry.astype(np.float32))
        out = subprocess.run([str(REPORT_TOOL), str(p), sens, hum, "--csv"], capture_output=True, text=True, check=True).stdout
    rows = []
    for line in out.splitlines()[1:]:
        onset, first, first_hz, settled_hz, ended = (float(v) for v in line.split(","))
        rows.append({"onset": onset, "first": first, "first_hz": first_hz, "settled_hz": settled_hz, "ended": ended})
    return rows


# ---------------------------------------------------------------- analysis

def analyse(dry: np.ndarray, wet: np.ndarray, sens: str, hum: str, octave: int = 0) -> dict:
    notes = track(dry, sens, hum)
    dry_on = find_onsets(dry, None, GUITAR_BIAS_S)
    wet_on = find_onsets(wet, None, SID_BIAS_S)
    wet_t = np.array([t for t, _ in wet_on])
    picks = []
    used = set()
    pitched = [n for n in notes if n["first"] >= 0]
    for i, n in enumerate(pitched):
        # the pick itself: the dry onset just before (or at) the tracker's, which reports the end of its hop
        cands = [t for t, _ in dry_on if n["onset"] - 0.03 <= t <= n["onset"] + 0.005]
        pick = max(cands) if cands else n["onset"] - 0.005
        nxt_pick = pitched[i + 1]["onset"] - 0.03 if i + 1 < len(pitched) else len(dry) / SR
        row = {"pick": pick, "tracker_onset": n["onset"], "recognise": n["first"], "guitar_hz": n["first_hz"],
               "settled_hz": n["settled_hz"], "dry_end": n["ended"]}
        k = np.searchsorted(wet_t, pick + 0.002)
        while k < len(wet_t) and k in used:
            k += 1
        if k < len(wet_t) and wet_t[k] - pick <= MATCH_S and wet_t[k] < nxt_pick + MATCH_S:
            used.add(k)
            w = wet_t[k]
            row["c64"] = w
            row["latency"] = w - pick
            nxt_w = wet_t[k + 1] if k + 1 < len(wet_t) else len(wet) / SR
            row["c64_hz"] = new_note_pitch(wet, w, nxt_w, n["first_hz"] * 2 ** (octave / 12))
            row["c64_db"] = rms_db(wet, w + 0.01, w + 0.04)
        row["pick_db"] = db(float(np.abs(dry[int(pick * SR):int((pick + 0.03) * SR)]).max(initial=0)))
        # how fast each fades over the same stretch: from 30 ms after the pick to the next pick,
        # the tracker's note end or 0.8 s, whichever comes first
        end = min(pitched[i + 1]["onset"] - 0.01 if i + 1 < len(pitched) else len(dry) / SR,
                  n["ended"] if n["ended"] > 0 else 1e9, pick + 0.8)
        row["span"] = end - pick
        if end - pick >= 0.15:
            row["gtr_decay"] = decay_rate(dry, pick + 0.03, end)
            if "c64" in row:
                row["c64_decay"] = decay_rate(wet, pick + 0.03 + row["latency"], end + row["latency"])
        picks.append(row)

    extras = []   # (time, what it probably is)
    for k, (t, r) in enumerate(wet_on):
        if k in used:
            continue
        a, b = int(t * SR), len(wet)
        before = yin_pitch(wet[max(0, a - int(0.045 * SR)):a - int(0.005 * SR)])
        after = yin_pitch(wet[a + int(0.02 * SR):min(b, a + int(0.065 * SR))])
        if before > 0 and after > 0 and abs(midi(after) - midi(before)) < 2.6:
            extras.append((t, f"probably a bend, {name(midi(before))}->{name(midi(after))}"))
        else:
            extras.append((t, name(midi(after)) if after > 0 else "no pitch"))
    no_pitch = [n["onset"] for n in notes if n["first"] < 0]
    onsets = np.array([n["onset"] for n in notes])
    unheard = [t for t, r in dry_on if r >= 6 and (len(onsets) == 0 or np.min(np.abs(onsets - t)) > 0.08)]
    return {"picks": picks, "extras": extras, "no_pitch": no_pitch, "unheard": unheard, "octave": octave,
            "dry_noise_db": noise_db(dry), "wet_noise_db": noise_db(wet), "hum": hum_share(dry),
            "dry_peak_db": db(np.abs(dry).max()), "wet_peak_db": db(np.abs(wet).max()),
            "dry_clipped": int(np.sum(np.abs(dry) > 0.99)), "wet_clipped": int(np.sum(np.abs(wet) > 0.99)),
            "seconds": len(dry) / SR}


def hum_share(x: np.ndarray) -> dict:
    """How much of the guitar input's quiet (its quietest 2 s) is mains hum at 50 or 60 Hz."""
    r = frame_rms(x, SR // 10)
    if len(r) < 20:
        return {}
    quiet = np.argsort(r)[:20]
    seg = np.concatenate([x[i * SR // 10:(i + 1) * SR // 10] for i in sorted(quiet)]).astype(np.float64)
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
    f = np.fft.rfftfreq(len(seg), 1 / SR)
    band = (f >= 40) & (f <= 2000)
    total = spec[band].sum() + 1e-30
    masks = {}
    for mains in (50, 60):
        m = np.zeros_like(f, dtype=bool)
        for h in range(1, int(2000 / mains) + 1):
            m |= np.abs(f - h * mains) < 2.0
        masks[mains] = m
    # the harmonics both share (every 300 Hz) count for neither
    return {f"{mains} Hz": float(spec[masks[mains] & ~masks[110 - mains] & band].sum() / total) for mains in (50, 60)}


def summarise(res: dict, settings: dict | None) -> str:
    L = []
    picks = res["picks"]
    played = [p for p in picks if "c64" in p]
    lat = np.array([p["latency"] for p in played]) * 1000
    if settings:
        L.append(f"SIDstring settings ({settings_note(settings)}): " + ", ".join(
            f"{k} {settings.get(k)}" for k in ("sound", "voices", "playon", "octave", "dynamics", "sensitivity", "hum", "fade", "input")))
    L.append(f"{res['seconds']:.0f} s. Guitar peak {res['dry_peak_db']:.1f} dBFS, noise {res['dry_noise_db']:.1f}; "
             f"C64 peak {res['wet_peak_db']:.1f} dBFS, noise {res['wet_noise_db']:.1f}"
             + (f"; CLIPPED guitar {res['dry_clipped']}" if res["dry_clipped"] else "")
             + (f"; CLIPPED C64 {res['wet_clipped']}" if res["wet_clipped"] else ""))
    if res["hum"]:
        L.append("Guitar input's quiet: " + ", ".join(f"{k} hum {100 * v:.0f}%" for k, v in res["hum"].items()))
    L.append("")
    L.append(f"Picks with a pitch: {len(picks)}   C64 played: {len(played)}   missing: {len(picks) - len(played)}   "
             f"extra C64 notes: {len(res['extras'])}   onsets with no pitch: {len(res['no_pitch'])}   "
             f"possible picks the tracker didn't hear: {len(res['unheard'])}")
    if len(lat):
        L.append(f"Pick -> C64: median {np.median(lat):.1f} ms, 90% {np.percentile(lat, 90):.1f}, max {lat.max():.1f}; "
                 f"late (> {LATE_S * 1000:.0f} ms): {int(np.sum(lat > LATE_S * 1000))}")
        for lo, hi, label in ((0, 110, "low (E2-A2)"), (110, 250, "middle"), (250, 5000, "high (B3 up)")):
            g = np.array([p["latency"] for p in played if lo <= p["guitar_hz"] < hi]) * 1000
            if len(g):
                L.append(f"    {label:13s} {len(g):3d} notes, median {np.median(g):5.1f} ms, 90% {np.percentile(g, 90):5.1f}")
    # the note the SID played against the guitar's
    offs = np.array([midi(p["c64_hz"]) - midi(p["guitar_hz"]) for p in played if p.get("c64_hz", 0) > 0])
    if len(offs):
        rounded = np.round(offs).astype(int)
        vals, counts = np.unique(rounded, return_counts=True)
        usual = int(vals[np.argmax(counts)])
        L.append("SID note - guitar note (semitones): " + ", ".join(f"{v:+d}: {c}" for v, c in zip(vals, counts))
                 + f"   (usual {usual:+d}; Octave setting {res['octave']:+d})")
        cents = (offs - usual) * 100
        ok = np.abs(cents) < 50
        if ok.any():
            L.append(f"In tune: |SID - guitar| median {np.median(np.abs(cents[ok])):.0f} cents (notes within 50 c)")
    dec = np.array([(p["gtr_decay"], p["c64_decay"]) for p in played if "c64_decay" in p])
    if len(dec):
        L.append(f"Fading (dB/s over the same stretch of each note, {len(dec)} notes of 150 ms or more): "
                 f"guitar median {np.median(dec[:, 0]):.0f}, C64 median {np.median(dec[:, 1]):.0f}; "
                 f"C64 - guitar median {np.median(dec[:, 1] - dec[:, 0]):+.0f} (negative: the C64 fades faster)")
    dyn = np.array([(p["pick_db"], p["c64_db"]) for p in played if "c64_db" in p and p["pick_db"] > -80])
    if len(dyn) > 5 and np.std(dyn[:, 0]) > 0.5:
        slope, _ = np.polyfit(dyn[:, 0], dyn[:, 1], 1)
        r = float(np.corrcoef(dyn[:, 0], dyn[:, 1])[0, 1])
        L.append(f"Dynamics: picks span {np.percentile(dyn[:, 0], 5):.0f} to {np.percentile(dyn[:, 0], 95):.0f} dBFS; "
                 f"the C64 spans {np.percentile(dyn[:, 1], 5):.0f} to {np.percentile(dyn[:, 1], 95):.0f} dBFS; "
                 f"{slope:.2f} dB per dB of picking (r {r:.2f})")
    L.append("")
    L.append(f"{'pick s':>8} {'->C64':>7} {'recog':>6} {'guitar':>7} {'SID':>7} {'off':>5} {'span':>5} "
             f"{'gtr dB/s':>8} {'C64 dB/s':>8} {'pick dB':>7} {'C64 dB':>7}  note")
    usual = int(np.round(np.median(offs))) if len(offs) else 0
    for p in picks:
        flag = []
        if "c64" not in p:
            flag.append("NO C64 NOTE")
        else:
            if p["latency"] > LATE_S:
                flag.append("late")
            if p.get("c64_hz", 0) > 0:
                off = midi(p["c64_hz"]) - midi(p["guitar_hz"])
                if abs(off - usual) > 0.5:
                    flag.append(f"SID played {name(midi(p['c64_hz']))}")
        off_s = f"{midi(p['c64_hz']) - midi(p['guitar_hz']):+5.1f}" if p.get("c64_hz", 0) > 0 else "    -"
        L.append(f"{p['pick']:8.2f} "
                 + (f"{p['latency'] * 1000:5.1f}ms" if "c64" in p else "      -") + " "
                 + f"{p['recognise'] * 1000:4.0f}ms {name(midi(p['guitar_hz'])):>7} "
                 + f"{name(midi(p.get('c64_hz', 0))):>7} {off_s} {p['span']:5.2f} "
                 + (f"{p['gtr_decay']:8.0f} " if "gtr_decay" in p else "       - ")
                 + (f"{p['c64_decay']:8.0f}" if "c64_decay" in p else "       -") + " "
                 + f"{p['pick_db']:7.1f} " + (f"{p['c64_db']:7.1f}" if "c64_db" in p else "      -")
                 + ("  " + ", ".join(flag) if flag else ""))
    if res["extras"]:
        L.append("")
        L.append("C64 notes with no pick before them (s): "
                 + ", ".join(f"{t:.2f} ({what})" for t, what in res["extras"]))
    if res["no_pitch"]:
        L.append("Onsets the tracker found no pitch for (s): " + ", ".join(f"{t:.2f}" for t in res["no_pitch"]))
    if res["unheard"]:
        L.append("Possible picks the tracker didn't hear (s): " + ", ".join(f"{t:.2f}" for t in res["unheard"]))
    return "\n".join(L)


def run_analysis(args):
    path = Path(args.wav)
    sr, x = wavfile.read(path)
    if sr != SR or x.ndim != 2:
        raise SystemExit("expected a 48 kHz stereo session file (channel 1 guitar, channel 2 C64)")
    meta_path = path.with_suffix(".json")
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else None
    settings = meta.get("settings") if meta else app_settings()
    settings = apply_overrides(settings, args.set)
    if meta is not None and args.set:   # keep the correction with the session
        meta["settings"] = settings
        meta_path.write_text(json.dumps(meta, indent=2))
    sens = (args.sens or (settings or {}).get("sensitivity", "Normal")).lower()
    hum = args.hum or {"Off": "off", "50 Hz": "50", "60 Hz": "60"}.get((settings or {}).get("hum", "Off"), "off")
    octave = int((settings or {}).get("octave", 0))
    res = analyse(x[:, 0], x[:, 1], sens, hum, octave)
    text = f"Tracker run with sensitivity {sens}, hum filter {hum}\n" + summarise(res, settings)
    print(text)
    path.with_suffix(".report.txt").write_text(text + "\n")
    print(f"\n(also in {path.with_suffix('.report.txt')})")


# ---------------------------------------------------------------- self-test on made-up audio

def make_session():
    """A made-up session with known answers: plucks on the dry side, SID-like pulse notes on the
    wet side after a known delay, two picks the C64 skips, a late note, a wrong note and an
    extra note. Some notes bend a tone up, some have vibrato, on both sides."""
    rng = np.random.default_rng(7)

    def bend(i: int, tt: np.ndarray) -> np.ndarray:
        """Semitones over time for pick i's note."""
        if i % 7 == 3:   # a bend up a whole tone, 100-250 ms in
            return 2.0 * np.clip((tt - 0.10) / 0.15, 0.0, 1.0)
        if i % 7 == 5:   # vibrato, 0.3 semitone at 5.5 Hz, from 150 ms
            return 0.3 * np.sin(2 * np.pi * 5.5 * np.maximum(tt - 0.15, 0.0)) * (tt > 0.15)
        return np.zeros_like(tt)

    def phase(f0: float, i: int, tt: np.ndarray) -> np.ndarray:
        return 2 * np.pi * np.cumsum(f0 * 2 ** (bend(i, tt) / 12)) / SR

    secs = 40
    n = secs * SR
    t_all = np.arange(n) / SR
    dry = (rng.standard_normal(n) * 10 ** (-72 / 20)).astype(np.float64)
    dry += 10 ** (-62 / 20) * np.sin(2 * np.pi * 60 * t_all)
    wet = (rng.standard_normal(n) * 10 ** (-80 / 20)).astype(np.float64)
    picks, t = [], 1.0
    while t < secs - 1.5:
        note = int(rng.integers(40, 77))
        if picks and len(picks) % 6 == 0:   # every sixth pick repeats the last note
            note = picks[-1][1]
        picks.append((t, note, float(rng.uniform(0.15, 0.4))))
        t += float(rng.uniform(0.18, 0.9))
    skip = {5, 17}
    late = {9: 0.065}
    wrong = {12: 7}
    truth = []
    wet_notes = []
    for i, (t0, note, amp) in enumerate(picks):
        f0 = 440 * 2 ** ((note - 69) / 12)
        end = picks[i + 1][0] if i + 1 < len(picks) else secs - 0.2
        a, b = int(t0 * SR), int(min(end + 0.6, secs) * SR)
        tt = np.arange(b - a) / SR
        s = np.zeros(b - a)
        ph = phase(f0, i, tt)
        for h in range(1, 12):
            if h * f0 < 6000:
                s += np.sin(h * ph + rng.uniform(0, 6.28)) / h ** 1.3 * np.exp(-tt * (1.5 + h * 0.4))
        s *= amp / max(np.abs(s[:2000]).max(), 1e-9)
        click = rng.standard_normal(144) * np.exp(-np.arange(144) / 30.0)   # the pick's own 3 ms click
        s[:144] += amp * 0.5 * np.diff(np.concatenate([[0.0], click]))
        stop = int((end - t0) * SR)   # the next pick damps this string
        s[stop:] *= np.exp(-np.arange(len(s) - stop) / (0.01 * SR))
        dry[a:b] += s
        if i in skip:
            continue
        lat = late.get(i, float(rng.uniform(0.012, 0.022)))
        wet_notes.append((t0 + lat, note + wrong.get(i, 0), end + lat, 0.1 + amp * 0.4, i))
        truth.append((t0, lat, i))
    wet_notes.append((picks[20][0] + 0.35, 60, picks[20][0] + 0.5, 0.3, -1))   # a note nobody picked
    wet_notes.sort()
    # as the voicer does: the last note is released in the same instant the next one starts
    wet_notes = [(w0, note, min(w1, wet_notes[k + 1][0]) if k + 1 < len(wet_notes) else w1, level, i)
                 for k, (w0, note, w1, level, i) in enumerate(wet_notes)]
    for w0, note, w1, level, i in wet_notes:
        f0 = 440 * 2 ** ((note - 69) / 12)
        a, b = int(w0 * SR), int(min(w1 + 1.0, secs) * SR)
        tt = np.arange(b - a) / SR
        s = np.zeros(len(tt))   # a band-limited square, as the analog out gives
        ph = phase(f0, i, tt)
        for h in range(1, 40, 2):
            if h * f0 * (1.13 if i % 7 == 3 else 1.0) < 8000:
                s += np.sin(h * ph) / h
        envl = np.minimum(tt / 0.002, 1.0) * np.where(tt < w1 - w0, 1.0, np.exp(-(tt - (w1 - w0)) / 0.25))
        wet[a:b] += level * s * envl
    return dry.astype(np.float32), wet.astype(np.float32), picks, truth, skip, wet_notes


def selftest(_args):
    """The analysis on make_session(): it has to find every pick within 3 ms, the C64's notes
    (90% within 2.5 ms, all within 5), the skipped picks, the late note, the wrong note and the
    extra note."""
    dry, wet, picks, truth, skip, _ = make_session()
    res = analyse(dry, wet, "normal", "60", 0)
    print(summarise(res, None))
    errs, fails = [], []
    for t0, lat, i in truth:
        p = min(res["picks"], key=lambda p: abs(p["pick"] - t0)) if res["picks"] else None
        if p is None or abs(p["pick"] - t0) > 0.03:
            fails.append(f"pick {i} at {t0:.2f} not found")
            continue
        if "c64" not in p:
            fails.append(f"pick {i} at {t0:.2f}: its C64 note wasn't matched")
            continue
        errs.append((p["c64"] - (t0 + lat)) * 1000)
        errs_pick = (p["pick"] - t0) * 1000
        if abs(errs_pick) > 3:
            fails.append(f"pick {i} at {t0:.2f}: pick time off by {errs_pick:.1f} ms")
    for i in skip:
        p = min(res["picks"], key=lambda p: abs(p["pick"] - picks[i][0]))
        if "c64" in p:
            fails.append(f"pick {i} (skipped by the C64) matched to {p['c64']:.3f}")
    p = min(res["picks"], key=lambda p: abs(p["pick"] - picks[12][0]))
    if p.get("c64_hz", 0) <= 0 or abs(midi(p["c64_hz"]) - midi(p["guitar_hz"]) - 7) > 0.5:
        fails.append("the wrong note (+7) wasn't seen")
    if not any(abs(t - (picks[20][0] + 0.35)) < 0.01 for t, _ in res["extras"]):
        fails.append("the extra C64 note wasn't reported")
    errs = np.array(errs)
    print(f"\nC64 onset error against the truth: median {np.median(errs):+.2f} ms, 90% within "
          f"{np.percentile(np.abs(errs), 90):.2f} ms, worst {np.abs(errs).max():.2f} ms over {len(errs)} notes")
    if np.percentile(np.abs(errs), 90) > 2.5 or np.abs(errs).max() > 5:
        fails.append("C64 onsets off by too much")
    p = min(res["picks"], key=lambda p: abs(p["pick"] - picks[9][0]))
    if "c64" not in p or abs(p["latency"] - 0.065) > 0.005:
        fails.append("the late note (65 ms) wasn't timed")
    print("SELFTEST " + ("PASSED" if not fails else "FAILED:\n  " + "\n  ".join(fails)))
    return 0 if not fails else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for cmd in ("check", "record"):
        p = sub.add_parser(cmd)
        p.add_argument("--device", default=DEVICE)
        p.add_argument("--dry", type=int, default=1, help="the guitar's input (default 1)")
        p.add_argument("--wet", type=int, default=2, help="the C64U analog out's input (default 2)")
        p.add_argument("--seconds", type=float, default=8 if cmd == "check" else 600)
        p.add_argument("--out")
        p.add_argument("--stop-file", help="end the recording when this file appears (instead of Ctrl-C)")
        p.set_defaults(check=cmd == "check")
    p = sub.add_parser("analyse")
    p.add_argument("wav")
    p.add_argument("--sens", choices=["low", "normal", "high"])
    p.add_argument("--hum", choices=["off", "50", "60"])
    p.add_argument("--set", action="append", default=[], metavar="KEY=VALUE",
                   help="a setting SIDstring used but hadn't saved yet, e.g. voices=Octaves (kept in the session's .json)")
    sub.add_parser("selftest")
    args = ap.parse_args()
    if args.cmd in ("check", "record"):
        record(args)
    elif args.cmd == "analyse":
        run_analysis(args)
    else:
        sys.exit(selftest(args))


if __name__ == "__main__":
    main()
