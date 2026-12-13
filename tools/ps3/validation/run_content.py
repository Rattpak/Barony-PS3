"""Exercise the native manifest verifier using synthetic, isolated inputs."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from verify_data import manifest


class NativeChecks(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.root = self.base / "Content"
        self.name = "items/images/Small cube.png"
        self.overlay = "themes/merry/items/images/small cube.png"
        self.data = {self.name: bytes(range(256)) * 205, self.overlay: b"override", "books/empty.txt": b""}
        for name, data in self.data.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        self.digest, self.raw = manifest({name: (hashlib.sha256(data).hexdigest(), len(data))
                                         for name, data in self.data.items()})
        self.meta = self.base / "index"
        self.meta.write_bytes(self.raw)
        self.tsv = self.base / "aliases"
        self.tsv.write_bytes(f"themes/merry/{self.name}\t{self.overlay}\n".encode())

    def run_case(self, expected, *args, rc=1):
        result = subprocess.run([EXE, self.root, self.meta, self.digest, *args], text=True,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, rc, result.stderr + result.stdout)
        self.assertIn(expected, result.stderr + result.stdout)

    def test_valid(self):
        self.run_case("PASS files=3 bytes=52488", rc=0)
        self.run_case("aliases=1", self.tsv, rc=0)

    def test_cancel(self):
        self.run_case("Cancelled at", "--cancel")

    def test_missing(self):
        (self.root / self.name).unlink()
        self.run_case("Missing content:")

    def test_truncated(self):
        (self.root / self.name).write_bytes(b"x")
        self.run_case("expected 52480 bytes, observed 1")

    def test_replaced(self):
        (self.root / self.name).write_bytes(bytes(52480))
        self.run_case("SHA-256 expected")

    def test_growth(self):
        (self.root / self.name).write_bytes(bytes(52481))
        self.run_case("observed at least 52481")

    def test_wrong_build(self):
        self.digest = "0" * 64
        self.run_case("wrong workstation fingerprint")

    def test_replaced_manifest(self):
        # Every asset row still matches, but the independently supplied hash
        # must also match the complete body.
        self.meta.write_bytes(self.raw.replace(self.digest.encode(), b"0" * 64, 1))
        self.digest = "0" * 64
        self.run_case("Manifest body SHA-256 mismatch")

    def test_noncanonical(self):
        head, first, rest = self.raw.split(b"\n", 2)
        for data, expected in ((self.raw[:-1], "Invalid manifest record"),
                               (self.raw + b"\n", "Unexpected trailing"),
                               (self.raw.replace(b"\n", b"\r\n"), "Expected BARONY1"),
                               (head + b"\n" + (first + b"\n") * 2 + rest, "Duplicate"),
                               (self.raw.replace(b" 0 books", b" 18446744073709551616 books"), "Invalid size"),
                               (self.raw.replace(b" 0 books", b" 00 books"), "Invalid size")):
            with self.subTest(expected=expected):
                self.meta.write_bytes(data)
                self.run_case(expected)

    def test_separate_profile(self):
        for name in ("books/../scores.json", "/absolute.txt", "savegames/slot.json", "config/config.json",
                     "mods/x.json", "images/x.png:other", "models.cache", "books/compiled_books.json"):
            with self.subTest(name=name):
                self.meta.write_bytes(self.raw.replace(b"books/empty.txt", name.encode()))
                self.run_case("invalid content path")

    def test_bad_alias(self):
        good = self.tsv.read_bytes()
        for data in (good.replace(b"small cube", b"large cube"), good * 2, good.replace(b"themes/", b"")):
            self.tsv.write_bytes(data)
            self.run_case("Invalid theme case alias", self.tsv)

    def test_no_relative_root(self):
        self.root = Path("content")
        self.run_case("Invalid content root")


if __name__ == "__main__":
    EXE = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
