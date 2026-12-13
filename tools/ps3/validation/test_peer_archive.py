"""Offline verification of archived Windows peer selection."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))
import lan


class Archive(unittest.TestCase):
    def test_previous(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(lan, "OUT", Path(tmp).resolve()):
            run = "7" * 32
            f = lan.OUT / "runs" / ("host-" + run)
            f.mkdir(parents=True)
            exe = "barony_scenario.exe"
            assets = {exe: b"dummy", "SDL2.dll": b"library", "barony_scenario.map": b"map"}
            hashes = {k: hashlib.sha256(v).hexdigest() for k, v in assets.items()}
            stamp = hashlib.sha256(json.dumps(hashes, sort_keys=True).encode()).hexdigest()
            relative = "host/archive/" + stamp
            a = lan.OUT / relative
            a.mkdir(parents=True)
            for name, data in assets.items():
                (a / name).write_bytes(data)
            files = {k: {"sha256": v} for k, v in hashes.items() if not k.endswith(".map")}
            (f / "reference.json").write_text(json.dumps(dict(configuration="Release", files=files,
                                                           revision="test")))
            record = dict(revision="test", scenario="lan-host", run=run,
                          build=hashes[exe], archive=relative, artifacts=hashes)
            (f / "lan.json").write_text(json.dumps(record))
            self.assertEqual(lan.previous_files(run)[0], a / exe)
            for invalid in ["..", run + "0", "X" * 32]:
                with self.assertRaises(ValueError):
                    lan.previous_files(invalid)
            for name in [*assets, "extra"]:
                (a / name).write_bytes(b"changed")
                with self.assertRaises(ValueError):
                    lan.previous_files(run)
                if name in assets:
                    (a / name).write_bytes(assets[name])
                else:
                    (a / name).unlink()
            for field in ("run", "archive", "revision", "build", "scenario"):
                (f / "lan.json").write_text(json.dumps(dict(record, **{field: "invalid"})))
                with self.assertRaises(ValueError):
                    lan.previous_files(run)


if __name__ == "__main__":
    unittest.main()
