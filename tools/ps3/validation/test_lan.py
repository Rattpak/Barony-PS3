"""Synthetic trace checks only. No console, network calls or private data."""
import importlib.util
import io
from contextlib import redirect_stdout
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

source = Path(__file__).resolve().parents[1] / "host/check_lan.py"
spec = importlib.util.spec_from_file_location("check_lan", source)
lan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lan)


def fixture(role, dex):
    info = dict(run="target" if dex else "pc", seed=371970, build="fixture", scenario=role)
    events = []
    for name in lan.stages(role):
        event = dict(info, result="PASS")
        peer = int(name != "lan_recovered")
        state = dict(slot=int(role == "lan-client"), peer=peer, localpad=1, direct=1,
                     paused=0, level=int(name != "lan_start"))
        if dex:
            fields = dict(state, synthetic=1, key=371970, w=40, h=40, tiles=12345, mapseed=784521445)
            event.update(stage=name, detail=" ".join(f"{k}={v}" for k, v in fields.items()))
        else:
            event.update(state, milestone=name, pad=1, game_key=371970, map_width=40,
                         map_height=40, tiles_fnv1a=12345, map_seed=784521445)
        events.append(event)
    return info, events


class DirectLanTests(unittest.TestCase):
    def test_roles(self):
        for role in ("lan-host", "lan-client"):
            for dex in (False, True):
                info, rows = fixture(role, dex)
                self.assertEqual(lan.verify(rows, info, dex)["mapseed"], 784521445)

    def test_wrong_peer_or_stale_input(self):
        for key in ("localpad", "direct", "peer", "seed", "run", "pad", "map_seed"):
            info, rows = fixture("lan-client", False)
            next(row for row in rows if row["milestone"] == "lan_floor")[key] = 0
            with self.assertRaises(ValueError):
                lan.verify(rows, info, False)

    def test_recovery_required(self):
        info, rows = fixture("lan-host", True)
        with self.assertRaises(ValueError):
            lan.verify([row for row in rows if row["stage"] != "lan_recovered"], info, True)

    def test_pair(self):
        with TemporaryDirectory() as tmp:
            target = Path(tmp) / "target"
            workstation = Path(tmp) / "pc"
            target.mkdir()
            (workstation / "profile").mkdir(parents=True)
            info, rows = fixture("lan-client", True)
            (target / "build.json").write_text(json.dumps(info))
            (target / "content.json").write_text(json.dumps(dict(content_sha256="same")))
            (target / "tty.log").write_text("".join("BNY " + json.dumps(r) + "\n" for r in rows))
            info, rows = fixture("lan-host", False)
            info.update(target_run="target", result="PASS", content_sha256="same")
            (workstation / "lan.json").write_text(json.dumps(info))
            events = workstation / "profile/events.jsonl"
            events.write_text("".join(json.dumps(row) + "\n" for row in rows))
            with redirect_stdout(io.StringIO()):
                lan.pair(target, workstation)
            self.assertTrue((workstation / "pair.json").is_file())
            next(row for row in rows if row["milestone"] == "lan_floor")["tiles_fnv1a"] += 1
            events.write_text("".join(json.dumps(row) + "\n" for row in rows))
            with redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(ValueError, "floor mismatch"):
                    lan.pair(target, workstation)
            self.assertEqual(json.loads((workstation / "pair.json").read_text())["result"], "FAIL")
