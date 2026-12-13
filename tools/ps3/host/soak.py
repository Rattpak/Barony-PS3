"""Run the timed single-player soak or its shorter smoke test on Windows."""
import argparse
import json
import re

from survival import run
from check_survival import require
from test import BASE_FLOORS, OUT


def verify(folder, info):
    from check_soak import check_folder
    return check_folder(folder, info)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seed", type=int, choices=tuple(BASE_FLOORS), default=371970)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--smoke", action="store_true", help="two 15 second movement intervals")
    mode.add_argument("--full", action="store_true", help="twelve 300 second movement intervals")
    mode.add_argument("--verify", metavar="RUN_ID", help="recheck a successful archive")
    args = parser.parse_args()
    if args.verify:
        require(re.fullmatch(r"[0-9a-f]{32}", args.verify), "invalid run ID")
        folder = OUT / "runs" / ("host-" + args.verify)
        info = json.loads((folder / "result.json").read_text())
        require(info["run"] == args.verify and info["result"] == "PASS" and
                info["scenario"] in ("soak", "soaksmoke") and info["exit_code"] == 0,
                "wrong or failed run")
        print(verify(folder, info)[0])
    else:
        run(args.seed, "soaksmoke" if args.smoke else "soak", verify, 300 if args.smoke else 7200)
