"""Synthetic smoke and hour traces for the postprocessor only."""
import base64
import json
from pathlib import Path
import tempfile
import unittest

from soak_trace import report
from summary import FRAME


def fixture(folder, full=False):
    count, samples, span = (12, 10, 30000) if full else (2, 3, 5000)
    scenario = "soak" if full else "soaksmoke"
    identity = dict(run="test", build="fixture", scenario=scenario, seed=371970)
    lines = [f"BNY_METRICS 1 test start fixture {scenario} 371970 0 1280 720 200000 100000 50000 2000 test"]
    events = []
    frame = ran = lost = 0

    def advance(phase, ticks=1, us=20000):
        nonlocal frame, ran
        frame += 1
        ran += ticks
        block = FRAME.pack(phase, us, 10, ran, 2, 30, 0, 0, 0, 100, 120, 2300, 90000)
        lines.append(f"BNY_METRICS 1 test frames {frame} " + base64.urlsafe_b64encode(block).decode())

    def log(stage, extra=""):
        if stage not in ("progress", "soak_ready"):
            advance(1)
        detail = f"fr={frame} ran={ran} lost={lost}" + extra
        events.append(dict(identity, stage=stage, tick=ran, detail=detail, result="PASS"))
        lines.append("BNY " + json.dumps(events[-1]))

    log("first_frame")
    log("title")
    for i in range(count):
        for stage in ("menu", "lobby", "character"):
            log(stage)
        advance(7, 5, 2000000)
        lost += 95
        for stage in ("start_map", "soak_inventory", "soak_closed", "soak_pause", "soak_resume"):
            log(stage)
        for n in range(samples):
            for _ in range(span // 100):
                advance(2, 5, 100000)
            lost += 1
            log("progress", " event=soak_sample")
        log("soak_ready", f" cy={i} active={samples * span} legs=4 dist10=1800")
        lost += 2
        log("soak_leave")
    for stage in ("menu", "lobby", "reload", "quit_request"):
        log(stage)
    lines.append(f"BNY_METRICS 1 test end {frame} 0")
    assessment = dict(identity, environment="DEX", status="PASS", events=events)
    active = samples * span * count
    timing = dict(executed=ran, discarded=lost, movement_ticks=active // 20,
                  movement_discarded=samples * count, movement_tps=50)
    soak = dict(cycles=count, frame_count=frame, active_ms=active, corridor_legs=count * 4,
                distance=count * 180, timing=timing)
    for name, data in (("assessment", assessment), ("soak", soak), ("build", identity)):
        (folder / f"{name}.json").write_text(json.dumps(data))
    (folder / "tty.log").write_text("\n".join(lines))
    return assessment, soak, lines


class Trace(unittest.TestCase):
    def test_duration_and_groups(self):
        for full in (False, True):
            with self.subTest(full=full), tempfile.TemporaryDirectory() as tmp:
                folder = Path(tmp)
                _, soak, _ = fixture(folder, full)
                data = report(folder)
                count = 12 if full else 2
                self.assertEqual(len(data["intervals"]), count)
                self.assertEqual(data["movement"]["seconds"], 3600 if full else 30)
                self.assertEqual(data["movement"]["ticks_per_second"], 50)
                self.assertEqual(data["capture_us"], {"start_map": 2000000 * count})
                self.assertEqual(data["discarded"]["start_map"], 95 * count)
                self.assertEqual(data["discarded"]["movement"], 120 if full else 6)
                self.assertEqual(data["discarded"]["navigation_exit"], 2 * count)
                self.assertEqual(sum(data["discarded"].values()), soak["timing"]["discarded"])

    def test_missing_changed_or_inconsistent(self):
        for fault in ("failed", "different", "changed", "reset", "missing", "repeated",
                      "lost", "rate", "distance"):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as tmp:
                folder = Path(tmp)
                assessment, soak, lines = fixture(folder)
                if fault == "failed":
                    assessment["status"] = "FAIL"
                elif fault == "different":
                    assessment["run"] = "other"
                elif fault == "changed":
                    assessment["events"].pop()
                elif fault in ("lost", "rate", "distance"):
                    if fault == "lost":
                        soak["timing"]["discarded"] -= 1
                    elif fault == "rate":
                        soak["timing"]["movement_tps"] += 1
                    else:
                        soak["distance"] -= 1
                else:
                    rows = assessment["events"]
                    pos = next(i for i, e in enumerate(rows) if e["stage"] == "soak_ready")
                    index = lines.index("BNY " + json.dumps(rows[pos]))
                    if fault == "reset":
                        rows[pos]["detail"] = rows[pos]["detail"].replace("fr=", "fr=0 old=")
                        lines[index] = "BNY " + json.dumps(rows[pos])
                    elif fault == "missing":
                        lines.pop(index)
                        rows.pop(pos)
                    else:
                        lines.insert(index, lines[index])
                        rows.insert(pos, rows[pos])
                (folder / "assessment.json").write_text(json.dumps(assessment))
                (folder / "soak.json").write_text(json.dumps(soak))
                (folder / "tty.log").write_text("\n".join(lines))
                with self.assertRaises(ValueError):
                    report(folder)


if __name__ == "__main__":
    unittest.main()
