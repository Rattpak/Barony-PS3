"""Read-only comparison of the private seed-371970 floor with a warm host frame."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
from PIL import Image


# Coordinates in the 1280 x 720 logical UI, excluding toast notifications,
# animated hands, cursors, the crosshair and the changing achievement banner.
PATCHES = {
    "ceiling": (100, 55, 1180, 180),
    "wall": (10, 250, 230, 415),
    "door": (710, 310, 830, 445),
    "floor": (510, 475, 735, 600),
    "hud": (426, 13, 840, 36),
    "hotbar": (422, 652, 788, 689),
    "health": (18, 642, 145, 658),
    "mana": (18, 676, 130, 693),
}

TEXT = {
    "level": (450, 13, 600, 36),
    "experience": (735, 13, 827, 36),
    "health": (20, 642, 54, 658),
    "mana": (20, 676, 54, 693),
}


def require(value, reason):
    if not value:
        raise ValueError(reason)


def compare(host, dex, rect):
    x0, y0, x1, y1 = rect
    n = (x1 - x0) * (y1 - y0)
    reference = host.load()
    rendered = dex.load()
    hsum = dsum = error = 0
    for y in range(y0, y1):
        hy = (2*y+1) * host.height // 1440
        py = (2*y+1) * dex.height // 1440
        for x in range(x0, x1):
            hx = (2*x+1) * host.width // 2560
            px = (2*x+1) * dex.width // 2560
            hr,hg,hb = reference[hx,hy][:3]
            dr,dg,db = rendered[px,py][:3]
            hsum += hr + hg + hb
            dsum += dr + dg + db
            error += abs(hr-dr) + abs(hg-dg) + abs(hb-db)
    return dict(host_rgb_mean=round(hsum/(3*n), 3), dex_rgb_mean=round(dsum/(3*n), 3),
                mean_absolute_channel_error=round(error/(3*n), 3))


def hud(image):
    # Measure the native white glyph coverage independently of the pixel
    # center comparison. Bounds and area are in logical UI pixels.
    scale = image.width / 1280
    data = image.load()
    text = {}
    for name, rect in TEXT.items():
        x0, y0, x1, y1 = (round(v * scale) for v in rect)
        points = [(x, y) for y in range(y0, y1) for x in range(x0, x1)
                  if min(data[x, y][:3]) > 180]
        if not points:
            text[name] = None
            continue
        xs, ys = zip(*points)
        bounds = (min(xs), min(ys), max(xs)+1, max(ys)+1)
        text[name] = dict(bounds=[round(v/scale, 3) for v in bounds],
                          area=round(len(points)/(scale*scale), 3))
    cx, cy = image.width//2, image.height//2
    center = data[cx, cy][:3]
    return dict(size=image.size, text=text, crosshair_center_rgb=center)


def report(host, dex, loading):
    identity = json.loads((dex/"build.json").read_text(encoding="utf-8-sig"))
    reference = json.loads((host/"result.json").read_text(encoding="utf-8-sig"))
    content = json.loads((dex/"content.json").read_text(encoding="utf-8-sig"))
    require(identity["run"] == dex.name and host.name == "host-"+reference["run"],
            "run directory mismatch")
    require(reference["seed"] == identity["seed"] == 371970, "unexpected seed for these patches")
    require(reference["result"] == "PASS" and
            reference["content_sha256"] == content["content_sha256"], "host or content mismatch")
    require(identity["scenario"] in (("reload","quiet") if loading else ("quiet",)),
            "expected quiet DEX run or explicit --early-reload")
    hold = reference["phases"]["reload"]["quiet"]
    require(hold["camera_begin"] == hold["camera_end"] == [8.5,26.5,-4.5,0,0] and
            hold["warm_ticks"] >= 120, "expected stationary warm host camera")
    name = "reload" if loading else "quiet"
    log = (dex/"tty.log").read_text(encoding="utf-8-sig",errors="replace")
    rows = [json.loads(s) for s in re.findall(r"^BNY (\{.+\})",log,re.M)]
    require(all(r["run"] == dex.name and r["build"] == identity["build"] and
                r["result"] == "PASS" for r in rows), "mixed or failed DEX run")
    require(any(r["stage"] == "reload" and "mapseed=784521445 " in r["detail"] and
                "tiles=3801358116 " in r["detail"] for r in rows), "incorrect map")
    require(any(r["stage"] == "capture" and r["detail"] == name for r in rows),
            "missing capture milestone")
    src = host/"profile"/"reload-quiet_end.png"
    dst = dex/(name+".ppm")
    require(sha256(src.read_bytes()).hexdigest() == reference["captures"][src.name],
            "host capture changed")
    with Image.open(src) as a, Image.open(dst) as b:
        sizes = {(1280,720),(1920,1080)}
        require(a.size in sizes and b.size in sizes, "unexpected capture size")
        require(a.mode in ("RGB","RGBA") and b.mode == "RGB", "unexpected capture color mode")
        return dict(host=host.name,dex=dex.name,dex_stage=name,dex_sha256=sha256(dst.read_bytes()).hexdigest(),
                    hud=dict(host=hud(a), dex=hud(b)),
                    patches={k:compare(a,b,rect) for k,rect in PATCHES.items()})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host",type=Path)
    parser.add_argument("dex",type=Path)
    parser.add_argument("--early-reload",action="store_true",
                        help="compare the DEX frame during initial light convergence")
    args=parser.parse_args()
    try:
        print(json.dumps(report(args.host,args.dex,args.early_reload),indent=2))
    except (OSError,ValueError,KeyError,TypeError) as err:
        raise SystemExit(f"quiet comparison invalid  {err}") from None
