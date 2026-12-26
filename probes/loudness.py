#!/usr/bin/env python3
"""How loud each of SIDstring's sounds is on the C64U, against the others.

Plays the same notes with every sound through the hidden hardware test "fixed notes without the
tracker" (SIDstring itself must be quit: one SIDstring drives a C64U), each note on both SIDs as the
voicer rotates them, with Match the SIDs' volumes. Records the C64U's stream (the test's output) and
its analog out (Scarlett input 2) at the same time, and gives each sound's loudness:

- K-weighted (ITU BS.1770, the LUFS weighting: highs count more, lows less), over each note's first
  300 ms ("pick") and over 300-550 ms ("held"), averaged in dB across the notes;
- plain RMS over the first 300 ms, for comparison.

  .venv/bin/python probes/loudness.py run [--host 192.168.2.64] [--modes 0,2]
  .venv/bin/python probes/loudness.py report captures/loudness/<stamp>
"""
import argparse
import json
import os
import subprocess
import sys
import time
import wave
from datetime import datetime
from pathlib import Path

import numpy as np
from scipy.signal import lfilter

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / "build/release/plugin/sidstring-tests_artefacts/Release/sidstring-tests"
SR = 48000
DEVICE = "Scarlett 2i2 4th Gen"
WET = 2  # the C64U's analog out on the Scarlett
SOUNDS = ["Square Lead", "Fuzz Saw", "Thin Pulse", "Flute", "Synth Bass", "Pluck", "Organ"]
MODES = {0: "Mono", 1: "Octaves", 2: "Fifths", 3: "Unison"}
NOTES = [40, 45, 50, 55, 59, 64, 69]   # E2 A2 D3 G3 B3 E4 A4
HOLD, GAP = 0.6, 0.35


def read_wav(path):
    with wave.open(str(path)) as w:
        n, ch, width = w.getnframes(), w.getnchannels(), w.getsampwidth()
        raw = w.readframes(n)
    if width == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
        v = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
        v = np.where(v >= 1 << 23, v - (1 << 24), v)
        x = v / float(1 << 23)
    elif width == 2:
        x = np.frombuffer(raw, dtype=np.int16) / 32768.0
    else:
        x = np.frombuffer(raw, dtype=np.int32) / float(1 << 31)
    return x.reshape(-1, ch)[:, 0]


def write_wav(path, x):
    y = (np.clip(x, -1, 1) * 32767).astype(np.int16)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(y.tobytes())


def kweight(x):
    # BS.1770 at 48 kHz: the head's high shelf, then the RLB high-pass
    x = lfilter([1.53512485958697, -2.69169618940638, 1.19839281085285], [1, -1.69065929318241, 0.73248077421585], x)
    return lfilter([1.0, -2.0, 1.0], [1, -1.99004745483398, 0.99007225036621], x)


def db(e):
    return 10 * np.log10(max(e, 1e-20))


def onsets(x, count):
    """The `count` note starts. They come every HOLD + GAP seconds, so the whole grid is fitted at
    once: the start (1 ms steps) whose notes hold the most energy and the gaps before them the
    least, then each note's
    start is where its level first comes within 20 dB of the note's own loudest 5 ms."""
    x = x - np.mean(x)
    ms = 48
    e = np.array([np.mean(x[i:i + ms] ** 2) for i in range(0, len(x) - ms, ms)])   # 1 ms blocks
    # the test plays in 256-sample blocks: each hold and gap is a whole number of them
    blocks = lambda secs: int(secs * SR / 256) * 256 / SR
    stepf, hold = (blocks(HOLD) + blocks(GAP)) * 1000, int(blocks(HOLD) * 1000)
    step = stepf
    span = int(step * (count - 1)) + hold
    if len(e) < span:
        return None
    c = np.concatenate([[0], np.cumsum(e)])
    best, t0 = -1.0, 0
    floor = float(np.percentile(e, 5)) + 1e-12
    pre = int(GAP * 1000) - 50   # the quiet before each note, which an early grid would take in
    for t in range(pre, len(e) - span):
        at = [t + int(round(k * step)) for k in range(count)]
        # note by note, in dB: one loud thing (the connect's thump) can't outweigh the other notes
        on = sum(np.log10((c[a + hold] - c[a]) / hold + floor) - np.log10((c[a] - c[a - pre]) / pre + floor) for a in at)
        if on > best:
            best, t0 = on, t
    starts = []
    for k in range(count):
        a = max(0, t0 + int(round(k * step)) - 60)
        seg = e[a:a + 160]
        peak = seg.max()
        starts.append((a + int(np.argmax(seg > peak / 100))) * ms)
    return starts


def measure(x, count):
    st = onsets(x, count)
    if st is None:
        return None
    x = x - np.mean(x)
    k = kweight(x)
    pick, held, rms = [], [], []
    for s in st:
        a, b, c = s, s + int(0.3 * SR), s + int(0.55 * SR)
        pick.append(db(np.mean(k[a:b] ** 2)) - 0.691)
        held.append(db(np.mean(k[b:c] ** 2)) - 0.691)
        rms.append(db(np.mean(x[a:b] ** 2)))
    return {"pick": float(np.mean(pick)), "held": float(np.mean(held)), "rms": float(np.mean(rms)),
            "per_note_pick": [round(v, 1) for v in pick]}


def run(args):
    import sounddevice as sd
    sys.path.insert(0, str(ROOT / "probes"))
    from monitor_probe import InputRecorder

    if subprocess.run(["pgrep", "-f", "SIDstring.app/Contents/MacOS/SIDstring"], capture_output=True).returncode == 0:
        raise SystemExit("SIDstring is running: quit it first (one SIDstring drives a C64U)")
    out = ROOT / "captures/loudness" / datetime.now().strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True, exist_ok=True)
    notes = ",".join(str(n) for n in NOTES for _ in range(2))   # each note on SID 1, then SID 2
    # Match the SIDs' volumes as SIDstring plays them: the test reads a copy of the user's file
    real = Path(args.match) if args.match else Path.home() / "Library/Application Support/SIDstring.sid-match"
    match = out / "sid-match.xml"
    if real.exists() and not args.no_match:
        match.write_bytes(real.read_bytes())
    else:
        print("no SIDstring.sid-match: each sound at its own volume on both SIDs")
    modes = [int(m) for m in args.modes.split(",")]
    nin = sd.query_devices(DEVICE)["max_input_channels"]

    class Recorder(InputRecorder):
        def __init__(self):
            self.blocks, self.dropped = [], 0
            self.stream = sd.InputStream(device=DEVICE, channels=nin, samplerate=SR, blocksize=512,
                                         dtype="float32", latency="high", callback=self._cb)

    for m in modes:
        for i, name in enumerate(SOUNDS):
            if args.sounds and str(i) not in args.sounds.split(","):
                continue
            tag = f"{MODES[m]}-{i}"
            env = dict(os.environ, SIDSTRING_HW_HOST=args.host, SIDSTRING_HW_OUT=str(out / f"{tag}.stream.wav"),
                       SIDSTRING_HW_NOTES=notes, SIDSTRING_HW_SOUND=str(i), SIDSTRING_HW_VOICES=str(m),
                       SIDSTRING_HW_ROTATE="1", SIDSTRING_HW_HOLD=str(HOLD), SIDSTRING_HW_GAP=str(GAP),
                       SIDSTRING_HW_MATCH=str(match) if match.exists() else "")
            print(f"{MODES[m]:7s} {name} ...", flush=True)
            with Recorder() as rec:
                r = subprocess.run([str(TESTS), "hardware: fixed notes without the tracker"], env=env,
                                   capture_output=True, text=True)
                time.sleep(0.3)
            if r.returncode != 0:
                print(r.stdout[-2000:], r.stderr[-2000:])
                raise SystemExit(f"the hardware test failed for {tag}")
            _, x = rec.signal()
            write_wav(out / f"{tag}.analog.wav", x[:, WET - 1])
    json.dump({"host": args.host, "notes": NOTES, "hold": HOLD, "gap": GAP, "modes": modes,
               "recorded": datetime.now().isoformat(timespec="seconds")}, open(out / "meta.json", "w"))
    print(f"saved {out}")
    report(argparse.Namespace(dir=str(out)))


def report(args):
    d = Path(args.dir)
    meta = json.load(open(d / "meta.json"))
    count = 2 * len(meta["notes"])
    lines, results = [], {}
    for m in meta["modes"]:
        for src in ("analog", "stream"):
            rows = []
            for i, name in enumerate(SOUNDS):
                f = d / f"{MODES[m]}-{i}.{src}.wav"
                r = measure(read_wav(f), count) if f.exists() else None
                rows.append((name, r))
                results[f"{MODES[m]} {src} {name}"] = r
            ok = [r["pick"] for _, r in rows if r]
            if not ok:
                continue
            mid = float(np.median(ok))
            lines.append(f"\n{MODES[m]}, {src} (dB against the median sound; K-weighted unless said)")
            lines.append(f"  {'sound':12s} {'pick':>7s} {'held':>7s} {'RMS':>7s}   pick per note E2 .. A4, SID 1 / SID 2")
            for name, r in rows:
                if not r:
                    lines.append(f"  {name:12s}   (no notes found)")
                    continue
                pn = r["per_note_pick"]
                pairs = " ".join(f"{pn[j] - mid:+.0f}/{pn[j + 1] - mid:+.0f}" for j in range(0, len(pn), 2))
                lines.append(f"  {name:12s} {r['pick'] - mid:+7.1f} {r['held'] - mid:+7.1f} {r['rms'] - mid:+7.1f}   {pairs}")
    text = "\n".join(lines)
    print(text)
    (d / "report.txt").write_text(text + "\n")
    json.dump(results, open(d / "results.json", "w"), indent=1)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("run")
    a.add_argument("--host", default="192.168.2.64")
    a.add_argument("--modes", default="0,2")
    a.add_argument("--sounds", default="", help="indexes, e.g. 4,5 (default: all)")
    a.add_argument("--no-match", action="store_true", help="each sound at its own volume on both SIDs")
    a.add_argument("--match", default="", help="a Match the SIDs file to play with (default: SIDstring's)")
    a = sub.add_parser("report")
    a.add_argument("dir")
    args = ap.parse_args()
    {"run": run, "report": report}[args.cmd](args)
