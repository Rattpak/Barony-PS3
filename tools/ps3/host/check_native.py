"""Match two separate DEX process lifetimes without exporting save banks."""
import json
import re


PAIR = {"nativesave": "floor", "nativereload": "reload", "nativedeath": "survival"}
DETAIL = re.compile(r"origin=([0-9a-f]{16}) bytes=(\d+) generation=(\d+) crc=(\d+) "
                    r"stamp=(\d+) loads=(\d+) stores=(\d+)")


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def inspect(folder, info, rows):
    source = info["nativeOrigin"]
    resume = info["scenario"] == "nativereload"
    require(re.fullmatch("[0-9a-f]{16}", source) and re.fullmatch("[0-9a-f]{16}", info["run"]) and
            info["scenario"] in PAIR and info["configuration"] == "Debug" and info["devHDD"] and
            (source != info["run"]) == resume and not info.get("rollbackOf"), "native identity")
    require((folder / "profile").is_dir() and
            not any(re.fullmatch(r"P\d{3}[AB]\.BIN", p.name, re.I) or p.suffix.lower() == ".baronysave"
                    for p in (folder / "profile").rglob("*")), "staged or exported save file")
    require(all(r["result"] == "PASS" and all(r[k] == info[k] for k in
                ("run", "scenario", "build", "seed")) for r in rows), "wrong native event identity")
    expected = ["native_profile", "sdl", "quit_request", "native_slot", "shutdown"]
    require([r["stage"] for r in rows if r["stage"] in expected] == expected, "native stage order")
    snapshots = []
    for row in rows:
        if row["stage"] not in {"native_profile", "native_slot"}:
            continue
        match = DETAIL.fullmatch(row["detail"])
        require(match and match[1] == source, "wrong native save marker")
        length, generation, crc, stamp, loads, stores = map(int, match.groups()[1:])
        snapshot = (length, generation, crc, stamp)
        if row["stage"] == "native_profile":
            require((loads, stores) == (1, 0), "profile preflight must be read-only")
        else:
            require(loads >= 3 and (resume or stores >= 2), "no native game activity")
        if resume or snapshots:
            require(0 < length <= 4 * 1024 * 1024 and 2 <= generation <= 0xffffffff and
                    crc <= 0xffffffff and stamp > 0, "invalid native record")
        else:
            require(not any(snapshot), "first launch requires a new directory")
        snapshots.append(snapshot)
    before, after = snapshots
    if info["scenario"] == "nativedeath":
        # Startup, dungeon, deletion, restart. The on-device inspector also
        # validates the preceding deletion record against the live generation.
        require(after[1] >= 4 and stores >= 4, "incomplete native death journal")
    require(after[1] >= before[1] and (after[1] != before[1] or after == before),
            "native save generation regressed or changed in place")
    return before, after


def storage_clean(log):
    return all(line == "[storage] title profile: OK"
               for line in log.splitlines() if "[storage]" in line)


def check(folder, info, rows, log):
    require(storage_clean(log), "native savedata errors")
    before, after = inspect(folder, info, rows)
    if info["scenario"] == "nativereload":
        source = info["nativeOrigin"]
        require((folder / "source-profile.txt").read_text().strip() == source, "source run mismatch")
        prior = folder.parent / source
        metadata = json.loads((prior / "build.json").read_text(encoding="utf-8-sig"))
        assessment = json.loads((prior / "assessment.json").read_text(encoding="utf-8-sig"))
        require(metadata["scenario"] == "nativesave" and metadata["run"] == source and
                metadata["seed"] == info["seed"] and assessment["status"] == "PASS" and
                assessment["run"] == source and assessment["environment"] == "DEX", "unverified source")
        first_log = (prior / "tty.log").read_text(encoding="utf-8", errors="replace")
        first_rows = [json.loads(m) for m in re.findall(r"BNY (\{.+\})", first_log)]
        require(storage_clean(first_log) and inspect(prior, metadata, first_rows)[1] == before,
                "cold read differs from the saved slot")
    print(f"PASS native slot 0 in {info['nativeOrigin']} with {after[0]} bytes, generation {after[1]}")
