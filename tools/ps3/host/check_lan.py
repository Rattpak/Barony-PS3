"""Check individual LAN traces, then compare two independent game processes."""
import json
from pathlib import Path
import re
import sys

LAN = {"lan-host", "lan-client"}


def require(value, reason):
    if not value:
        raise ValueError(reason)


def stages(scenario):
    require(scenario in LAN, "unknown LAN role")
    host = scenario == "lan-host"
    result = ["first_frame", "title", "menu", "lan_listen" if host else "lan_connect",
              "lan_lobby", "lan_peer", "lan_ready", "lan_start", "lan_floor",
              "lan_moved", "lan_disconnect"]
    if host:
        result.append("lan_recovered")
    return result + ["quit_request"]


def captures(scenario):
    require(scenario in LAN, "unknown LAN role")
    return ["lan_floor"]


def verify(events, info, dex):
    role = info["scenario"]
    expected = stages(role)
    slot = int(role == "lan-client")
    names = []
    rows = {}
    for event in events:
        for key in ("run", "build", "seed", "scenario"):
            require(event[key] == info[key], f"stale LAN event in {key}")
        name = event["stage" if dex else "milestone"]
        require(event["result"] == "PASS", f"{role} failed at {name}")
        if name not in expected:
            require(not name.startswith("lan_"), f"unexpected LAN event {name}")
            continue
        names.append(name)
        if dex:
            state = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)(?= |$)", event["detail"])}
            require(state.get("synthetic") == 1, f"missing input marker at {name}")
        else:
            state = dict(event)
            for src, dst in (("game_key", "key"), ("map_seed", "mapseed"), ("tiles_fnv1a", "tiles"),
                             ("map_width", "w"), ("map_height", "h")):
                state[dst] = event.get(src)
            require(state.get("pad") == 1, f"missing virtual pad at {name}")
        rows[name] = state
    require(names == expected, f"wrong {role} order {names!r}")
    for name in ("lan_peer", "lan_ready", "lan_start", "lan_floor", "lan_moved"):
        state = rows[name]
        for key, value in dict(slot=slot, localpad=1, peer=1, direct=1).items():
            require(state.get(key) == value, f"{role} {name} expected {key}={value}")
    for name, level in (("lan_start", 0), ("lan_floor", 1), ("lan_moved", 1)):
        state = rows[name]
        require(state.get("key") == info["seed"] and state.get("level") == level,
                f"{role} wrong game key or level at {name}")
        require(state.get("paused") == 0 and all((state.get(k) or 0) > 0 for k in ("w", "h", "tiles")),
                f"{role} invalid world at {name}")
    floor = rows["lan_floor"]
    require((floor.get("mapseed") or 0) > 0 and floor["mapseed"] == rows["lan_moved"]["mapseed"],
            "floor seed unavailable or changed")
    if slot == 0:
        recovered = rows["lan_recovered"]
        require(recovered.get("peer") == 0 and recovered.get("localpad") == 1 and
                recovered.get("level") == 1 and recovered.get("mapseed") == floor["mapseed"],
                "host did not recover after disconnect")
    return {name: floor[name] for name in ("key", "mapseed", "level", "w", "h", "tiles")}


def check(folder):
    info = json.loads((folder / "build.json").read_text())
    log = (folder / "tty.log").read_text(encoding="utf8", errors="replace")
    events = [json.loads(row) for row in re.findall(r'BNY (\{.+\})', log)]
    floor = verify(events, info, True)
    print(f"PASS {info['scenario']} DEX trace {floor}")
    return floor


def pair(target, workstation):
    dex = json.loads((target / "build.json").read_text())
    pc = json.loads((workstation / "lan.json").read_text())
    report = workstation / "pair.json"
    report.write_text(json.dumps(dict(result="FAIL", workstation=pc["run"], dex=dex["run"])),
                      encoding="utf8")
    require(pc["result"] == "PASS" and pc["target_run"] == dex["run"], "unpaired LAN run")
    require({dex["scenario"], pc["scenario"]} == LAN, "expected opposite LAN roles")
    require(pc["content_sha256"] == json.loads((target / "content.json").read_text())["content_sha256"],
            "content mismatch")
    pc_events = (workstation / "profile/events.jsonl").read_text(encoding="utf8").splitlines()
    pc_floor = verify([json.loads(row) for row in pc_events], pc, False)
    dex_floor = check(target)
    require(pc_floor == dex_floor, f"floor mismatch workstation={pc_floor} DEX={dex_floor}")
    result = dict(result="PASS", workstation=pc["run"], dex=dex["run"],
                  server="DEX" if dex["scenario"] == "lan-host" else "workstation", floor=pc_floor)
    report.write_text(json.dumps(result, indent=2), encoding="utf8")
    print(json.dumps(result))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: check_lan.py DEX_FOLDER WINDOWS_FOLDER")
    pair(Path(sys.argv[1]), Path(sys.argv[2]))
