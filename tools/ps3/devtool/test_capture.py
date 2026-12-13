"""Offline native screenshot tests. Pass --benchmark for a loopback-only timing run."""
from collections import deque
import random
import socket
import struct
import sys
import threading
import time
import unittest
from unittest.mock import patch
import zlib

import capture

SESSION = "fedcba9876543210"


def pixels(width, height):
    return random.Random(37).randbytes(width * height * 3)


def decode(png):
    """Check PNG structure, checksums, opaque colour mode and scanline order."""
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise AssertionError("PNG signature")
    i = 8
    for expected in (b"IHDR", b"IDAT", b"IEND"):
        n, tag = struct.unpack_from("!I4s", png, i)
        payload = png[i + 8:i + 8 + n]
        crc, = struct.unpack_from("!I", png, i + 8 + n)
        if tag != expected or crc != zlib.crc32(tag + payload):
            raise AssertionError("PNG chunk or checksum")
        i += 12 + n
        if tag == b"IHDR":
            width, height = struct.unpack_from("!II", payload)
            if payload[8:] != b"\x08\x02\0\0\0":
                raise AssertionError("Expected opaque RGB888")
        elif tag == b"IDAT":
            rows = zlib.decompress(payload)
    stride = 1 + 3 * width
    if i != len(png) or len(rows) != height * stride or any(rows[::stride]):
        raise AssertionError("Malformed PNG scanline data")
    return width, height, b"".join(rows[n+1:n+stride] for n in range(0, len(rows), stride))


class Peer:
    """Deterministic socket stand-in. Delivers each group in reverse order."""
    def __init__(self, w=131, h=107):
        self.w, self.h = w, h
        self.data = pixels(w, h)
        self.clock = 0.0
        self.requests = []
        self.queue = deque()
        self.respond = self.packets

    def bind(self, endpoint):
        self.source = endpoint

    def connect(self, endpoint):
        self.destination = endpoint

    def settimeout(self, seconds):
        self.timeout = seconds

    def packets(self, ident, base, mask):
        for bit in reversed(range(16)):
            index = base + bit
            payload = self.data[index * 1200:(index + 1) * 1200]
            if payload and (mask & (1 << bit)):
                yield struct.pack("!4sIIHH", b"BPF1", ident, index, self.w, self.h) + payload

    def send(self, request):
        magic, session, ident, base, mask = struct.unpack("!4s16sIII", request)
        if (magic != b"BPS1" or session != SESSION.encode() or not ident or
                base % 16 or not 0 < mask <= 65535):
            raise AssertionError("Malformed screenshot request")
        self.requests.append((ident, base, mask))
        self.queue.extend(self.respond(ident, base, mask))
        return len(request)

    def recv(self, length):
        if self.queue:
            return self.queue.popleft()[:length]
        self.clock += self.timeout
        raise socket.timeout


class Screenshot(unittest.TestCase):
    def fetch(self, peer):
        with patch("capture.time.monotonic", side_effect=lambda: peer.clock), patch("capture.socket.socket") as factory:
            factory.return_value.__enter__.return_value = peer
            result = capture.capture_png(SESSION)
            factory.assert_called_once_with(socket.AF_INET, socket.SOCK_DGRAM)
        self.assertEqual(peer.source, ("10.1.1.1", 57172))
        self.assertEqual(peer.destination, ("10.1.1.2", 57168))
        return decode(result)

    def test_partial_tail_reordering_loss_and_duplicates(self):
        p = Peer()
        def lossy(ident, base, mask):
            if len(p.requests) == 1:
                yield b"bad"
                yield struct.pack("!4sII", b"BPE1", ident ^ 1, 3)
                yield struct.pack("!4sIIHH", b"BPF1", ident, 17, 0, 0)
                yield struct.pack("!4sIIHH", b"BPF1", ident, 1, p.w, p.h) + b"incomplete"
                mask &= ~0x8002
            for packet in p.packets(ident, base, mask):
                yield packet
                yield packet
        p.respond = lossy
        self.assertEqual(self.fetch(p), (p.w, p.h, p.data))
        self.assertEqual(len({req[0] for req in p.requests}), 1)
        self.assertEqual([r[1:] for r in p.requests], [(0, 65535), (0, 0x8002), (16, 65535), (32, 0xf)])
        self.assertAlmostEqual(p.clock, .060)

    def test_first_frame_delay_and_tiny_frame(self):
        p = Peer(1, 1)
        p.respond = lambda *args: p.packets(*args) if p.clock >= 3.8 else ()
        self.assertEqual(self.fetch(p), (1, 1, p.data))
        self.assertTrue(all(r == p.requests[0] for r in p.requests))

    def test_deadlines(self):
        for first, deadline in ((False, 4), (True, 25)):
            p = Peer()
            p.respond = lambda ident, base, mask: p.packets(ident, base, mask) if first and base == 0 else ()
            with self.assertRaises(capture.CaptureError):
                self.fetch(p)
            self.assertAlmostEqual(p.clock, deadline)
            self.assertLess(len(p.requests), 425)

    def test_service_errors(self):
        for code, error in ((1, "busy"), (2, "failed"), (3, "expired"), (4, "rejected")):
            p = Peer()
            p.respond = lambda ident, *_: [struct.pack("!4sII", b"BPE1", ident, code)]
            with self.assertRaisesRegex(capture.CaptureError, error):
                self.fetch(p)
            self.assertEqual(len(p.requests), 1)

    def test_invalid_or_inconsistent_dimensions(self):
        for w, h in ((0, 1), (1921, 1), (1, 1081), (1, 0), (1280, 720)):
            p = Peer()
            def malformed(ident, base, mask):
                yield next(p.packets(ident, base, mask))
                yield struct.pack("!4sIIHH", b"BPF1", ident, 0, w, h) + b"x"*1200
            p.respond = malformed
            with self.assertRaisesRegex(capture.CaptureError, "dimensions"):
                self.fetch(p)

    def test_session_lock_and_link_error(self):
        with patch("capture.socket.socket", side_effect=OSError("private detail")) as factory:
            for bad in (None, "0123", "a"*17, "A"*16, "Z"*16, "0"*15+"\n"):
                self.assertRaises(capture.CaptureError, capture.capture_png, bad)
            with capture._LOCK:
                self.assertRaisesRegex(capture.CaptureError, "in progress", capture.capture_png, SESSION)
            factory.assert_not_called()
            with self.assertRaisesRegex(capture.CaptureError, "^Dedicated screenshot link unavailable"):
                capture.capture_png(SESSION)
        self.assertFalse(capture._LOCK.locked())


def benchmark(w, h):
    """Run the complete client against a synthetic local peer, including PNG encoding."""
    peer = Peer(w, h)
    done = threading.Event()
    requests = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.bind(("127.0.0.1", 0))
        udp.settimeout(.2)
        def service():
            while not done.is_set():
                try:
                    raw, addr = udp.recvfrom(128)
                except socket.timeout:
                    continue
                _, _, ident, base, mask = struct.unpack("!4s16sIII", raw)
                requests.append((base, mask))
                if len(requests) == 1:
                    continue  # first request schedules capture on the game thread
                if len(requests) == 3:
                    mask &= ~5  # require a single selective retry
                time.sleep(.010)
                for data in peer.packets(ident, base, mask):
                    udp.sendto(data, addr)
        thread = threading.Thread(target=service, daemon=True)
        thread.start()
        try:
            with patch.object(capture, "_PC", ("127.0.0.1", 0)), patch.object(capture, "_PS3", udp.getsockname()):
                start = time.monotonic()
                png = capture.capture_png(SESSION)
                elapsed = time.monotonic() - start
        finally:
            done.set()
            thread.join(1)
    if decode(png) != (w, h, peer.data) or (16, 5) not in requests:
        raise AssertionError("Loopback reconstruction or selective retry failed")
    print(f"PASS {w}x{h} | {elapsed:.3f}s | {len(peer.data)/1048576/elapsed:.2f} MiB/s | {len(requests)} requests")


if __name__ == "__main__":
    if sys.argv[1:] == ["--benchmark"]:
        benchmark(1280, 720)
        benchmark(1920, 1080)
    else:
        unittest.main()
