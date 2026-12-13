"""Assemble an asset-free, SDK-free data preparation tool."""
import argparse
import hashlib
from pathlib import Path
import zipfile

kit = Path(__file__).resolve().parent
tools = kit.parent
root = tools.parents[1]
files = {
    "README.txt": kit / "README.txt",
    "Prepare.py": kit / "Prepare.py",
    "LICENSE.txt": root / "LICENSE.txt",
    "lib/prepare_data.py": tools / "prepare_data.py",
    "lib/verify_data.py": tools / "verify_data.py",
    "lib/validation/readers.py": tools / "validation/readers.py",
    "lib/validation/schemas.py": tools / "validation/schemas.py",
}


def build(dest):
    entries = {name: src.read_bytes().replace(b"\r\n",b"\n") for name, src in files.items()}
    entries["lib/validation/__init__.py"] = b""
    with zipfile.ZipFile(dest, "x", compression=zipfile.ZIP_DEFLATED) as z:
        for name, data in entries.items():
            z.writestr(zipfile.ZipInfo("Barony-PS3-Setup/" + name), data, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(dest) as z:
        assert z.testzip() is None
        assert z.namelist() == ["Barony-PS3-Setup/" + name for name in entries]
        for name, data in entries.items():
            assert z.read("Barony-PS3-Setup/" + name) == data
    print(dest, hashlib.sha256(dest.read_bytes()).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dest", type=Path)
    build(parser.parse_args().dest)
