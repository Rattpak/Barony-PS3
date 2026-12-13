"""Prepare or launch the Windows side of one direct two-machine test."""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import time
import uuid

from check_lan import require, verify
from test import OUT, CONTENT, BASE_CONTENT, archive, stage, digest


def route():
    # Read the selected interface and source. Do not open a discovery socket,
    # touch the console, or change the workstation's network configuration.
    script = r"""
$ErrorActionPreference = 'Stop'
$addresses = @(Get-NetIPAddress -IPAddress '10.1.1.1' -AddressFamily IPv4 -AddressState Preferred)
$route = @(Find-NetRoute -RemoteIPAddress '10.1.1.2')
if ($addresses.Count -ne 1 -or $route.Count -ne 2 -or $route[0].IPAddress -ne '10.1.1.1' -or
    $route[0].InterfaceIndex -ne $addresses[0].InterfaceIndex -or
    $route[1].InterfaceIndex -ne $addresses[0].InterfaceIndex) {
    throw "Unexpected DEX route. $($addresses | Out-String) $($route | Out-String)"
}
[ordered]@{interface=$addresses[0].InterfaceIndex; source=$route[0].IPAddress; peer='10.1.1.2'} |
    ConvertTo-Json -Compress
"""
    output = subprocess.check_output(["pwsh", "-NoProfile", "-NonInteractive", "-Command", script],
                                     text=True, timeout=30)
    return json.loads(output)


def stage_profile(profile):
    require(profile.resolve() == profile, "redirected private profile")
    profile.mkdir(parents=True)
    for tree in ("data", "lang", "items"):
        for asset in (CONTENT / tree).rglob("*"):
            if asset.is_file() and asset.suffix.lower() in (".json", ".txt"):
                dest = profile / asset.relative_to(CONTENT)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(asset, dest)


def previous_files(run):
    require(re.fullmatch("[a-f0-9]{32}", run), "invalid previous Windows run ID")
    folder = OUT / "runs" / ("host-" + run)
    require(folder.resolve() == folder, "redirected LAN session")
    record = json.loads((folder / "lan.json").read_bytes())
    manifest = (folder / "reference.json").read_bytes()
    build = json.loads(manifest)
    require(record["run"] == run and record["scenario"] in ("lan-host", "lan-client")
            and record["revision"] == build["revision"] and build["configuration"] == "Release",
            "expected an archived Windows LAN session")
    hashes = {name: item["sha256"].lower() for name, item in build["files"].items()
              if name == "barony_scenario.exe" or name.lower().endswith(".dll")}
    hashes["barony_scenario.map"] = record["artifacts"]["barony_scenario.map"]
    require(hashes == record["artifacts"] and hashes["barony_scenario.exe"] == record["build"],
            "archived dependency list changed")
    stamp = hashlib.sha256(json.dumps(hashes, sort_keys=True).encode()).hexdigest()
    root = OUT / "host/archive" / stamp
    require(root.resolve() == root and record["archive"] == root.relative_to(OUT).as_posix(),
            "invalid LAN archive identity")
    require({path.name for path in root.iterdir()} == set(hashes), "unexpected archive files")
    for name, expected in hashes.items():
        path = root / name
        require(path.resolve() == path and path.parent == root and path.is_file()
                and digest(path) == expected, f"changed LAN archive file {name}")
    return root / "barony_scenario.exe", manifest, hashes


def prepare(args):
    require(0 < args.seed <= 0x7fffffff, "invalid seed")
    require(30 <= args.timeout <= 3600, "invalid timeout")
    require(re.fullmatch(r"[0-9a-f]{16}", args.target_run), "invalid target run ID")
    role = "lan-" + args.role
    if not args.prepare_only:
        target = OUT / "runs" / args.target_run / "build.json"
        identity = json.loads(target.read_text())
        require(identity["run"] == args.target_run and identity["configuration"] == "Debug" and
                identity["seed"] == args.seed and {identity["scenario"], role} == {"lan-host", "lan-client"},
                "target run identity, configuration, role or seed mismatch")
    if args.previous_windows:
        exe, manifest, hashes = previous_files(args.previous_windows)
        build = json.loads(manifest)
    else:
        exe = OUT / "host/build/Release/barony_scenario.exe"
        manifest = (exe.parent / "reference.json").read_bytes()
        build = json.loads(manifest)
        require(exe.name in build["files"], "rebuild with -Scenario")
        for name, record in build["files"].items():
            require(record["sha256"].lower() == digest(exe.parent / name), f"hash mismatch for {name}")
    # Older archives could contain a stock, unrestricted UDP configuration.
    dumpbin = (OUT / "host/build/dumpbin.path").read_text().strip()
    imports = subprocess.check_output([dumpbin, "/nologo", "/imports", exe], text=True, errors="replace")
    require(not re.search(r"\bSDLNet_(UDP_|Resolve|TCP_Open|GetLocalAddresses)", imports),
            "unrestricted SDL_net imports in host executable")
    if not args.previous_windows:
        exe, hashes = archive(exe, build)
    # Reuse the staged private tree. The installation is not opened here.
    data = stage(OUT / "host/archive", True)
    require(data["content_sha256"] == BASE_CONTENT, "unexpected private data fingerprint")
    run = uuid.uuid4().hex
    folder = OUT / "runs" / ("host-" + run)
    profile = folder / "profile"
    stage_profile(profile)
    (folder / "reference.json").write_bytes(manifest)
    info = dict(data, run=run, target_run=args.target_run, scenario=role, seed=args.seed,
                build=digest(exe), revision=build["revision"], artifacts=hashes,
                archive=exe.parent.relative_to(OUT).as_posix(), result="PREPARED")
    print(folder, flush=True)
    return info, folder, exe


def launch(info, folder, exe, timeout):
    profile = folder / "profile"
    info["route"] = route()
    request = profile / "reference.request"
    request.write_text(f"{info['run']} {info['scenario']} {info['seed']} {info['build']} pad\n")
    log = profile / "events.jsonl"
    first = time.monotonic()
    seen = 0
    try:
        with subprocess.Popen([exe, "-windowed", "-nosound", f"-datadir={CONTENT}"], cwd=profile) as game:
            try:
                while True:
                    finished = game.poll() is not None
                    lines = log.read_text(encoding="utf8").splitlines(keepends=True) if log.exists() else []
                    for row in lines[seen:]:
                        if not row.endswith("\n"):
                            break
                        event = json.loads(row)
                        print(event["milestone"], event["result"], flush=True)
                        seen += 1
                    if finished:
                        break
                    require(time.monotonic() - first < timeout, "Windows LAN peer timed out")
                    time.sleep(0.2)
            finally:
                if game.poll() is None:
                    game.terminate()
                info["exit_code"] = game.wait()
        require(info["exit_code"] == 0, "Windows LAN game failed")
        events = [json.loads(line) for line in log.read_text(encoding="utf8").splitlines()]
        info["floor"] = verify(events, info, False)
        image = profile / (info["scenario"] + "-lan_floor.png")
        require(image.stat().st_size > 32 and image.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"),
                "missing or invalid Windows LAN capture")
        info["capture_sha256"] = digest(image)
        game_log = (profile / "log.txt").read_text(encoding="utf8", errors="replace")
        require("items.json hash verified successfully." in game_log and
                "shutting down SDL and its subsystems..." in game_log, "incomplete Windows LAN game log")
        info["result"] = "PASS"
    finally:
        request.unlink(missing_ok=True)
        info["elapsed_ms"] = round((time.monotonic() - first) * 1000)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--target-run", required=True)
    parser.add_argument("--previous-windows", help="reuse verified binaries from a Windows LAN run ID")
    parser.add_argument("--role", choices=["host", "client"], required=True)
    parser.add_argument("--seed", type=int, default=371970)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--prepare-only", action="store_true",
                        help="stage a fresh private profile without network checks or process launch")
    args = parser.parse_args()
    info, folder, exe = prepare(args)
    report = folder / "lan.json"
    report.write_text(json.dumps(info, indent=2), encoding="utf8")
    if args.prepare_only:
        print("PREPARED without launching or checking network routes")
        return
    info["result"] = "FAIL"
    try:
        launch(info, folder, exe, args.timeout)
    except Exception as error:
        info["error"] = str(error)
        raise
    finally:
        report.write_text(json.dumps(info, indent=2), encoding="utf8")
    print("PASS Windows LAN peer", flush=True)


if __name__ == "__main__":
    main()
