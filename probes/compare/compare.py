"""SIDstring's tracker against aubio, both scored against Basic Pitch's notes, on the guitar takes.

    .venv-compare/bin/python probes/compare/compare.py [--quick] [--take other.wav ...]

--quick: SIDstring only (its HFC check swept), no aubio. The takes: the guitar channel of every
session in captures/sessions, captures/DI for sidstring.wav, and any --take (mono or channel 1),
extracted to captures/compare/takes; Basic Pitch's notes and every run are cached in
captures/compare/cache (delete it after changing SIDstring). Needs build/release/dsp/sstr-notes
and the .venv-compare environment (NOTES.md "SIDstring's tracker against aubio").

Referee (independent of both): Basic Pitch (ONNX model) notes, grouped into picks (starts within
50 ms). A pick counts only where the guitar's level really rises (6 dB or more in 2 ms RMS), and
its time is where that rise starts (12 dB under the attack's peak), and only with a note of
confidence 0.5 or more: Basic Pitch also starts faint notes on overtones and ringing strings, and
its frames are 11.6 ms.

Players, each giving (detection time, MIDI note):
  - SIDstring: the tracker + voicer NoteOns at Low / Normal / High (hum filter as recorded)
  - aubio notes (its onset + yinfft note tracker), window 2048, hop 64; silence and minimum gap swept
  - aubio parts: aubio's best onset method (threshold tuned on these takes) + aubio's yinfft pitch,
    the note once 3 hops in a row agree within half a semitone
Pick detection alone: SIDstring's onsets at each sensitivity; aubio's 9 onset methods, each with its
threshold (and adaptive whitening) swept, best kept. aubio's tuning uses these same takes.
"""
import itertools, json, os, subprocess, sys, warnings
from concurrent.futures import ProcessPoolExecutor

import numpy as np
import soundfile as sf

warnings.filterwarnings("ignore")
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TAKES = os.path.join(ROOT, "captures", "compare", "takes")
CACHE = os.path.join(ROOT, "captures", "compare", "cache")
NOTES_TOOL = os.path.join(ROOT, "build", "release", "dsp", "sstr-notes")
HFC = [0, 0.1, 0.15, 0.25, 0.4, 0.6]   # SIDstring's HFC check: 0 = off (before it)
DEFAULT_HFC = {"low": 0.4, "normal": 0.25, "high": 0.4}   # OnsetDetector::setSensitivity
os.makedirs(CACHE, exist_ok=True)
os.makedirs(TAKES, exist_ok=True)
GROUP_S, EARLY_S, LATE_S = 0.050, 0.015, 0.120
HOP = 64
MIN_AMP = 0.5   # Basic Pitch's confidence in the strongest note of a pick
METHODS = ["hfc", "energy", "complex", "phase", "wphase", "specdiff", "kl", "mkl", "specflux"]
THRESHOLDS = [0.03, 0.06, 0.1, 0.15, 0.25, 0.4, 0.6, 1.0, 1.6]
NOTES_SETTINGS = list(itertools.product([-90, -70, -55, -45], [30, 60]))   # silence dB, minioi ms


def load(name):
    x, sr = sf.read(os.path.join(TAKES, name + ".wav"), dtype="float32")
    return x, sr


def referee(name):
    path = os.path.join(CACHE, name + ".bp.json")
    if not os.path.exists(path):
        import logging
        logging.disable(logging.WARNING)
        from basic_pitch import ICASSP_2022_MODEL_PATH
        from basic_pitch.inference import predict
        onnx = os.path.join(os.path.dirname(str(ICASSP_2022_MODEL_PATH)), "nmp.onnx")
        _, _, notes = predict(os.path.join(TAKES, name + ".wav"), onnx)
        json.dump([[float(a), float(b), int(p), float(v)] for a, b, p, v, *_ in notes], open(path, "w"))
    x, sr = load(name)
    notes = sorted(n for n in json.load(open(path)) if 38 <= n[2] <= 88)
    groups = []
    for a, b, p, v in notes:
        if groups and a - groups[-1]["start"] < GROUP_S:
            groups[-1]["pitches"].add(p)
            groups[-1]["amp"] = max(groups[-1]["amp"], v)
        else:
            groups.append({"start": a, "pitches": {p}, "amp": v})
    blk = int(0.002 * sr)
    env = 10 * np.log10(np.convolve(x * x, np.ones(blk) / blk, "same") + 1e-12)
    picks, dropped = [], 0
    for g in groups:
        if g["amp"] < MIN_AMP:
            dropped += 1          # a faint note start: mostly overtones and other strings ringing
            continue
        a = max(int((g["start"] - 0.050) * sr), 0)
        b = min(int((g["start"] + 0.040) * sr), len(x) - 1)
        m = a + int(np.argmax(env[a:b]))
        if env[m] - env[a:m + 1].min() < 6.0:
            dropped += 1          # no attack: an overtone or a ringing string, not a pick
            continue
        k = m
        while k > a and env[k] > env[m] - 12.0:
            k -= 1
        g["t"] = k / sr
        picks.append(g)
    return picks, dropped


def make_takes(extra):
    import glob
    meta = []
    files = sorted(glob.glob(os.path.join(ROOT, "captures", "sessions", "*.wav")))
    files += [f for f in [os.path.join(ROOT, "captures", "DI for sidstring.wav")] if os.path.exists(f)] + extra
    for f in files:
        name = os.path.basename(f)[:-4].replace(" ", "_").replace("session-", "s")
        out = os.path.join(TAKES, name + ".wav")
        if not os.path.exists(out):
            x, sr = sf.read(f, dtype="float32")
            sf.write(out, x[:, 0] if x.ndim > 1 else x, sr, subtype="FLOAT")
        sens, hum = "normal", "off"
        js = f[:-4] + ".json"
        if os.path.exists(js):
            st = json.load(open(js))["settings"]
            sens, hum = st["sensitivity"].lower(), {"Off": "off", "50 Hz": "50", "60 Hz": "60"}[st["hum"]]
        meta.append((name, sens, hum))
    return meta


def sidstring(name, sens, hum, hfc=-1.0):
    out = subprocess.run([NOTES_TOOL, os.path.join(TAKES, name + ".wav"), sens, hum, str(hfc)],
                         capture_output=True, text=True, check=True).stdout.split()
    notes = [(float(l.split(",")[1]), int(l.split(",")[2])) for l in out if l.startswith("noteon")]
    onsets = [(float(l.split(",")[1]), 0) for l in out if l.startswith("onset")]
    return notes, onsets


def aubio_notes(x, sr, silence, minioi, buf=2048, hop=HOP):
    import aubio
    n = aubio.notes("default", buf, hop, int(sr))
    n.set_silence(silence)
    n.set_minioi_ms(minioi)
    res = []
    for k in range(0, len(x) - hop, hop):
        r = n(x[k:k + hop])
        if r[0] > 0:
            res.append(((k + hop) / sr, int(round(r[0]))))
    return res


NOTES_HOPS = [(512, 256), (1024, 256), (2048, 256), (1024, 128), (2048, 128)]   # aubionotes: 512 / 256


def work_notes(item):
    name = item[0]
    path = os.path.join(CACHE, name + ".notes.json")
    if os.path.exists(path):
        return name, json.load(open(path))
    x, sr = load(name)
    runs = {f"{b} {h}": aubio_notes(x, sr, -70, 30, b, h) for b, h in NOTES_HOPS}
    json.dump(runs, open(path, "w"))
    return name, runs


def aubio_onsets(x, sr, method, thr, white):
    import aubio
    o = aubio.onset(method, 1024, HOP, int(sr))
    o.set_threshold(thr)
    o.set_awhitening(white)
    res = []
    for k in range(0, len(x) - HOP, HOP):
        if o(x[k:k + HOP])[0] > 0:
            res.append(((k + HOP) / sr, 0))   # when it fired, not the onset time it estimates
    return res


def aubio_pitch_track(x, sr):
    import aubio
    p = aubio.pitch("yinfft", 2048, HOP, int(sr))
    p.set_unit("midi")
    p.set_tolerance(0.8)
    out = []
    for k in range(0, len(x) - HOP, HOP):
        m = float(p(x[k:k + HOP])[0])
        out.append((m, float(p.get_confidence())))
    return out


def parts_notes(onsets, track, sr):
    """aubio onset + aubio pitch: the note once 3 hops in a row agree."""
    res = []
    for t, _ in onsets:
        k = int(t * sr / HOP)
        run = []
        for j in range(k, min(k + int(0.12 * sr / HOP), len(track))):
            m, c = track[j]
            # yinfft's confidence reads 0 in aubio 0.4.9; it gives 0 Hz when it has no pitch
            if m > 30 and (not run or abs(m - run[-1]) < 0.5):
                run.append(m)
            else:
                run = [m] if m > 30 else []
            if len(run) >= 3:
                res.append(((j + 1) * HOP / sr, int(round(np.median(run)))))
                break
    return res


def work_sidstring(item):
    name, sens, hum = item
    path = os.path.join(CACHE, name + ".sidstring.json")
    if os.path.exists(path):
        return name, json.load(open(path))
    runs = {}
    for s in ["low", "normal", "high"]:
        for h in HFC:
            notes, onsets = sidstring(name, s, hum, h)
            runs[f"SIDstring {s} {h}"] = notes
            runs[f"SIDstring onsets {s} {h}"] = onsets
    json.dump(runs, open(path, "w"))
    return name, runs


def work(item):
    name, sens, hum = item
    path = os.path.join(CACHE, name + ".runs.json")
    if os.path.exists(path):
        return name, json.load(open(path))
    x, sr = load(name)
    runs = {}
    for sil, mi in NOTES_SETTINGS:
        runs[f"aubio notes {sil} {mi}"] = aubio_notes(x, sr, sil, mi)
    for m in METHODS:
        for thr in THRESHOLDS:
            for w in (0, 1):
                runs[f"aubio onset {m} {thr} {w}"] = aubio_onsets(x, sr, m, thr, w)
    runs["pitch"] = aubio_pitch_track(x, sr)
    json.dump(runs, open(path, "w"))
    return name, runs


def score(picks, events, with_notes=True, early=EARLY_S):
    """Each pick: the earliest unused event from 15 ms (pick detection alone: 30) before its
    attack to 120 ms after."""
    events = sorted(events, key=lambda e: e[0])
    used = [False] * len(events)
    j0 = 0
    r = {"picks": len(picks), "hit": 0, "right": 0, "octave": 0, "wrong": 0, "lat": [], "lat_low": [], "lat_mid": []}
    for pk in picks:
        while j0 < len(events) and events[j0][0] < pk["t"] - early:
            j0 += 1
        for j in range(j0, len(events)):
            t = events[j][0]
            if t > pk["t"] + LATE_S:
                break
            if used[j]:
                continue
            used[j] = True
            r["hit"] += 1
            lat = (t - pk["t"]) * 1000
            r["lat"].append(lat)
            (r["lat_low"] if min(pk["pitches"]) <= 45 else r["lat_mid"]).append(lat)
            if with_notes:
                note = events[j][1]
                if note in pk["pitches"]:
                    r["right"] += 1
                elif any(abs(note - p) in (12, 24, 36) for p in pk["pitches"]):
                    r["octave"] += 1
                else:
                    r["wrong"] += 1
            break
    r["extra"] = used.count(False)
    return r


def add(total, r):
    for k, v in r.items():
        total[k] = total.get(k, [] if isinstance(v, list) else 0) + v


def f1(r):
    return 2 * r["hit"] / max(2 * r["hit"] + (r["picks"] - r["hit"]) + r["extra"], 1)


def line(label, r, with_notes=True):
    hit = r["hit"] / max(r["picks"], 1) * 100
    med = lambda a: f"{np.median(a):5.1f}" if a else "    -"
    p90 = lambda a: f"{np.percentile(a, 90):5.1f}" if a else "    -"
    s = f"{label:34s} caught {hit:5.1f}%  missed {r['picks'] - r['hit']:4d}  extra {r['extra']:4d}  " \
        f"delay median {med(r['lat'])} ms, 90% {p90(r['lat'])}, low strings {med(r['lat_low'])}, others {med(r['lat_mid'])}"
    if with_notes:
        n = max(r["hit"], 1)
        s += f"  | right note {r['right'] / n * 100:5.1f}%  octave off {r['octave'] / n * 100:4.1f}%  other {r['wrong'] / n * 100:4.1f}%"
    return s


def main():
    args = sys.argv[1:]
    quick = "--quick" in args
    extra = [args[i + 1] for i, v in enumerate(args) if v == "--take"]
    meta = make_takes(extra)
    refs = {name: referee(name) for name, _, _ in meta}
    with ProcessPoolExecutor(8) as ex:
        sruns = dict(ex.map(work_sidstring, meta))
        runs = {} if quick else dict(ex.map(work, meta))
        nruns = {} if quick else dict(ex.map(work_notes, meta))

    def total(key_fn, with_notes=True):
        tot = {}
        for name, sens, hum in meta:
            add(tot, score(refs[name][0], key_fn(name, sens), with_notes, EARLY_S if with_notes else 0.030))
        return tot

    picks = sum(len(refs[n][0]) for n, _, _ in meta)
    dropped = sum(refs[n][1] for n, _, _ in meta)
    secs = sum(sf.info(os.path.join(TAKES, n + ".wav")).duration for n, _, _ in meta)
    print(f"{len(meta)} takes, {secs / 60:.1f} min; Basic Pitch: {picks} picks with an attack "
          f"({dropped} more note starts left out)\n")

    print("SIDstring, pick -> note played, by its HFC check's threshold (0 = off, as before)")
    for s in ["low", "normal", "high"]:
        for h in HFC:
            r = total(lambda n, _, k=f"SIDstring {s} {h}": sruns[n][k])
            print("  " + line(f"SIDstring {s:6s} hfc {h}", r) + f"  F1 {f1(r):.3f}")
    r = total(lambda n, sens: sruns[n][f"SIDstring {sens} 0"])
    print("  " + line("SIDstring as recorded, hfc off", r) + f"  F1 {f1(r):.3f}")
    r = total(lambda n, sens: sruns[n][f"SIDstring {sens} {DEFAULT_HFC[sens]}"])
    print("  " + line("SIDstring as recorded, hfc default", r) + f"  F1 {f1(r):.3f}")
    print("\nSIDstring's pick detection alone (when it fired)")
    for s in ["low", "normal", "high"]:
        for h in (0, 0.25):
            r = total(lambda n, _, k=f"SIDstring onsets {s} {h}": sruns[n][k], False)
            print("  " + line(f"SIDstring onsets {s:6s} hfc {h}", r, False) + f"  F1 {f1(r):.3f}")
    if quick:
        return

    rows = {}
    notes_tot = {f"{sil} {mi}": total(lambda n, _, k=f"aubio notes {sil} {mi}": runs[n][k]) for sil, mi in NOTES_SETTINGS}
    best_notes = max(notes_tot, key=lambda k: f1(notes_tot[k]))
    rows[f"aubio notes hop 64 (silence {best_notes.split()[0]} dB)"] = notes_tot[best_notes]
    for b, h in NOTES_HOPS:
        rows[f"aubio notes window {b} hop {h}"] = total(lambda n, _, k=f"{b} {h}": nruns[n][k])
    onset_rows, best_onset = {}, {}
    for m in METHODS:
        cands = {(thr, w): total(lambda n, _, k=f"aubio onset {m} {thr} {w}": runs[n][k], False)
                 for thr in THRESHOLDS for w in (0, 1)}
        best = max(cands, key=lambda k: f1(cands[k]))
        best_onset[m] = (best, f1(cands[best]))
        onset_rows[f"aubio {m} (thr {best[0]}{', white' if best[1] else ''})"] = cands[best]
    top = max(best_onset, key=lambda m: best_onset[m][1])
    (thr, w), _ = best_onset[top]
    rows[f"aubio parts ({top} + yinfft)"] = total(
        lambda n, _: parts_notes(runs[n][f"aubio onset {top} {thr} {w}"], runs[n]["pitch"], 48000))
    print("\naubio, pick -> note played")
    for k, r in rows.items():
        print("  " + line(k, r))
    print("\naubio's pick detection alone (when it fired), best threshold per method")
    for k, r in sorted(onset_rows.items(), key=lambda kv: -f1(kv[1])):
        print("  " + line(k, r, False) + f"  F1 {f1(r):.3f}")


if __name__ == "__main__":
    main()
