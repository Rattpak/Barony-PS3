"""One native Barony framebuffer, retrieved on demand over the dedicated link."""
import re
import secrets
import socket
import struct
import threading
import time
import zlib

_PC = ("10.1.1.1", 57172)
_PS3 = ("10.1.1.2", 57168)
_REQUEST = struct.Struct("!4s16sIII")
_REPLY = struct.Struct("!4sIIHH")
_ERROR = struct.Struct("!4sII")
_CHUNK = 1200
_GROUP = 16
_LOCK = threading.Lock()


class CaptureError(RuntimeError):
    """A short message suitable for display in the dashboard."""


def _chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(data, zlib.crc32(kind)))


def _png(width, height, rgb):
    stride = width * 3
    pixels = bytearray((stride + 1) * height)
    for row in range(height):
        start = row * stride
        dst = start + row + 1  # PNG filter type 0 precedes every top-down RGB row.
        pixels[dst:dst + stride] = rgb[start:start + stride]
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr)
            + _chunk(b"IDAT", zlib.compress(pixels, 3)) + _chunk(b"IEND", b""))


def _receive(peer, session, ident, started):
    deadline = started + 4.0
    rgb = None
    base = 0
    missing = 0xffff
    while missing:
        # Use the same ID on every retry so the game keeps a single frozen frame.
        left = deadline - time.monotonic()
        if left <= 0:
            if rgb is None:
                raise CaptureError("No screenshot response from the game.")
            raise CaptureError("Screenshot transfer timed out.")
        peer.settimeout(min(.060, left))
        request = _REQUEST.pack(b"BPS1", session, ident, base, missing)
        if peer.send(request) != len(request):
            raise CaptureError("Could not send screenshot request.")
        retry = time.monotonic() + .060
        while missing:
            left = min(deadline, retry) - time.monotonic()
            if left <= 0:
                break
            peer.settimeout(left)
            try:
                data = peer.recv(65535)
            except socket.timeout:
                break
            if len(data) < _ERROR.size:
                continue
            magic, reply_id, index = _ERROR.unpack_from(data)
            if reply_id != ident:
                continue
            if magic == b"BPE1" and len(data) == _ERROR.size:
                raise CaptureError({1: "Game screenshot service is busy.",
                                    2: "Game failed to capture the frame.",
                                    3: "Game screenshot expired."}.get(index, "Game rejected screenshot."))
            if magic != b"BPF1" or len(data) < _REPLY.size or not base <= index < base + _GROUP:
                continue
            bit = 1 << (index - base)
            if not missing & bit:
                continue
            _, _, _, w, h = _REPLY.unpack_from(data)
            if not (0 < w <= 1920 and 0 < h <= 1080):
                raise CaptureError("Unsupported screenshot dimensions.")
            if rgb is not None and (w, h) != (width, height):
                raise CaptureError("Screenshot dimensions changed during transfer.")
            size = w * h * 3
            offset = index * _CHUNK
            if offset >= size or len(data) != _REPLY.size + min(_CHUNK, size - offset):
                continue
            if rgb is None:
                width, height = w, h
                rgb = bytearray(size)
                chunks = (size + _CHUNK - 1) // _CHUNK
                missing &= (1 << min(chunks, _GROUP)) - 1
                deadline = started + 25.0
            rgb[offset:offset + _CHUNK] = data[_REPLY.size:]
            missing &= ~bit
            if not missing:
                base += _GROUP
                if base < chunks:
                    missing = (1 << min(chunks - base, _GROUP)) - 1
                break
    return width, height, rgb


def capture_png(session: str) -> bytes:
    """Capture one image for an active game session. Never blocks on another capture."""
    if not isinstance(session, str) or not re.fullmatch("[0-9a-f]{16}", session):
        raise CaptureError("Invalid screenshot session.")
    if not _LOCK.acquire(blocking=False):
        raise CaptureError("Another screenshot is in progress.")
    try:
        started = time.monotonic()
        ident = secrets.randbelow(0xffffffff) + 1
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
            peer.bind(_PC)
            peer.connect(_PS3)
            frame = _receive(peer, session.encode("ascii"), ident, started)
        result = _png(*frame)
        if time.monotonic() - started > 25.0:
            raise CaptureError("Screenshot transfer timed out.")
        return result
    except OSError:
        raise CaptureError("Dedicated screenshot link unavailable.") from None
    finally:
        _LOCK.release()
