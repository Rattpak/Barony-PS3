"""Prepare BaronyData next to this script using only a local game installation."""
from pathlib import Path
import argparse
import shutil
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE / "lib"))
from verify_data import inventory, digest_file, manifest
from prepare_data import NAME, FINGERPRINT, check_manifest, verify_tree, check_root


def prepare(source, check_only):
    source = source.expanduser().resolve(strict=True)
    if not (source / "maps/levels.txt").is_file():
        raise ValueError("Choose the Barony folder that contains maps, sound and images.")
    dest = HERE / "BaronyData"
    if HERE.is_relative_to(source) or source.is_relative_to(dest.resolve()):
        raise ValueError("Extract the kit outside the Steam folder and choose your Steam copy.")
    print("Checking your Steam installation. No changes will be made to it.", flush=True)
    paths, _ = inventory(source)
    records = {}
    for i, name in enumerate(sorted(paths.values()), 1):
        records[name] = digest_file(source / name, False)[1]
        if i % 3000 == 0:
            print(f"Checked {i} of {len(paths)} files", flush=True)
    digest, data = manifest(records)
    if digest != FINGERPRINT:
        raise ValueError(f"Your data differs from the supported Steam v5.0.2 set. "
                         f"Found {len(records)} files, SHA256 {digest}. "
                         "Check the game version and any modified base files. No files copied.")
    rows = check_manifest(data)
    if check_only:
        print("PASS", len(rows), "files", digest)
        return
    if dest.exists() or dest.is_symlink():
        print("Checking the existing copy without overwriting it.", flush=True)
        verify_tree(dest, data, rows)
    else:
        required = sum(int(row[1]) for row in rows) + len(data)
        if shutil.disk_usage(HERE).free < required + 64 * 1024**2:
            raise ValueError("Allow at least 1 GB of free space in the extracted kit folder.")
        with tempfile.TemporaryDirectory(prefix="barony-stage-", dir=HERE) as scratch:
            stage = Path(scratch) / "BaronyData"
            stage.mkdir()
            for i, (_, _, name) in enumerate(rows, 1):
                target = stage / name
                target.parent.mkdir(parents=True, exist_ok=True)
                check_root(source / name)
                shutil.copyfile(source / name, target)
                if i % 3000 == 0:
                    print(f"Copied {i} of {len(rows)} files", flush=True)
            (stage / NAME).write_bytes(data)
            print("Verifying every copied file...", flush=True)
            verify_tree(stage, data, rows)
            if dest.exists() or dest.is_symlink():
                raise ValueError("Destination appeared during preparation. Stopped without replacing it.")
            stage.rename(dest)
    print(f"PASS {len(rows)} files plus {NAME}\n{dest}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", type=Path, help="Your unmodified Steam Barony folder")
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    interactive = args.source is None
    try:
        if interactive:
            from tkinter import Tk, filedialog, messagebox
            window = Tk()
            window.withdraw()
            selected = filedialog.askdirectory(title="Choose your Steam Barony folder", mustexist=True)
            if not selected:
                sys.exit(0)
            args.source = Path(selected)
        prepare(args.source, args.check_only)
        if interactive:
            messagebox.showinfo("Barony PS3", "Data matches." if args.check_only else
                                f"Verified your game data.\nCopy this entire folder to your USB drive:\n{HERE / 'BaronyData'}")
    except (OSError, ValueError, ImportError) as error:
        print(f"Stopped: {error}", file=sys.stderr)
        if interactive and "window" in globals():
            messagebox.showerror("Barony PS3", str(error))
        sys.exit(1)
