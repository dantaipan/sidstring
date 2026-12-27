#!/usr/bin/env python3
"""Phase 0 monitoring probe: the C64U's analog out against its network audio stream.

Plays short notes on SID 1 and SID 2 (voice 1, pulse 440 Hz) straight over DMA. For each note it
timestamps the DMA write, then finds the note's onset in:
  - the audio interface's input (the C64U's analog out, e.g. Scarlett input 2), using the
    driver's ADC timestamps;
  - the C64U's network audio stream, by when the packet holding the onset arrived.
One clock throughout (CLOCK_MONOTONIC_RAW). Prints the latency of each path, which SID reaches
which input, and the levels; saves the recording.

  .venv/bin/python probes/monitor_probe.py [--device "Scarlett 2i2 4th Gen"] [--input 2] [--notes 10]
"""
from __future__ import annotations

import argparse
import socket
import struct
import threading
import time
from pathlib import Path

import numpy as np
import requests
import sounddevice as sd
from scipy.io import wavfile

from c64u import Dma, Lock, host

PAL_CLOCK = 985248
SR = 48000
STREAM_RATE = 47983.0
PORT = 11006
CLK = getattr(time, "CLOCK_MONOTONIC_RAW", None)   # None on Windows: perf_counter instead


def now() -> float:
    return time.clock_gettime(CLK) if CLK is not None else time.perf_counter()


class InputRecorder:
    """All input channels of the interface, each block stamped with its ADC time on CLK."""

    def __init__(self, device: str, channels: int):
        self.blocks: list[tuple[float, np.ndarray]] = []
        self.dropped = 0   # samples filled with silence (signal())
        self.stream = sd.InputStream(device=device, channels=channels, samplerate=SR, blocksize=64,
                                     dtype="float32", latency="low", callback=self._cb)

    def _cb(self, data, frames, t, status):
        adc = now() - (t.currentTime - t.inputBufferAdcTime)
        self.blocks.append((adc, data.copy()))

    def __enter__(self):
        self.stream.start()
        return self

    def __exit__(self, *exc):
        self.stream.stop()
        self.stream.close()

    def signal(self):
        """(t0 on CLK of sample 0, samples x channels).

        The blocks are laid end to end, except where the input dropped some: there each block's
        ADC time (laid end to end, minus its position) steps up by the time lost for good, and
        silence of that length goes in, or every later sample would shift early. t0 is then the
        median over all blocks, since one block's ADC time jitters by a few ms."""
        adc = np.array([a for a, _ in self.blocks])
        lens = np.array([len(b) for _, b in self.blocks])
        pos = np.concatenate([[0], np.cumsum(lens)[:-1]])
        resid = adc - pos / SR
        w = 50
        parts, shift = [], 0
        for i, (_, b) in enumerate(self.blocks):
            if i >= w and i + w <= len(self.blocks):
                before = float(np.median(resid[i - w:i])) + shift / SR
                after = float(np.median(resid[i:i + w]))
                lost = int(round((after - before) * SR))
                if lost >= len(b):   # a step that stays: samples the input never delivered
                    parts.append(np.zeros((lost, b.shape[1]), dtype=b.dtype))
                    shift += lost
                    self.dropped += lost
            parts.append(b)
            resid[i] -= shift / SR
        return float(np.median(resid)), np.concatenate(parts)


class StreamRecorder:
    """The C64U's UDP audio stream: samples plus each packet's arrival time on CLK."""

    def __init__(self, h: str):
        self.h = h
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("0.0.0.0", PORT))
        self.sock.settimeout(0.2)
        self.packets: list[tuple[float, int, bytes]] = []
        self.running = False

    def _run(self):
        while self.running:
            try:
                d, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            self.packets.append((now(), d[0] | d[1] << 8, d[2:]))

    def __enter__(self):
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.connect((self.h, 80))
        me = probe.getsockname()[0]
        probe.close()
        self.running = True
        self.th = threading.Thread(target=self._run, daemon=True)
        self.th.start()
        requests.put(f"http://{self.h}/v1/streams/audio:start?ip={me}:{PORT}", timeout=3).raise_for_status()
        return self

    def __exit__(self, *exc):
        try:
            requests.put(f"http://{self.h}/v1/streams/audio:stop", timeout=3)
        finally:
            self.running = False
            self.th.join()
            self.sock.close()

    def signal(self):
        """(per-sample arrival time on CLK, left, right) for the packets in order."""
        arr, left, right = [], [], []
        for t, _, payload in self.packets:
            s = np.frombuffer(payload, dtype="<i2").astype(np.float64) / 32768.0
            left.append(s[0::2])
            right.append(s[1::2])
            arr.append(np.full(len(s) // 2, t))
        return np.concatenate(arr), np.concatenate(left), np.concatenate(right)


def onset(x: np.ndarray, start: int, search: int) -> int | None:
    """First sample after start where the signal leaves the noise before it (the gate)."""
    pre = x[max(0, start - 4800):start]
    if len(pre) < 100 or start + search > len(x):
        return None
    base, noise = float(np.median(pre)), float(np.std(pre))
    seg = np.abs(x[start:start + search] - base)
    thr = max(10 * noise, 0.01 * float(np.max(seg)) + noise, 3e-4)
    hits = np.nonzero(seg > thr)[0]
    return start + int(hits[0]) if len(hits) else None


def level_onset(x: np.ndarray, start: int, search: int) -> int | None:
    """First sample after start where the 1 ms RMS is 10 dB over the 100 ms before (and stays):
    works on a noisy or clipping input, where onset() can't see past the noise."""
    pre = x[max(0, start - 4800):start]
    if len(pre) < 100 or start + search > len(x):
        return None
    pre_rms = float(np.std(pre)) + 1e-9
    seg = x[start - 48:start + search] - float(np.mean(pre))
    env = np.sqrt(np.convolve(seg ** 2, np.ones(48) / 48, mode="valid"))   # env[i]: samples start-48+i .. start+i-1
    above = env > 3.16 * pre_rms
    for i in np.nonzero(above)[0]:
        if above[i:i + 240].all():                                         # held for 5 ms: a note, not a click
            # back to where the signal itself first left the noise, inside that 1 ms window
            w = np.abs(seg[i:i + 48])
            k = int(np.argmax(w > 3 * pre_rms))
            return start - 48 + i + k
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--device", default="Scarlett 2i2 4th Gen")
    ap.add_argument("--input", type=int, default=2, help="the interface input the C64U's audio out is on (1-based)")
    ap.add_argument("--notes", type=int, default=10, help="notes per SID")
    ap.add_argument("--out", default="captures/monitor.wav")
    ap.add_argument("--ad", default="09", help="attack/decay register, hex (default A0 D9)")
    ap.add_argument("--sr", default="A4", help="sustain/release register, hex (default S10 R4)")
    ap.add_argument("--gap", type=float, default=0.3, help="seconds from gate off to the next gate on")
    ap.add_argument("--sids", default="D400,D420")
    ap.add_argument("--ad-rest", default="", help="attack/decay written at gate off (hex); --ad is restored with the frequency-0 write")
    ap.add_argument("--quiet", action="store_true", help="only the latency lines")
    args = ap.parse_args()
    h = host()
    nin = sd.query_devices(args.device)["max_input_channels"]
    f = round(440.0 * 16777216 / PAL_CLOCK)
    sids = [int(v, 16) for v in args.sids.split(",")]
    ad, sr_reg = int(args.ad, 16), int(args.sr, 16)
    writes: list[tuple[int, float]] = []   # (sid, CLK time the gate-on write was sent)

    with Lock(h), InputRecorder(args.device, nin) as rec, StreamRecorder(h) as st:
        # the DMA service drops a connection idle for 1 s: connect only once the recorders run
        dma = Dma(h)

        def w(addr, *vals):
            dma.write(addr, bytes(vals))

        try:
            for b in sids:
                w(b + 0x04, 0x40)                                   # gate off
                w(b + 0x00, 0, 0, 0x00, 0x08)                       # frequency 0 (no leak), pulse width 50 %
                w(b + 0x05, ad, sr_reg)                             # the envelope under test
                w(b + 0x15, 0, 0, 0, 0x0F)                          # no filter, volume 15
            dma.sleep(1.0)
            for b in sids:
                for _ in range(args.notes):
                    dma.identify()                                  # nothing queued ahead of it
                    t = now()
                    w(b + 0x00, f & 0xFF, f >> 8, 0x00, 0x08, 0x41) # frequency + gate on, one write
                    writes.append((b, t))
                    dma.sleep(0.25)
                    w(b + 0x04, 0x40)
                    if args.ad_rest:
                        w(b + 0x05, int(args.ad_rest, 16))          # resting rates while released
                    if args.gap >= 0.1:
                        dma.sleep(args.gap - 0.05)
                        w(b + 0x00, 0, 0)                           # frequency 0: no 6581 leak between notes
                        if args.ad_rest:
                            w(b + 0x05, ad)                         # the note's own rates back, before the gate
                        dma.sleep(0.05)
                    else:
                        time.sleep(args.gap)                        # a quick re-gate, as a guitar re-pick
            dma.sleep(0.5)
        finally:
            for b in sids:
                w(b + 0x04, 0x40)
                w(b + 0x00, 0, 0)
            dma.identify()
            dma.close()

    t0, x = rec.signal()
    arr, sl, sr_ = st.signal()
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    wavfile.write(args.out, SR, (np.clip(x, -1, 1) * 32767).astype(np.int16))
    ch = args.input - 1
    print(f"interface: {len(x) / SR:.1f} s, {nin} inputs; stream: {len(arr)} samples in {len(st.packets)} packets")
    for c in range(nin):
        print(f"  input {c + 1}: peak {20 * np.log10(np.max(np.abs(x[:, c])) + 1e-12):6.1f} dBFS")
    print(f"  stream: left peak {20 * np.log10(np.max(np.abs(sl - np.median(sl))) + 1e-12):6.1f} dBFS, "
          f"right peak {20 * np.log10(np.max(np.abs(sr_ - np.median(sr_))) + 1e-12):6.1f} dBFS")

    for b in sids:
        ana, strm_l, strm_r, levels = [], [], [], []
        for sid, t in writes:
            if sid != b:
                continue
            i = int(round((t - t0) * SR))
            k = level_onset(x[:, ch], i, int(0.2 * SR))
            if k is not None:
                ana.append((t0 + k / SR - t) * 1000)
                levels.append(float(np.sqrt(np.mean((x[k:k + 4800, ch] - np.mean(x[k:k + 4800, ch])) ** 2))))
            j = int(np.searchsorted(arr, t))           # stream samples that arrived after the write
            j = max(0, j - int(0.1 * STREAM_RATE))     # the onset can sit in a packet ... look a bit before
            for sig, out in ((sl, strm_l), (sr_, strm_r)):
                k2 = onset(sig, j, int(0.4 * STREAM_RATE))
                if k2 is not None and arr[k2] >= t:
                    out.append((arr[k2] - t) * 1000)
        name = f"SID ${b:04X}"
        if not args.quiet:
            print(f"{name} per note (ms): " + " ".join(f"{v:.1f}" for v in ana))
        if ana:
            a = np.array(ana)
            print(f"{name} -> input {args.input}: {len(a)}/{args.notes} notes, write -> analog out "
                  f"median {np.median(a):.1f} ms (min {a.min():.1f}, max {a.max():.1f}); "
                  f"level {20 * np.log10(np.median(levels)):.1f} dBFS rms")
        else:
            print(f"{name} -> input {args.input}: not heard")
        for side, v in (("left", strm_l), ("right", strm_r)):
            if len(v) >= args.notes // 2:
                v = np.array(v)
                print(f"{name} -> stream {side}: {len(v)} notes, write -> packet arrives median {np.median(v):.1f} ms "
                      f"(min {v.min():.1f}, max {v.max():.1f})")
    print(f"saved {args.out}")


if __name__ == "__main__":
    main()
