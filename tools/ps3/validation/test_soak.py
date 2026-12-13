"""Synthetic soak checker regressions. These do not replace a timed run."""
import base64
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from host import check_soak as soak
from host import soak_report


def trace(profile, scenario="soak"):
    count, duration, step = soak.LIMITS[scenario]
    info = dict(run="test", scenario=scenario, build="example", seed=371970)
    ms = 0
    rows = []
    keys = dict(info, scenario="new", result="PASS", assigned=1, pad=1, paused=0, hp=40,
                game_key=info["seed"], **{"class": 0})

    def emit(stage, **fields):
        rows.append(dict(keys, milestone=stage, tick=ms // 20, ms=ms, **fields))

    for name in ("start", "first_frame", "title"):
        emit(name)
    (profile / "savegames").mkdir()
    floor = dict(level=1, map_seed=784521445, tiles_fnv1a=3801358116)
    world = dict(level=0, map_seed=0, tiles_fnv1a=3999251325)
    for cycle in range(count):
        for name in ("menu", "lobby", "character"):
            emit(name)
        emit("start_map", **world)
        state = dict(cy=cycle, slot=cycle, shoot=1, active=0, nm=0, gap=20, dist10=0, legs=0)
        emit("soak_inventory", **world, **dict(state, shoot=0))
        emit("soak_closed", **world, **state)
        emit("soak_pause", paused=1, **world, **state)
        emit("soak_resume", **world, **state)
        for active in range(step, duration + 1, step):
            ms += step
            state.update(active=active, nm=active // 20, dist10=active // 3, legs=active // 1000)
            emit("soak_sample", **world, **state)
        emit("soak_ready", **world, **state, private_bytes=1000 + cycle)
        nav = dict(origin=0, descents=0, samples=0, doors=0, target_uid=42, tooltip_uid=42,
                   distance=0, turns=0, replans=0, largest_step=1)
        for stage in ("walk_start", "walk_switch", "walk_powered"):
            emit(stage, **world, **nav)
        nav.update(distance=100, turns=2, samples=100, replans=1)
        emit("walk_ladder", **world, **nav)
        emit("walk_floor", **floor, **dict(nav, descents=1))
        emit("soak_save", **floor, **state)
        emit("soak_leave", **floor, **state, paused=1)
        slot = dict(magic_cookie="BARONYJSONSAVE", game_version=502, gamekey=info["seed"],
                    dungeon_lvl=1, mapseed=floor["map_seed"], players=[dict(stats=dict(HP=40))])
        (profile / "savegames" / f"savegame{cycle}.baronysave").write_text(json.dumps(slot))
    emit("menu")
    emit("lobby")
    emit("reload", cy=count, slot=0, **floor)
    emit("quit_request")
    return rows, info


class Soak(unittest.TestCase):
    def test_rolling_host_memory_and_slot_totals(self):
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            rows, info = trace(folder)
            for row in rows:
                if row["milestone"] == "soak_sample":
                    row["private_bytes"] = 990 + row["cy"] + row["active"] // 30000
                if "private_bytes" in row:
                    row["working_set_bytes"] = 2 * row["private_bytes"]
            evidence = soak.verify(rows, info, folder)
            summary = soak_report.summarize(rows, folder, info, evidence)
            self.assertEqual(summary["status"], "VERIFIED")
            self.assertEqual((summary["warm_growth_bytes"], summary["warm_working_set_growth_bytes"]), (7, 14))
            self.assertEqual((summary["warm_active_change_median"], summary["warm_working_set_change_median"]), (9, 18))
            self.assertEqual((summary["transitions"], summary["slots"], summary["legs"]), (12, 12, 3600))
            self.assertEqual(summary["total_slot_bytes"],
                             sum(p.stat().st_size for p in (folder / "savegames").iterdir()))
            self.assertEqual(summary["movement_intervals"][-1]["rolling_private_median"], 1010)
            live = soak_report.summarize(rows[:next(i for i, row in enumerate(rows)
                                                     if row["milestone"] == "soak_ready")], folder, info)
            self.assertEqual((live["status"], live["slots"], live["ongoing"]["active_ms"]),
                             ("INCOMPLETE", 0, 300000))
            with self.assertRaises(RuntimeError):
                soak_report.summarize(rows, folder, info, dict(evidence, slots=[]))
            next(row for row in rows if row["milestone"] == "soak_sample")["private_bytes"] = 0
            with self.assertRaises(RuntimeError):
                soak_report.summarize(rows, folder, info, evidence)

    def test_full(self):
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            result = soak.verify(*trace(folder), folder)
            self.assertEqual((result["active_ms"], result["cycles"]), (3600000, 12))
            self.assertEqual(result["warm_growth_bytes"], 7)

    def test_smoke_cannot_replace_soak(self):
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            rows, info = trace(folder, "soaksmoke")
            self.assertEqual(soak.verify(rows, info, folder)["active_ms"], 30000)
            with self.assertRaises(RuntimeError):
                soak.verify(rows, dict(info, scenario="soak"), folder)

    def test_stale_stall_or_missing_gameplay(self):
        for stage, field, value in (
                ("menu", "run", "old"), ("soak_inventory", "shoot", 1),
                ("soak_pause", "paused", 0), ("soak_sample", "active", 1),
                ("soak_sample", "ms", 29990), ("soak_sample", "legs", 0),
                ("soak_sample", "gap", 2010), ("soak_sample", "tick", 0),
                ("soak_sample", "dist10", 0), ("soak_sample", "assigned", 0),
                ("walk_ladder", "tooltip_uid", 0), ("soak_save", "slot", 3),
                ("soak_leave", "level", 0), ("reload", "slot", 1)):
            with self.subTest(stage=stage, field=field), tempfile.TemporaryDirectory() as path:
                folder = Path(path)
                rows, info = trace(folder)
                next(e for e in rows if e["milestone"] == stage)[field] = value
                with self.assertRaises(RuntimeError):
                    soak.verify(rows, info, folder)

    def test_missing_asset(self):
        soak.resource_checks("Could not open '/models/creatures/rat/limbs.txt'")
        with self.assertRaises(RuntimeError):
            soak.resource_checks("failed to load images/ui/thing.png")

    def test_debug_transport(self):
        with tempfile.TemporaryDirectory() as path:
            folder = Path(path)
            profile = folder / "profile"
            profile.mkdir()
            events, info = trace(profile)
            for key in range(12):
                raw = (profile / "savegames" / f"savegame{key}.baronysave").read_bytes()
                head = struct.pack("<4sIIQI", b"BNY1", key, 1, 1234, len(raw))
                (profile / f"P{key:03}A.BIN").write_bytes(
                    head + struct.pack("<I", zlib.crc32(head + raw)) + raw)
            lines = ["BNY_METRICS 1 test start example soak 371970 0 1280 720 200000 100000 50000 2000 test"]
            rows = []
            for frame, e in enumerate(events[1:], 1):
                name = e["milestone"]
                state = dict(ms=e["ms"], synthetic=1, paused=e["paused"], assigned=1,
                             fr=frame, ran=e["tick"], lost=0)
                if "level" in e:
                    state.update(level=e["level"], key=371970, hp=40, tiles=e["tiles_fnv1a"],
                                 mapseed=e["map_seed"])
                    state["class"] = 0
                if name.startswith("walk_"):
                    state.update(uid=42, tip=42, down=e["descents"], doors=e["doors"], plans=e["replans"],
                                 dist=e["distance"] * 10, turn=e["turns"] * 100, samples=e["samples"], step=100)
                    state["from"] = e["origin"]
                if name.startswith("soak_") or name == "reload":
                    for field in ("cy", "slot", "active", "nm", "legs", "gap", "dist10", "shoot"):
                        state[field] = e.get(field, 0)
                if name in soak.EXTRA:
                    state["event"] = name
                    name = "progress"
                detail = " ".join(f"{k}={v}" for k, v in state.items())
                self.assertLess(len(detail), 320)
                rows.append(dict(info, stage=name, tick=e["tick"], detail=detail, result="PASS"))
                if name == "soak_ready":
                    rows.append(dict(info, stage="progress", tick=e["tick"], result="PASS",
                                     detail="available=90000 errors=0"))
                data = struct.pack(">IQQ10I", 2, max(1, (e["ms"] - events[frame-1]["ms"]) * 1000),
                                   0, e["tick"], 2, 30, 0, 0, 0, 50, 100, 2000, 90000)
                lines.append(f"BNY_METRICS 1 test frames {frame} " + base64.urlsafe_b64encode(data).decode())
            lines.append(f"BNY_METRICS 1 test end {frame} 0")
            (folder / "tty.log").write_text("\n".join(lines))

            def fields(row):
                return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", row["detail"])}
            with redirect_stdout(io.StringIO()):
                soak.check(folder, info, rows, fields)
            metrics = json.loads((folder / "soak.json").read_text())
            self.assertEqual(metrics["timing"]["movement_ticks"], 180000)
            last = next(row for row in rows if row["stage"] == "quit_request")
            last["detail"] = last["detail"].replace(" lost=0", "")
            with self.assertRaises(RuntimeError):
                soak.check(folder, info, rows, fields)

    def test_cumulative_ticks(self):
        frames = [SimpleNamespace(tick=5, tick_delta=0, dt=1000),
                  SimpleNamespace(tick=7, tick_delta=2, dt=40000)]
        events = [dict(milestone="soak_resume", tick=5, fr=1, ran=9, lost=1),
                  dict(milestone="soak_sample", tick=7, fr=2, ran=11, lost=4)]
        result = soak.timing(events, frames, True)
        self.assertEqual((result["movement_tps"], result["movement_discarded"]), (50, 3))
        for key, value in (("fr", 3), ("lost", 0), ("ran", 10)):
            with self.assertRaises(RuntimeError):
                soak.timing([events[0], dict(events[1], **{key: value})], frames, True)
        with self.assertRaises(RuntimeError):
            soak.timing([dict(milestone="soak_sample")], frames, True)


if __name__ == "__main__":
    unittest.main()
