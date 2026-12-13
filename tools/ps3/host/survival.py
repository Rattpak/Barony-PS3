"""Exercise the Wizard hotbar, survival, permadeath and restart in a fresh host profile."""
import argparse
import json
import os
import re
import subprocess
import time
import uuid

from check_survival import check_folder, require
from lan import stage_profile
from test import BASE_CONTENT, CONTENT, OUT, archive, digest, stage


def run(seed, scenario="survival", verify=check_folder, timeout=210):
    """Run a scripted single-player diagnostic in a new, isolated profile."""
    require(scenario in {"survival", "soaksmoke", "soak"}, "unknown single-player diagnostic")
    require(0 < seed <= 0x7fffffff, "invalid seed")
    exe = OUT / "host/build/Release/barony_scenario.exe"
    manifest = (exe.parent / "reference.json").read_bytes()
    build = json.loads(manifest)
    require(exe.name in build["files"], "build the Windows scenario first")
    for name, record in build["files"].items():
        require(record["sha256"].lower() == digest(exe.parent / name), f"binary mismatch {name}")
    exe, hashes = archive(exe, build)
    data = stage(OUT / "host/archive", True)
    require(data["content_sha256"] == BASE_CONTENT, "private staged content changed")
    run_id = uuid.uuid4().hex
    folder = OUT / "runs" / ("host-" + run_id)
    profile = folder / "profile"
    stage_profile(profile)
    (folder / "reference.json").write_bytes(manifest)
    info = dict(data, run=run_id, scenario=scenario, seed=seed, build=digest(exe),
                revision=build["revision"], artifacts=hashes, archive=exe.parent.relative_to(OUT).as_posix(),
                environment="host", controller="virtual-ds3", result="FAIL")
    print(folder, flush=True)
    (profile / "reference.request").write_text(f"{run_id} new {seed} {info['build']} {scenario}\n")
    started = time.monotonic()
    try:
        game = subprocess.run([exe, "-windowed", "-nosound", f"-datadir={CONTENT}"],
                              cwd=profile, env=dict(os.environ, BARONY_HOST_1080P="0"), timeout=timeout)
        info["exit_code"] = game.returncode
        game.check_returncode()
        info["evidence"], info["captures"] = verify(folder, info)
        info["result"] = "PASS"
        print(info["evidence"])
    finally:
        info["duration_ms"] = round((time.monotonic() - started) * 1000)
        (folder / "result.json").write_text(json.dumps(info, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--seed", type=int, default=371970)
    mode.add_argument("--verify", metavar="RUN_ID", help="recheck an archived successful host run offline")
    args = parser.parse_args()
    if args.verify:
        require(re.fullmatch(r"[0-9a-f]{32}", args.verify), "invalid run ID")
        folder = OUT / "runs" / ("host-" + args.verify)
        info = json.loads((folder / "result.json").read_text())
        require(info["run"] == args.verify and info["result"] == "PASS" and
                info["scenario"] == "survival" and info["exit_code"] == 0, "wrong or failed run")
        print(check_folder(folder, info)[0])
    else:
        run(args.seed)
