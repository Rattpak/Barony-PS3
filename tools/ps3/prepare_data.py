"""Build or recheck a private USB content tree. Never write to the source installation."""
import argparse
from hashlib import sha256
from pathlib import Path
import shutil
import stat
import tempfile

from verify_data import Audit, atomic_write

FINGERPRINT = "8fc5a10016394304e07e7aac1f54c5fccc161e6f9a59c4788c1776fcfa3808fc"
OUT = Path(__file__).resolve().parents[2] / "out/ps3/private"
NAME = "Barony.manifest"

def check_root(folder):
    attr = folder.lstat()
    if stat.S_ISLNK(attr.st_mode) or getattr(attr, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f"unexpected link at {folder}")

def check_manifest(data):
    header,body = data.split(b"\n",1)
    if header != f"BARONY1 13872 {FINGERPRINT}".encode() or sha256(body).hexdigest() != FINGERPRINT:
        raise ValueError("data has no matching PPU reference fingerprint")
    return [line.split(" ",2) for line in body.decode("utf-8").splitlines()]

def verify_tree(root, manifest, records):
    # Reject unknown files too. Neither a profile nor an obsolete desktop
    # models.cache belongs in the tree given to the standalone title.
    check_root(root)
    files = set()
    for entry in root.rglob("*"):
        check_root(entry)
        if entry.is_file():
            files.add(entry.relative_to(root).as_posix())
    if files != {name for _,_,name in records} | {NAME}:
        raise ValueError("private layout does not match the approved inventory")
    if (root/NAME).read_bytes() != manifest:
        raise ValueError("manifest file changed")
    for expected,size,name in records:
        path = root/name
        if path.stat().st_size != int(size) or sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError(f"copy verification failed for {name}")

def prepare(source, evidence):
    source = source.resolve(strict=True)
    if OUT.resolve().is_relative_to(source) or evidence.resolve().is_relative_to(source):
        raise ValueError("outputs must be outside the input tree")
    audit = Audit(source)
    manifest = audit.run()
    records = check_manifest(manifest)
    OUT.mkdir(parents=True, exist_ok=True)
    check_root(OUT)
    final = OUT / "BaronyData"
    if final.exists():
        verify_tree(final, manifest, records)
    else:
        temp = Path(tempfile.mkdtemp(prefix="preparing-", dir=OUT))
        for _,_,name in records:
            dst = temp/name
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source/name, dst)
        atomic_write(temp/NAME, manifest)
        verify_tree(temp, manifest, records)
        temp.rename(final)
    atomic_write(evidence/"manifest.txt", manifest)
    result = f"PASS {len(records)} inputs, {sum(int(n) for _,n,_ in records)} bytes, {FINGERPRINT}"
    atomic_write(evidence/"usb-layout.txt", (result+"\n").encode())
    print(result, final)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("evidence", type=Path)
    args = parser.parse_args()
    prepare(args.source, args.evidence)
