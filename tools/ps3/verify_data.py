"""Read-only v5.0.2 content audit. Run with --help for the evidence paths."""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import tempfile

from validation import readers, schemas
from validation.readers import Mismatch, require


SRC = Path(__file__).resolve().parents[2] / "src"
LISTS = {"images/sprites.txt": ".png", "images/tiles.txt": ".png",
         "models/models.txt": ".vox", "sound/sounds.txt": ".ogg"}
LEVELS = ("maps/levels.txt", "maps/secretlevels.txt")
FOLDERS = {"books", "data", "fonts", "images", "items", "lang", "maps", "models",
           "music", "sound", "themes"}
ROOT_INPUTS = {"gamecontrollerdb.txt", "npcnames-male.txt", "npcnames-female.txt",
               "playernames-male.txt", "playernames-female.txt"}
EXTENSIONS = {".txt", ".png", ".json", ".lmp", ".vox", ".ogg", ".ogv", ".ttf", ".dat"}
EXCLUDED = {"books/compiled_books.json", "data/tutorial_scores.json"}


def safe_name(name):
    return (not re.search(r"[\\:\x00-\x1f]", name) and
            all(part and part not in (".", "..") for part in name.split("/")))


def inventory(root):
    """Do not descend into profiles, caches, executables or directory links."""
    index = {}
    mod_paths = []
    names = {}

    def walk(folder, prefix="", mod=False):
        for entry in sorted(os.scandir(folder), key=lambda f: f.name):
            if not prefix and entry.name.casefold() not in FOLDERS | ROOT_INPUTS | {"mods"}:
                continue
            name = prefix + entry.name
            key = name.casefold()
            require(safe_name(name), name, "portable relative name", "invalid path")
            require(key not in names, name, "case-unique entry", names.get(key))
            names[key] = name
            mode = entry.stat(follow_symlinks=False)
            require(not stat.S_ISLNK(mode.st_mode) and
                    not getattr(mode, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
                    name, "local content", "symlink or reparse point")
            if stat.S_ISDIR(mode.st_mode):
                walk(entry.path, name + "/", mod or key == "mods")
            elif stat.S_ISREG(mode.st_mode) and Path(key).suffix in EXTENSIONS and key not in EXCLUDED:
                if mod:
                    # Only record whether a local mod could shadow a path. Never
                    # open third-party files or import a live profile's mod order.
                    mod_paths.append(name.split("/", 2)[-1])
                else:
                    index[key] = name

    walk(root)
    return index, mod_paths


def manifest(records):
    """Bytewise UTF-8 path order, LF on every platform. Paths may contain spaces."""
    body = b"".join(f"{digest} {size} {name}\n".encode()
                    for name, (digest, size) in sorted(records.items()))
    fingerprint = hashlib.sha256(body).hexdigest()
    return fingerprint, f"BARONY1 {len(records)} {fingerprint}\n".encode() + body


def digest_file(path, whole):
    sha = hashlib.sha256()
    with path.open("rb") as f:
        data = f.read() if whole else f.read(64)
        size = len(data)
        sha.update(data)
        while block := f.read(256 * 1024):
            sha.update(block)
            size += len(block)
    return data, (sha.hexdigest(), size)


class Audit:
    def __init__(self, root, theme="base"):
        self.root = root
        self.theme = theme
        self.file = "source"
        self.report = {"status": "FAIL", "scope": theme, "lists": {}, "warnings": [],
                       "counts": Counter(), "theme_case": {}}
        self.records = {}
        self.referenced = {}
        self.maps = Counter()
        self.aliases = {}

    def check_path(self, path, record):
        require(safe_name(path), record, "portable relative path", "invalid path")
        actual = self.index.get(path.casefold())
        require(actual == path, record, path, actual or "missing")
        self.referenced.setdefault(path, f"{self.file} {record}")

    def read(self, name):
        self.file = name
        self.check_path(name, "file")
        data, self.records[name] = digest_file(self.root / name, True)
        return data

    def check_lists(self):
        for path, extension in LISTS.items():
            data = self.read(path)
            entries = readers.list_entries(data)
            for i, name in enumerate(entries):
                require(name.lower().endswith(extension), f"id {i}", extension, Path(name).suffix)
                self.check_path(name, f"id {i}")
            self.report["lists"][path] = dict(count=len(entries), unique=len(set(entries)),
                                               sha256=self.records[path][0])
        self.tiles = self.report["lists"]["images/tiles.txt"]["count"]
        self.sprites = self.report["lists"]["images/sprites.txt"]["count"]
        self.models = self.report["lists"]["models/models.txt"]["count"]
        for i, row in enumerate(readers.list_entries(self.read("images/animated.txt"))):
            indices = row.split(" ")
            require(len(indices) == 8 and all(re.fullmatch("[0-9]+", x) and int(x) < self.tiles
                                              for x in indices),
                    f"animation {i}", f"8 tile IDs in 0..{self.tiles - 1}", "invalid frame list")
            self.report["counts"]["animations"] += 1
        for path in LEVELS:
            levels = readers.level_entries(self.read(path), self.source["orders"][path])
            for i, (kind, name) in enumerate(levels):
                self.check_path(f"maps/{name}.lmp", f"level {i}")
                if kind == "gen:":
                    self.check_path(f"maps/{name}00.lmp", f"level {i} first room")
            self.report["lists"][path] = dict(count=len(levels), unique=len(set(levels)),
                                               sha256=self.records[path][0])
        self.file = "src/files.cpp"
        for filename in sorted(self.source["maps"]):
            self.check_path("maps/" + filename, "mapHashes")

    def check_json(self, name, data):
        obj = schemas.parse_json(name, data)
        counts = self.report["counts"]
        counts["json"] += 1
        if name == "items/items.json":
            observed = schemas.item_hash(obj, self.source, self.models, self.check_path)
            self.report["items_hash"] = observed
            require(observed == self.source["item_hash"], "kItemsJsonHash", self.source["item_hash"], observed)
            counts.update(items=len(obj["items"]), spells=len(obj["spells"]))
        elif name == "lang/item_names.json":
            schemas.localized_items(obj, self.source["item_names"])
        elif name == "data/class_hotbars.json":
            expected = self.source["num_classes"]
            require(len(obj["classes"]) == expected, "NUMCLASSES", expected, len(obj["classes"]))

    def check_file(self, name):
        self.file = name
        suffix = Path(name).suffix.lower()
        whole = suffix in {".lmp", ".json", ".vox"} or name.endswith("/lang/en.txt") or name == "lang/en.txt"
        data, self.records[name] = digest_file(self.root / name, whole)
        counts = self.report["counts"]
        logical = name
        if name.startswith("themes/"):
            _, theme, logical = name.split("/", 2)
            result = self.report["theme_case"].setdefault(
                theme, {"status": "PASS", "case_mismatches": 0, "overrides": 0})
            counts["theme_files"] += 1
            if logical.casefold() in self.index:
                logical = self.index[logical.casefold()]
                expected = f"themes/{theme}/{logical}"
                if name != expected:
                    result["status"] = "FAIL"
                    result["case_mismatches"] += 1
                    result.setdefault("first", dict(expected=expected, observed=name))
                    self.aliases[expected] = name
                result["overrides"] += 1
        if suffix == ".json":
            self.check_json(name, data)
        elif logical == "lang/en.txt":
            ids = readers.language_ids(data)
            counts["language_ids" if name == logical else "theme_language_ids"] += len(ids)
            if name == logical:
                missing = sorted(self.source["language_ids"] - ids)
                require(not missing, "Language::get literal", missing[0] if missing else None, "missing")
                counts["checked_literal_language_ids"] = len(self.source["language_ids"])
                self.report["language_id_sha256"] = hashlib.sha256(
                    b"".join(struct.pack("<I", i) for i in sorted(ids))).hexdigest()
        elif suffix == ".lmp":
            version, entities, observed = readers.level_map(data, self.source, self.tiles, self.sprites)
            expected = self.source["maps"].get(name.removeprefix("maps/"))
            require(expected in (None, -1, observed), "mapHashes", expected, observed)
            counts["maps_with_checksum"] += expected not in (None, -1)
            counts["entities"] += entities
            self.maps[version] += 1
        elif suffix == ".vox":
            try:
                dimensions = readers.voxel(data)
            except Mismatch as e:
                if logical in self.referenced:
                    raise
                self.report["warnings"].append(dict(file=name, scope="unlisted voxel", **e.detail))
                return
            counts["voxel_files"] += 1
            counts["largest_voxel_axis"] = max(counts["largest_voxel_axis"], max(dimensions))
            counts["largest_voxel_volume"] = max(counts["largest_voxel_volume"], len(data) - 780)
        elif suffix == ".png":
            require(len(data) >= 24 and data.startswith(b"\x89PNG\r\n\x1a\n") and data[12:16] == b"IHDR",
                    "header", "PNG/IHDR", "invalid or truncated")
            width, height = struct.unpack_from(">II", data, 16)
            require(width > 0 and height > 0, "image dimensions", "positive", [width, height])
            counts["png_files"] += 1
            counts["rgba8_bytes_if_all_resident"] += width * height * 4
        elif suffix in (".ogg", ".ogv"):
            require(data.startswith(b"OggS\x00"), "header", "OggS v0", "invalid or truncated")
            if suffix == ".ogg":
                require(b"\x01vorbis" in data, "codec", "Vorbis", "missing identifier")
                counts["vorbis_files"] += 1
        elif suffix == ".ttf":
            require(data[:4] in (b"\0\1\0\0", b"OTTO", b"true"), "font", "sfnt", "invalid header")

    def run(self):
        self.source = readers.source_contract(SRC)
        self.report["version"] = self.source["version"]
        self.file = "inventory"
        self.index, mod_paths = inventory(self.root)
        counts = self.report["counts"]
        counts["local_mod_files"] = len(mod_paths)
        counts["possible_mod_overrides"] = sum(p.casefold() in self.index for p in mod_paths)
        if mod_paths:
            self.report["warnings"].append(dict(scope="mods", record="local mods excluded",
                                                expected="clean base mount", observed=len(mod_paths)))
        self.check_lists()
        self.file = "startup"
        for name in sorted(ROOT_INPUTS | {"lang/en.ttf", "lang/en.txt"} | schemas.REQUIRED.keys()):
            self.check_path(name, "required file")
        for name in sorted(schemas.REQUIRED):
            self.check_json(name, self.read(name))
        for name in sorted(self.index.values()):
            if name not in self.records:
                self.check_file(name)
        for name, (_, size) in self.records.items():
            counts[Path(name).suffix[1:].lower() + "_bytes"] += size
        counts["files"] = len(self.records)
        counts["bytes"] = sum(size for _, size in self.records.values())
        counts["maps"] = sum(self.maps.values())
        self.report["map_versions"] = dict(sorted(self.maps.items()))
        self.report["fingerprint"], content = manifest(self.records)
        self.file = "theme overrides"
        if self.theme != "base":
            result = self.report["theme_case"].get(self.theme)
            require(result, "installed theme", self.theme, "missing")
            if result["status"] == "FAIL":
                raise Mismatch("exact filename case", **result["first"])
        self.report["status"] = "PASS"
        return content


def atomic_write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
        f.write(data)
    try:
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True, help="read-only game content root")
    parser.add_argument("--output", type=Path, required=True, help="private diagnostic JSON")
    parser.add_argument("--manifest", type=Path, help="private BARONY1 manifest, written on success")
    parser.add_argument("--theme", default="base", choices=("base", "merry", "scarony"),
                        help="also require exact-case overlay compatibility for a selected theme")
    parser.add_argument("--aliases", type=Path, help="private TSV of expected and actual overlay paths")
    args = parser.parse_args(argv)
    root = args.root.resolve()
    outputs = [p.resolve() for p in (args.output, args.manifest, args.aliases) if p]
    if len(outputs) != len(set(outputs)) or any(p == root or root in p.parents for p in outputs):
        parser.error("use distinct evidence paths outside the content root")
    audit = Audit(root, args.theme)
    try:
        content = audit.run()
        if args.manifest:
            atomic_write(args.manifest, content)
        if args.aliases:
            encoded = "".join(f"{a}\t{b}\n" for a, b in sorted(audit.aliases.items()))
            atomic_write(args.aliases, encoded.encode())
    except Mismatch as e:
        audit.report["failure"] = dict(file=audit.file, **e.detail)
    except (OSError, RecursionError, ValueError) as e:
        audit.report["status"] = "FAIL"
        audit.report["failure"] = dict(file=audit.file, record="input/output",
                                       expected="readable source and writable evidence",
                                       observed=type(e).__name__, errno=getattr(e, "errno", None))
    atomic_write(args.output, (json.dumps(audit.report, indent=2) + "\n").encode())
    print(audit.report["status"], audit.report.get("failure", audit.report.get("fingerprint")))
    return 0 if audit.report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
