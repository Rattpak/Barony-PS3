"""Barony's fixed-peer telemetry and command protocol. No shell access."""
from collections import deque
from datetime import datetime
import json
import math
import re
import secrets
import socket
import threading
import time

PC = ("10.1.1.1", 57169)
PS3 = ("10.1.1.2", 57168)
MAX_UINT = (1 << 32) - 1
SESSION = re.compile(r"[a-f0-9]{16}")
STATES = ("starting", "loading", "menu", "playing", "paused")
FRAME_HITCH_MS = 100.0
STATS_GAP_SECONDS = 3.0
COMMANDS = {
    "/status": "Game status",
    "/xmb": "Quit Barony and return to XMB",
    "/showfps": "Toggle FPS",
    "/showgametimer": "Toggle timer",
    "/nolightflicker": "Toggle flicker",
    "/hidestatusicons": "Toggle status icons",
    "/colorblind": "Toggle colorblind mode",
    "/muteping": "Toggle ping sound",
    "/fps": "Frame limit",
    "/fov": "Field of view",
    "/crosshair": "Crosshair style",
    "/cheats": "Local cheats (0 off, 1 on)",
    "/god": "Toggle god mode",
    "/buddha": "Toggle Buddha mode",
    "/noclip": "Toggle noclip",
    "/heal": "Restore health",
    "/mana": "Restore mana",
    "/levelup": "Level up",
}
RANGES = {"/fps": (30, 60), "/fov": (40, 100), "/crosshair": (0, 11), "/cheats": (0, 1)}
CHEATS = ("/god", "/buddha", "/noclip", "/heal", "/mana", "/levelup")


def validate(command):
    if not isinstance(command, str) or len(command) > 96 or not command.isascii():
        raise ValueError("Enter one ASCII game command (up to 96 characters).")
    name, space, value = command.partition(" ")
    if name not in COMMANDS:
        raise ValueError("Choose a supported Barony command.")
    if name in RANGES:
        lo, hi = RANGES[name]
        if not re.fullmatch(r"0|[1-9][0-9]{0,2}", value) or not lo <= int(value) <= hi:
            raise ValueError(f"Use {name} followed by one number from {lo} to {hi}.")
    elif space:
        raise ValueError(f"{name} takes no arguments.")
    return name


def uint(value, maximum=MAX_UINT):
    return type(value) is int and 0 <= value <= maximum


def parse(data):
    """Only admit bounded, typed fields from a single protocol-v1 datagram."""
    if not 0 < len(data) < 1300:
        return
    try:
        obj = json.loads(data.decode("utf-8"))
    except (ValueError, RecursionError):
        return
    if not isinstance(obj, dict) or type(obj.get("v")) is not int or obj["v"] != 1:
        return
    session, seq, kind = obj.get("session"), obj.get("seq"), obj.get("type")
    if not isinstance(session, str) or not SESSION.fullmatch(session) or not uint(seq) or seq == 0:
        return
    if kind in ("log", "reply"):
        if not isinstance(obj.get("text"), str):
            return
        if kind == "reply" and (not uint(obj.get("id")) or not obj["id"] or type(obj.get("ok")) is not bool):
            return
        return obj
    if kind != "stats" or obj.get("state") not in STATES or not isinstance(obj.get("map"), str):
        return
    if type(obj.get("level")) is not int or not -1 <= obj["level"] <= MAX_UINT:
        return
    for key in ("fps", "ms", "max_ms"):
        x = obj.get(key)
        if type(x) not in (int, float) or not 0 <= x <= 1e12 or not math.isfinite(x):
            return
    if not all(uint(obj.get(k)) for k in ("frame", "drops", "seed", "xdr_free", "xdr_total")):
        return
    if obj["xdr_free"] > obj["xdr_total"]:
        return
    result = {k: obj[k] for k in ("session", "seq", "type", "state", "map", "level", "fps",
                                  "ms", "max_ms", "frame", "drops", "seed", "xdr_free", "xdr_total")}
    for key in ("ticks", "draws", "triangles", "uploads", "waits", "textures", "rsx_used",
                "rsx_total", "spu_jobs", "wait_us"):
        if uint(obj.get(key), (1 << 64) - 1):
            result[key] = obj[key]
    for key in ("hp", "max_hp", "mp", "max_mp"):
        if type(obj.get(key)) is int and -(1 << 31) <= obj[key] <= MAX_UINT:
            result[key] = obj[key]
    for key in ("secret", "cheats", "cheats_control", "screenshot", "xmb"):
        if type(obj.get(key)) in (int, bool) and obj[key] in (0, 1):
            result[key] = bool(obj[key])
    if isinstance(obj.get("region"), str):
        result["region"] = obj["region"]
    if obj.get("build") in ("development", "standalone"):
        result["build"] = obj["build"]
    return result


class Bridge:
    def __init__(self, demo=False):
        self.demo = demo
        self.lock = threading.RLock()
        self.send = None
        self.error = ""
        self.stats = {}
        self.received = self.sent = -math.inf
        self.history = deque(maxlen=5000)
        self.results = deque(maxlen=20)
        self.samples = deque(maxlen=1200)
        self.hitches = deque(maxlen=128)
        self.hitch_count = 0
        self.pending = {}
        self.counter = 0
        self.command_id = secrets.randbelow(MAX_UINT) + 1
        self.retired = deque(maxlen=16)
        self.seqs = deque(maxlen=512)
        self.session = None

    def log(self, kind, text, ident=None):
        # Export each event as a single row, including multi-line game messages.
        line = re.sub(r"[\x00-\x1f\x7f-\x9f\ud800-\udfff]+", " ", text).strip()
        if not line:
            return
        self.counter += 1
        self.history.append({"n": self.counter, "time": datetime.now().isoformat(timespec="milliseconds"),
                             "kind": kind, "text": line, "id": ident})
        if ident is not None and kind != "sent":
            self.results.append(self.history[-1])

    def expire(self, now, reset=False):
        for ident, (deadline, command) in list(self.pending.items()):
            if reset or now >= deadline:
                reason = "Session ended" if reset else "No reply in 5 seconds"
                self.log("timeout", f"{reason} · {command} · not retried", ident)
                del self.pending[ident]

    def detect_hitch(self, msg, now):
        # A frame interval is measured on the console. An arrival gap is only
        # evidence of missing telemetry until a fresh same-session sample arrives.
        measured = msg["state"] == "playing" and msg["max_ms"] > FRAME_HITCH_MS
        gap = now - self.received if self.stats else 0
        if not measured and gap < STATS_GAP_SECONDS:
            return
        parts = []
        if measured:
            parts.append(f"Slowest frame {msg['max_ms']:.3f} ms")
        if gap >= STATS_GAP_SECONDS:
            reason = "link delay possible" if measured else "possible hitch or link interruption"
            parts.append(f"Telemetry gap {gap:.3f} s ({reason})")
        state = msg["state"]
        if self.stats and self.stats["state"] != state:
            state = f"{self.stats['state']} → {state}"
        parts.extend((state, f"sample ending at frame {msg['frame']}"))
        if msg["map"]:
            parts.append(msg["map"])
        if msg["level"] >= 0:
            parts.append(f"level {msg['level']}")
        parts.append(f"drops {msg['drops']}")
        self.log("hitch", " · ".join(parts))
        row = self.history[-1]
        # Count one incident when both conditions hold. Never use the duration
        # between PC arrivals as a measured PS3 frame time.
        self.hitch_count += 1
        self.hitches.append((now, dict(time=row["time"], text=row["text"], frame=msg["frame"],
                                       kind="frame" if measured else "gap",
                                       ms=float(msg["max_ms"]) if measured else round(gap * 1000.0, 3))))

    def receive(self, data, peer, now=None):
        if peer != PS3:
            return
        msg = parse(data)
        if not msg:
            return
        now = time.monotonic() if now is None else now
        with self.lock:
            kind, session, seq = msg["type"], msg["session"], msg["seq"]
            self.expire(now)
            if session != self.session:
                # Boot messages can arrive before the first half-second frame sample.
                if session in self.retired or kind == "reply" or (kind == "log" and self.online(now)):
                    return
                if self.session:
                    self.retired.append(self.session)
                    self.expire(now, reset=True)
                self.session = session
                self.stats = {}
                self.received = -math.inf
                self.seqs.clear()
                self.samples.clear()
                self.hitches.clear()
                self.hitch_count = 0
                self.log("system", f"Session {session} started")
            if seq in self.seqs:
                return
            self.seqs.append(seq)
            if kind == "stats":
                if seq <= self.stats.get("seq", 0):
                    return
                self.detect_hitch(msg, now)
                frames = msg["frame"] - self.stats.get("frame", 0)
                if frames > 0:
                    for key in ("draws", "triangles", "uploads", "waits", "wait_us"):
                        if key in self.stats and key in msg and msg[key] >= self.stats[key]:
                            msg[key + "_per_frame"] = (msg[key] - self.stats[key]) / frames
                self.stats, self.received = msg, now
                self.samples.append((now, msg["fps"]))
            elif kind == "log":
                self.log("game", msg["text"])
            elif msg["id"] in self.pending:
                _, command = self.pending.pop(msg["id"])
                self.log("ok" if msg["ok"] else "error", f"{command} · {msg['text']}", msg["id"])

    def online(self, now):
        return self.send is not None and now - self.received < STATS_GAP_SECONDS

    def command(self, session, command):
        name = validate(command)
        with self.lock:
            now = time.monotonic()
            self.expire(now)
            if not self.online(now) or session != self.session:
                raise ValueError("Wait for a live session before sending.")
            if name != "/status" and self.stats["state"] in ("starting", "loading"):
                raise ValueError("Only /status is available during startup and loading.")
            if name == "/xmb" and not self.stats.get("xmb"):
                raise ValueError("Return to XMB requires Barony PS3 1.04 or later.")
            if name == "/cheats" and not self.stats.get("cheats_control"):
                raise ValueError("Local cheat control is unavailable in this session.")
            if name in CHEATS and not (self.stats.get("cheats") and self.stats.get("hp", 0) > 0
                                      and self.stats["state"] == "playing"):
                raise ValueError("Requires cheats enabled and a living player in game.")
            if now - self.sent < 0.25 or len(self.pending) >= 8:
                raise ValueError("Wait a moment before issuing another command.")
            ident = self.command_id
            self.command_id = ident % MAX_UINT + 1
            wire = f"CMD {session} {ident} {command}".encode("ascii")
            try:
                self.send(wire)
            except OSError as exc:
                raise ValueError("Could not send on the dedicated adapter.") from exc
            self.sent = now
            self.pending[ident] = (now + 5, command)
            self.log("sent", command, ident)
            return ident

    def snapshot(self, after):
        with self.lock:
            now = time.monotonic()
            self.expire(now)
            events = [row for row in self.history if row["n"] > after][-500:]
            return dict(demo=self.demo, online=self.online(now), error=self.error, stats=self.stats,
                        age=round(now - self.received, 2) if self.stats else None,
                        events=events, cursor=self.counter, pending=list(self.pending), results=list(self.results),
                        hitch_count=self.hitch_count,
                        hitches=[dict(record, age=round(max(0.0, now - t), 3)) for t, record in self.hitches],
                        samples=[[round(now - t, 2), fps] for t, fps in self.samples if now - t <= 60])

    def export(self):
        with self.lock:
            source = "SIMULATED" if self.demo else "PS3 10.1.1.2"
            lines = [f"Barony • {source} • {len(self.history)} most recent events"]
            for row in self.history:
                tag = f" #{row['id']}" if row["id"] else ""
                lines.append(f"{row['time']} {row['kind'].upper()}{tag}  {row['text']}")
            return ("\n".join(lines) + "\n").encode("utf-8")


def live(bridge, stop):
    """The dedicated adapter is mandatory. Never bind a wildcard or discover peers."""
    while not stop.is_set():
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
                udp.bind(PC)
                udp.settimeout(0.2)
                with bridge.lock:
                    bridge.error = ""
                    bridge.send = lambda wire: udp.sendto(wire, PS3)
                heartbeat = 0
                while not stop.is_set():
                    now = time.monotonic()
                    if now >= heartbeat:
                        udp.sendto(b"HELLO 1", PS3)
                        heartbeat = now + 1
                    try:
                        data, peer = udp.recvfrom(65535)
                    except (socket.timeout, ConnectionResetError):
                        continue
                    bridge.receive(data, peer)
        except OSError as exc:
            with bridge.lock:
                bridge.send = None
                bridge.error = f"Dedicated adapter unavailable ({exc.errno}). Retrying 10.1.1.1:57169."
            stop.wait(3)
