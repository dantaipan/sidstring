"""Shared bits for the Phase 0 hardware probes: the C64U address, a raw DMA-service client,
and SIDwire's audio-stream recorder (imported read-only from the external/sidwire submodule).

The probes refuse to run while SIDwire (or anything else) holds the C64U lock, because the DMA
service serves one connection at a time and two programs would fight over the SID.
"""
from __future__ import annotations

import socket
import struct
import sys
import time
import tomllib
from pathlib import Path

try:
    import fcntl
except ImportError:   # Windows: the recorder works there, the probes that drive the C64U don't
    fcntl = None

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "external" / "sidwire"))

import listen  # noqa: E402  (SIDwire's recorder: Recorder, save_wav, mono, fundamental)

DMA_PORT = 64
CMD_DMAWRITE = 0xFF06
CMD_IDENTIFY = 0xFF0E


def host() -> str:
    cfg = ROOT / "config.local.toml"
    h = tomllib.loads(cfg.read_text()).get("device", {}).get("host", "") if cfg.exists() else ""
    if not h:
        raise SystemExit('Put [device] host = "..." in config.local.toml')
    return h


class Lock:
    """The lock file SIDwire uses, so a probe and SIDwire never drive the C64U together."""

    def __init__(self, h: str):
        self.path = f"/tmp/midi-sid-bridge-{h}.lock"

    def __enter__(self):
        if fcntl is None:
            raise SystemExit("The probes that drive the C64U run on macOS only.")
        self.f = open(self.path, "a+")
        try:
            fcntl.flock(self.f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise SystemExit("The C64U is in use (SIDwire is probably open). Quit it and run again.")
        return self

    def __exit__(self, *exc):
        fcntl.flock(self.f, fcntl.LOCK_UN)
        self.f.close()


def frame(cmd: int, payload: bytes = b"") -> bytes:
    return struct.pack("<HH", cmd, len(payload)) + payload


class Dma:
    """Minimal DMA-service client: fire-and-forget writes, IDENTIFY as an acknowledgement."""

    def __init__(self, h: str):
        self.s = socket.create_connection((h, DMA_PORT), timeout=2)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b""

    def write(self, addr: int, data: bytes) -> None:
        self.s.sendall(frame(CMD_DMAWRITE, struct.pack("<H", addr) + data))

    def send_identify(self) -> None:
        self.s.sendall(frame(CMD_IDENTIFY))

    def read_ack(self, timeout: float = 2.0) -> float:
        """Wait for one IDENTIFY reply; returns perf_counter() at arrival."""
        self.s.settimeout(timeout)
        while True:
            if self.buf:
                n = self.buf[0]
                if len(self.buf) >= 1 + n:
                    self.buf = self.buf[1 + n:]
                    return time.perf_counter()
            chunk = self.s.recv(4096)
            if not chunk:
                raise ConnectionError("DMA service closed the connection")
            self.buf += chunk

    def identify(self) -> float:
        t = time.perf_counter()
        self.send_identify()
        return self.read_ack() - t

    def sleep(self, seconds: float) -> None:
        """Sleep, keeping the connection alive (the service drops it after 1.0 s idle)."""
        end = time.perf_counter() + seconds
        while (left := end - time.perf_counter()) > 0:
            time.sleep(min(0.3, left))
            if end - time.perf_counter() > 0:
                self.identify()

    def close(self) -> None:
        self.s.close()
