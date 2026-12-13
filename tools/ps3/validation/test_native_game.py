"""Reject incomplete or mismatched native gameplay evidence."""
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from host import check_native as native


class NativePair(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        source = "0123456789abcdef"
        self.first = Path(tmp.name) / source
        self.second = Path(tmp.name) / "aaaaaaaabbbbbbbb"
        for folder in (self.first, self.second):
            (folder / "profile").mkdir(parents=True)
        self.before = f"origin={source} bytes=0 generation=0 crc=0 stamp=0 loads=1 stores=0"
        saved = f"origin={source} bytes=15324 generation=3 crc=102030 stamp=1745"
        self.meta = dict(run=source, seed=371970, scenario="nativesave", build="debug",
                         configuration="Debug", nativeOrigin=source, devHDD=True)
        self.saved = self.events(self.meta, self.before, saved + " loads=7 stores=4")
        (self.first / "build.json").write_text(json.dumps(self.meta))
        (self.first / "assessment.json").write_text(json.dumps(dict(environment="DEX", run=source, status="PASS")))
        (self.first / "tty.log").write_text("\n".join("BNY " + json.dumps(r) for r in self.saved))
        self.reload = dict(self.meta, run=self.second.name, scenario="nativereload")
        self.restored = self.events(self.reload, saved + " loads=1 stores=0", saved + " loads=9 stores=0")
        (self.second / "source-profile.txt").write_text(source)

    @staticmethod
    def events(meta, before, after):
        return [dict(meta, stage=step, result="PASS", detail=detail) for step, detail in (
            ("native_profile", before), ("sdl", ""), ("quit_request", ""), ("native_slot", after),
            ("shutdown", ""))]

    def test_complete(self):
        native.check(self.first, self.meta, self.saved, "")
        native.check(self.second, self.reload, self.restored, "")

    def test_death_journal(self):
        meta = dict(self.meta, scenario="nativedeath")
        previous = self.saved[-2]["detail"]
        fresh = previous.replace("generation=3", "generation=4")
        native.check(self.first, meta, self.events(meta, self.before, fresh), "")
        for start, finish in ((self.before, previous), (self.before, fresh.replace("stores=4", "stores=2")),
                              (self.restored[0]["detail"], fresh)):
            with self.assertRaises(ValueError):
                native.check(self.first, meta, self.events(meta, start, finish), "")

    def test_mismatch(self):
        for field in ("bytes=15324", "generation=3", "crc=102030", "stamp=1745", "stores=0",
                      "loads=1", "origin=0123456789abcdef"):
            rows = deepcopy(self.restored)
            rows[0]["detail"] = rows[0]["detail"].replace(field, field + "1")
            with self.subTest(field=field), self.assertRaises(ValueError):
                native.check(self.second, self.reload, rows, "")
        self.saved[0]["detail"] = self.restored[0]["detail"]
        with self.assertRaises(ValueError):
            native.check(self.first, self.meta, self.saved, "")

    def test_profile(self):
        with self.assertRaises(ValueError):
            native.check(self.second, self.reload, self.restored, "[storage] read")
        (self.first / "profile" / "P000A.BIN").touch()
        with self.assertRaises(ValueError):
            native.check(self.second, self.reload, self.restored, "")

    def test_order(self):
        for rows in (self.restored[1:], self.restored[::-1], self.restored + self.restored[-1:]):
            with self.assertRaises(ValueError):
                native.check(self.second, self.reload, rows, "")


if __name__ == "__main__":
    unittest.main()
