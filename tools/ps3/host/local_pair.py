"""Run two real Windows game processes linked only to the memory transport."""
import argparse
import json
import os
import re
import subprocess
import time
import uuid

from check_lan import require, verify
from lan import stage_profile
from test import BASE_CONTENT, CONTENT, OUT, archive, digest, stage


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--seed", type=int, default=371970)
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()
    require(0 < args.seed <= 0x7fffffff and 30 <= args.timeout <= 600, "invalid seed or timeout")
    base = OUT / "host/build"
    fixture = base / "Release/barony_lan_fixture.exe"
    dumpbin = (base / "dumpbin.path").read_text().strip()
    imports = subprocess.check_output([dumpbin, "/nologo", "/imports", fixture], text=True, errors="replace")
    require("MapViewOfFile" in imports and "CreateFileMappingA" in imports and
            not re.search(r"(?i)\b(SDLNet_(UDP_|Resolve|TCP_Open|GetLocalAddresses)|ws2_32\.dll|wsock32\.dll)",
                          imports), "fixture must link only to the memory endpoint")
    build = json.loads((fixture.parent / "reference.json").read_text())
    build["files"][fixture.name] = {"sha256": digest(fixture)}
    exe, hashes = archive(fixture, build)
    data = stage(OUT / "host/archive", True)
    require(data["content_sha256"] == BASE_CONTENT, "wrong staged data")
    nonce = uuid.uuid4().hex
    folder = OUT / "runs" / ("memory-lan-" + nonce)
    report = dict(data, seed=args.seed, environment="two local Windows games, shared memory",
                  archive=exe.parent.relative_to(OUT).as_posix(), artifacts=hashes, result="FAIL")
    games, meta, seen = {}, {}, {}
    for role in ("lan-host", "lan-client"):
        profile = folder / role
        stage_profile(profile)
        info = dict(scenario=role, run=uuid.uuid4().hex, seed=args.seed, build=digest(exe))
        meta[role] = info
        seen[role] = 0
        (profile / "reference.request").write_text(
            f"{info['run']} {role} {args.seed} {info['build']} pad\n")
    report["peers"] = meta
    print(folder, flush=True)

    def launch(role):
        games[role] = subprocess.Popen([exe, "-windowed", "-nosound", f"-datadir={CONTENT}"],
                                      cwd=folder / role, env=dict(os.environ, BARONY_MEMORY_LAN=nonce))

    def events(role):
        path = folder / role / "events.jsonl"
        if not path.exists():
            return []
        return [json.loads(row) for row in path.read_text(encoding="utf8").splitlines(keepends=True)
                if row.endswith("\n")]

    first = time.monotonic()
    try:
        launch("lan-host")
        while True:
            require(time.monotonic() - first < args.timeout, "memory pair timeout")
            for role, process in list(games.items()):
                for row in events(role)[seen[role]:]:
                    print(role, row["milestone"], row["result"], flush=True)
                    require(row["result"] == "PASS", f"{role}: {row['milestone']}")
                    seen[role] += 1
                    if role == "lan-host" and row["milestone"] == "lan_listen":
                        require("lan-client" not in games, "duplicate listener event")
                        launch("lan-client")
                require(process.poll() in (None, 0), f"{role} process failed")
            if all(p.poll() is not None for p in games.values()):
                break
            time.sleep(0.2)
        require(len(games) == 2, "one process never launched")
        floors = [verify(events(role), meta[role], False) for role in games]
        require(floors[0] == floors[1], f"mismatched game state {floors}")
        for role in games:
            frame = folder / role / f"{role}-lan_floor.png"
            require(frame.stat().st_size > 32 and frame.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"),
                    f"{role} missing capture")
            meta[role]["capture_sha256"] = digest(frame)
        report.update(result="PASS", floor=floors[0])
        print("PASS local memory game pair", floors[0])
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        for role, process in games.items():
            if process.poll() is None:
                process.terminate()
            meta[role]["exit_code"] = process.wait()
        for role in meta:
            (folder / role / "reference.request").unlink(missing_ok=True)
        report["elapsed_ms"] = round((time.monotonic() - first) * 1000)
        (folder / "result.json").write_text(json.dumps(report, indent=2), encoding="utf8")


if __name__ == "__main__":
    main()
