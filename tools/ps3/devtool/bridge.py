"""Barony's fixed-peer telemetry and command protocol. No shell access."""
from collections import deque
from datetime import datetime
import json
import math
from pathlib import Path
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
MIB = 1024 * 1024
# Label, address space, advisory warning in MiB, measured payload.
# Untracked XDR includes free space inside the game's allocator.
POOLS = {
    "images": ("UI images", "XDR", 15, "Interface image pixels, 12 MiB target and 20 MiB cap"),
    "text": ("UI text", "XDR", 6, "Rendered text pixels, 4 MiB target and 8 MiB cap"),
    "names": ("UI metadata", "XDR", 4, "Estimated image and text cache objects, keys and map overhead"),
    "voxels": ("Voxel models", "XDR", 22, "Packed model data and slots within a 24 MiB budget"),
    "entities": ("Entities", "XDR", 12, "Entity objects, excluding linked allocations"),
    "stats": ("Character stats", "XDR", 6, "Stat objects, excluding linked allocations"),
    "map": ("Map tiles", "XDR", 2, "Current map tile array"),
    "spells": ("Spell indicators", "XDR", 2, "Live area indicator pixels"),
    "audio": ("Sound effects", "XDR", None, "PCM buffer reserved for sound effects"),
    "saves": ("Save service", "XDR", None, "Workspace reserved for PS3 profile reads and writes"),
    "other": ("Other XDR", "XDR", None, "Estimated remainder including heap slack, executable, stacks and untracked data"),
    "rimages": ("UI image textures", "RSX", 15, "Interface textures, 12 MiB target and 20 MiB cap"),
    "rtext": ("UI text textures", "RSX", 6, "Text textures, 4 MiB target and 8 MiB cap"),
    "rother": ("Other textures", "RSX", 96, "Remaining texture bytes including render targets and pending frees"),
}
XDR_COUNTERS = {k for k, spec in POOLS.items() if spec[1] == "XDR" and k != "other"}
DEFAULT_LIMITS = {k: mib * MIB if mib else None for k, (_, _, mib, _) in POOLS.items()}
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


def worker_sample(raw):
    """Each console interval is self-contained, even after a lost datagram."""
    fields = ("us", "frames", "view", "roof", "wait", "peak", "jobs", "missed")
    if not isinstance(raw, dict) or not all(uint(raw.get(k)) for k in fields):
        return
    us, frames, view, roof, wait, peak, jobs, missed = (raw[k] for k in fields)
    voxel = raw.get("voxel", 0)  # Earlier workers only handle visibility and roofs.
    if not uint(voxel) or not us or not frames or wait > us:
        return
    total = view + roof + voxel
    if total > us or peak > max(view, roof, voxel) or (not jobs and total):
        return
    return dict(busy=100*total/us, visibility=100*view/us, roof=100*roof/us, voxel=100*voxel/us,
                wait_us=wait/frames, peak_us=peak, jobs=jobs, missed=missed)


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
    worker = worker_sample(obj.get("spu"))
    if worker is not None:
        result["spu"] = worker
    raw = obj.get("pools")
    if isinstance(raw, dict):
        pools = {k: raw[k] for k in POOLS if k not in ("other", "rother") and uint(raw.get(k), 256 * MIB)}
        if XDR_COUNTERS <= pools.keys() and 0 < result["xdr_total"] <= 256 * MIB:
            used = result["xdr_total"] - result["xdr_free"]
            tracked = sum(pools[k] for k in XDR_COUNTERS)
            if tracked <= used:
                pools["other"] = used - tracked
        total = result.get("textures")
        if ("rimages" in pools and "rtext" in pools and uint(total, 256 * MIB)
                and pools["rimages"] + pools["rtext"] <= total <= result.get("rsx_total", 256 * MIB)):
            pools["rother"] = total - pools["rimages"] - pools["rtext"]
        if pools:
            result["pools"] = pools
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
        self.limits = DEFAULT_LIMITS.copy()
        self.reset_memory()

    def load_limits(self, path=Path(__file__).with_name("pool_limits.json")):
        # Read once before the first sample. No file I/O in the receive loop.
        self.limits = DEFAULT_LIMITS.copy()
        try:
            values = json.loads(path.read_text(encoding="utf-8-sig"))
            if not isinstance(values, dict):
                raise ValueError("expected an object")
            changes = {}
            for key, mib in values.items():
                if key not in POOLS:
                    raise ValueError(f"unknown pool {key!r}")
                if mib is not None and (type(mib) not in (float, int) or not 1/MIB <= mib <= 256):
                    raise ValueError(f"{key} needs a MiB value from 1 byte to 256 MiB or null")
                changes[key] = round(mib * MIB) if mib is not None else None
            self.limits.update(changes)
        except FileNotFoundError:
            return
        except (OSError, ValueError, RecursionError) as exc:
            self.log("warn", f"Ignored pool_limits.json · {str(exc)[:160]} · using default warnings")

    def reset_memory(self):
        self.memory_floor = None
        self.xdr_low = None
        self.low_samples = 0
        self.warning_level = 0
        self.pools = []
        self.pool_peak = {}
        self.pool_floor = None
        self.pool_entry = {}
        self.pool_hits = {}
        self.pool_alerts = set()

    def record_pools(self, msg, now, floor, location):
        # Build new rows for each snapshot so HTTP can serialize the previous
        # sample outside the lock. Missing counters never look like zeroes.
        values = msg.pop("pools", {})
        self.pools = []
        if floor != self.pool_floor:
            self.pool_floor = floor
            self.pool_entry.clear()
            self.pool_hits.clear()
        if now - self.received >= STATS_GAP_SECONDS:
            self.pool_hits.clear()
        if floor and values and not self.pool_entry:
            self.log_pools(location, msg["frame"], values)
        for key, (label, space, _, detail) in POOLS.items():
            if key not in values:
                self.pool_hits.pop(key, None)
                continue
            size = values[key]
            peak = self.pool_peak[key] = max(self.pool_peak.get(key, 0), size)
            delta = size - self.pool_entry.setdefault(key, size) if floor else None
            limit = self.limits[key]
            if floor and limit and size >= limit:
                hits = self.pool_hits[key] = min(3, self.pool_hits.get(key, 0) + 1)
                if hits == 3 and key not in self.pool_alerts:
                    self.pool_alerts.add(key)
                    self.log("warn", f"Pool · {space} {label} ({key}) · {location} · frame {msg['frame']} · "
                             f"{size / MIB:.2f} MiB ({size} bytes) ≥ {limit / MIB:g} MiB")
            else:
                self.pool_hits.pop(key, None)
                if limit and size * 10 < limit * 9:
                    self.pool_alerts.discard(key)
            self.pools.append(dict(id=key, label=label, space=space, bytes=size, peak=peak,
                                   delta=delta, warn=limit, alert=key in self.pool_alerts, detail=detail))

    def log_pools(self, location, frame, values):
        sizes = " ".join(f"{k}={size}" for k, size in values.items())
        self.log("system", f"Pools · {location} · frame {frame} · bytes · {sizes}")

    def record_memory(self, msg, now):
        playing = msg["state"] in ("playing", "paused") and msg["level"] >= 0
        floor = (msg["level"], msg.get("secret", False), msg["seed"]) if playing else None
        location = msg["state"]
        if playing:
            location = f"{msg['map']} · level {msg['level']}" + (" secret" if floor[1] else "")
        first_pools = playing and (self.pool_floor != floor or not self.pool_entry)
        self.record_pools(msg, now, floor, location)
        # LV2 reports free user pages. Ignore unsupported/placeholder counters.
        if msg["xdr_total"] < 12 * MIB:
            self.low_samples = 0
            return
        free = msg["xdr_free"]
        severity = 2 if free <= 5 * MIB else 1 if free <= 12 * MIB else 0
        alert = severity > self.warning_level
        changed = playing and floor != self.memory_floor
        if not playing or changed or now - self.received >= STATS_GAP_SECONDS:
            self.low_samples = 0
        if msg["state"] == "menu":
            self.memory_floor = None
        if playing:
            self.memory_floor = floor
            if self.xdr_low is not None and free <= self.xdr_low - 8 * MIB:
                self.low_samples += 1
            else:
                self.low_samples = 0
        if not (changed or alert or self.low_samples >= 3):
            return

        # Coalesce coincident floor and warning events. Rebounds cannot
        # re-arm an alert or make a previous low look like a new one.
        self.low_samples = 0
        self.warning_level = max(self.warning_level, severity)
        if playing:
            self.xdr_low = free if self.xdr_low is None else min(self.xdr_low, free)
        reason = "Floor" if changed else "New low"
        if alert:
            reason = "Critical XDR (≤5 MiB)" if severity == 2 else "Low XDR (≤12 MiB)"
        rsx = f"{msg['rsx_used'] / MIB:.2f} MiB" if "rsx_used" in msg else "unavailable"
        self.log("warn" if alert else "system",
                 f"{reason} · {location} · frame {msg['frame']} · "
                 f"XDR free {free / MIB:.2f} MiB ({free} bytes) · RSX used {rsx}")
        if self.pools and not first_pools:
            self.log_pools(location, msg["frame"], {row["id"]: row["bytes"] for row in self.pools})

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
                self.reset_memory()
                self.log("system", f"Session {session} started")
            if seq in self.seqs:
                return
            self.seqs.append(seq)
            if kind == "stats":
                if seq <= self.stats.get("seq", 0):
                    return
                self.record_memory(msg, now)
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
                        pools=self.pools,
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
    with bridge.lock:
        bridge.load_limits()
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
