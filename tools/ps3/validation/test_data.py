"""Synthetic fixtures only. Run via python -m unittest discover tools/ps3/validation."""

from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import verify_data as verify
from validation import readers, schemas
from validation.readers import Mismatch


class ReaderChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = readers.source_contract(verify.SRC)

    def test_id_lists(self):
        self.assertEqual(readers.list_entries(b"a\r\nb\na\n"), ["a", "b", "a"])
        self.assertEqual(readers.list_entries(b"X" * 127), ["X" * 127])
        for invalid in (b"", b"\na", b"a\n\nb", b"a\x00b", b"a" * 127 + b"\n", b"x\xff"):
            with self.subTest(invalid=invalid), self.assertRaises(Mismatch):
                readers.list_entries(invalid)

    def test_levels(self):
        data = b"\r\nmap: direct.lmp\r\ngen: cave secret%: 25 noexit\nmap: two words"
        self.assertEqual(readers.level_entries(data),
                         [("map:", "direct"), ("gen:", "cave"), ("map:", "two words")])
        for invalid in (b"map:", b"map: ", b"gen: cave unknown", b"gen: cave darkmap%: 101"):
            with self.subTest(invalid=invalid), self.assertRaises(Mismatch):
                readers.level_entries(invalid)

    def test_language(self):
        self.assertEqual(readers.language_ids(b"# note\n\n1 alpha\n2 text#\r\n34 example#\n"), {1, 34})
        for invalid in (b"1 x#", b"0 no#\n", b"1 x#\n1 x#\n", b"3 " + b"x" * 1022 + b"#\n"):
            with self.subTest(invalid=invalid[:10]), self.assertRaises(Mismatch):
                readers.language_ids(invalid)

    def test_canonical_progression(self):
        order = ["lobby", "room", "room"]
        readers.level_entries(b"map: lobby\ngen: room\ngen: room", order)
        for data in (b"map: lobby", b"map: lobby\nmap: other\ngen: room",
                     b"map: lobby\ngen: room\ngen: room\nmap: extra"):
            with self.subTest(data=data), self.assertRaises(Mismatch):
                readers.level_entries(data, order)

    def test_voxel(self):
        data = struct.pack("<iii", 1, 2, 3) + bytes(range(6)) + bytes(range(64)) * 12
        self.assertEqual(readers.voxel(data), (1, 2, 3))
        for invalid in (data[:-1], b"VOX " + data[4:], data[:11], bytes(12),
                        struct.pack(">iii", 1, 2, 3) + data[12:], b"\xff" * 12):
            with self.subTest(invalid=invalid[:12]), self.assertRaises(Mismatch):
                readers.voxel(invalid)

    @staticmethod
    def map_data(version=32):
        magic = b"BARONY" if version == 1 else f"BARONY LMPV{version//10}.{version%10}".encode()
        header = magic + bytes(64) + struct.pack("<II", 1, 1)
        header += bytes(4 if version >= 21 else 0) + bytes(64 if version >= 23 else 0)
        header += struct.pack("<iiiI", 2, 1, 0, 2)
        # Player start and a door, both gained fields in 2.6.
        first = struct.pack("<i", 1) + bytes(4 if version >= 26 else 0) + bytes(8)
        second = struct.pack("<i", 3) + bytes(12 if version >= 26 else 0) + bytes(8)
        return header + first + second

    def test_all_source_map_versions(self):
        for version in {1} | self.source["versions"]:
            with self.subTest(version=version):
                decoded = readers.level_map(self.map_data(version), self.source, 3, 4)
                self.assertEqual(decoded, (version, 2, 8))

    def test_corrupted_map(self):
        data = self.map_data()
        for invalid in (self.map_data(33), data[:77], data[:78] + bytes(8) + data[86:],
                        data[:78] + b"\xff" * 8 + data[86:], data[:-1], data + b"x",
                        data[:154] + b"\xff" * 4 + data[158:],
                        data[:170] + struct.pack("<I", 4) + data[174:]):
            with self.subTest(length=len(invalid)), self.assertRaises(Mismatch):
                readers.level_map(invalid, self.source, 3, 4)

    def test_schema_and_rapidjson_first_member(self):
        raw = b'{"version":1,"items":{},"spells":{"x":{"drop_table":1,"drop_table":2}}}'
        obj = schemas.parse_json("items/items.json", raw)
        self.assertEqual(obj["spells"]["x"]["drop_table"], 1)
        for invalid in (b'{"version":1}', raw.replace(b'"version":1', b'"version":true'),
                        raw.replace(b'"items":{}', b'"items":[]'), raw[:-1], b"NaN"):
            with self.subTest(invalid=invalid), self.assertRaises(Mismatch):
                schemas.parse_json("items/items.json", invalid)

    def test_item_id_and_hash(self):
        item = dict(item_id=0, gold_value=5, item_level=-1, weight_value=10, item_category="TOOL",
                    equip_slot="", first_person_model_index=0, third_person_model_index=0,
                    item_images=["dummy.png"])
        obj = {"items": {"example": item}, "spells": {}}
        args = (obj, {"item_names": ["example"]}, 1, lambda p, i: None)
        self.assertEqual(schemas.item_hash(*args), 10 + 5 * 2 - 4)
        item["item_id"] = 1
        with self.assertRaises(Mismatch) as error:
            schemas.item_hash(*args)
        self.assertEqual(error.exception.detail, dict(record="item 0.item_id", expected=0, observed=1))


class StorageChecks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / "content"
        for directory in ("savegames", "data", "images", "mods/test/images", "themes/merry/images"):
            (self.root / directory).mkdir(parents=True)
        for filename in ("savegames/test.json", "data/tutorial_scores.json", "images/Blue.png",
                         "mods/test/images/Blue.png", "themes/merry/images/blue.png", "models.cache"):
            (self.root / filename).write_bytes(b"\x89PNG\r\n\x1a\n" + bytes(4) + b"IHDR" + struct.pack(">II", 2, 3))

    def test_storage_scope_and_mod_override(self):
        index, mods = verify.inventory(self.root)
        self.assertEqual(sorted(index.values()), ["images/Blue.png", "themes/merry/images/blue.png"])
        self.assertEqual(mods, ["images/Blue.png"])

    def test_case_mismatch_and_alias(self):
        audit = verify.Audit(self.root)
        audit.index, _ = verify.inventory(self.root)
        with self.assertRaises(Mismatch) as error:
            audit.check_path("images/blue.png", "id 4")
        self.assertEqual(error.exception.detail["observed"], "images/Blue.png")
        audit.check_file("themes/merry/images/blue.png")
        self.assertEqual(audit.aliases, {"themes/merry/images/Blue.png": "themes/merry/images/blue.png"})
        self.assertEqual(audit.report["theme_case"]["merry"]["status"], "FAIL")

    def test_nonportable_paths(self):
        for name in ("../x", "x/../z", "a\\b", "/abs", "d:/x", "a//b", ".",
                     "a/.", "x\ns", "x\0y", "c:d", ""):
            with self.subTest(name=name):
                self.assertFalse(verify.safe_name(name))

    def test_manifest_format(self):
        digest, data = verify.manifest({"b": ("b" * 64, 2), "a a": ("a" * 64, 1)})
        body = b"a" * 64 + b" 1 a a\n" + b"b" * 64 + b" 2 b\n"
        self.assertEqual(digest, hashlib.sha256(body).hexdigest())
        self.assertEqual(data, f"BARONY1 2 {digest}\n".encode() + body)

    def test_failure_writes_diagnostic_only(self):
        out = self.root.parent / "report.json"
        manifest = self.root.parent / "content.lst"
        with redirect_stdout(io.StringIO()):
            rc = verify.main(["--root", str(self.root), "--output", str(out), "--manifest", str(manifest)])
        self.assertEqual(rc, 1)
        self.assertFalse(manifest.exists())
        report = json.loads(out.read_bytes())
        self.assertEqual(report["failure"]["expected"], "images/sprites.txt")
        self.assertEqual(report["failure"]["observed"], "missing")

    def test_no_evidence_under_content_root(self):
        destination = self.root / "manifest.txt"
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
            verify.main(["--root", str(self.root), "--output", str(destination)])
        self.assertEqual(error.exception.code, 2)
        self.assertFalse(destination.exists())


if __name__ == "__main__":
    unittest.main()
