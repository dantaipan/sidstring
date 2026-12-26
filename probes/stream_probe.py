#!/usr/bin/env python3
"""Phase 0 probe for Digi guitar: can the DMA service carry a steady sample stream?

Sends fixed-size chunks into free C64 RAM ($C000-$CFFF, unused at the BASIC prompt) at the rate
a digi player would consume them, each followed by an IDENTIFY. The IDENTIFY reply tells when the
chunk has landed. Reports how late chunks land against their schedule, the holes, and so the
jitter buffer a player would need to never run dry.

  .venv/bin/python probes/stream_probe.py --rate 7800 --chunk 256 --seconds 60
"""
from __future__ import annotations

import argparse
import time

import numpy as np

from c64u import Dma, Lock, host

RAM = 0xC000
RING = 0x1000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rate", type=float, default=7800.0, help="player sample rate (bytes/s)")
    ap.add_argument("--chunk", type=int, default=256)
    ap.add_argument("--seconds", type=float, default=60.0)
    args = ap.parse_args()
    period = args.chunk / args.rate
    n = int(args.seconds / period)
    h = host()
    payload = bytes(range(256)) * (args.chunk // 256 + 1)
    with Lock(h):
        dma = Dma(h)
        rtt = [dma.identify() for _ in range(20)]
        print(f"IDENTIFY round trip: median {1000 * np.median(rtt):.2f} ms")
        late = np.zeros(n)
        start = time.perf_counter() + 0.05
        outstanding = []                    # scheduled time of each chunk not yet acknowledged
        acked = 0
        for k in range(n):
            due = start + k * period
            while time.perf_counter() < due:
                # collect acks while we wait, without blocking past the schedule
                dma.s.settimeout(max(0.0, due - time.perf_counter()))
                try:
                    chunk = dma.s.recv(4096)
                    dma.buf += chunk
                except (TimeoutError, BlockingIOError, OSError):
                    pass
                while dma.buf and len(dma.buf) >= 1 + dma.buf[0]:
                    dma.buf = dma.buf[1 + dma.buf[0]:]
                    t = time.perf_counter()
                    late[acked] = t - outstanding.pop(0)
                    acked += 1
            addr = RAM + (k * args.chunk) % RING
            dma.write(addr, payload[: args.chunk])
            dma.send_identify()
            outstanding.append(due)
        while outstanding:
            t = dma.read_ack()
            late[acked] = t - outstanding.pop(0)
            acked += 1
        dma.close()

    ms = late * 1000
    print(f"{n} chunks of {args.chunk} B every {1000 * period:.1f} ms "
          f"({2 / period:.0f} commands/s) for {args.seconds:.0f} s")
    print("landing delay after schedule (ms): "
          f"p50 {np.percentile(ms, 50):.1f}  p90 {np.percentile(ms, 90):.1f}  "
          f"p99 {np.percentile(ms, 99):.1f}  p99.9 {np.percentile(ms, 99.9):.1f}  max {ms.max():.1f}")
    for lim in (20, 50, 100, 150):
        print(f"  chunks later than {lim:>3} ms: {(ms > lim).sum()}")
    # buffer needed so the player never starves: the worst lateness plus one chunk of slack
    print(f"jitter buffer to cover every chunk: {ms.max() + 1000 * period:.0f} ms; "
          f"to cover 99.9 %: {np.percentile(ms, 99.9) + 1000 * period:.0f} ms")


if __name__ == "__main__":
    main()
