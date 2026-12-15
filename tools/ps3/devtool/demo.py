"""In-memory test console. This module makes no network connections."""
from itertools import count, cycle
import json
import math
from queue import Empty, Queue
import time

from bridge import MIB, PS3, validate


def sample(n):
    wave = math.sin(n * .15) + .35 * math.sin(n * .69)
    fps = round(27.6 + 1.65 * wave - (5.6 if n % 61 in (14, 15) else 0), 1)
    images = int((11 + wave * .4) * MIB)
    text = int((5.4 + wave * .85) * MIB)
    pools = dict(images=images, text=text, names=458752, voxels=17*MIB,
                 entities=int((7 + wave * .3) * MIB), stats=1253376,
                 map=49152, spells=n % 4 * 32768, audio=8650752, saves=5*MIB,
                 rimages=images, rtext=text)
    return dict(state="playing", build="development", map="The Mines", region="Mines", level=3,
                seed=371970, ticks=n * 25, secret=0, cheats=1, hp=32, max_hp=40, mp=17, max_mp=20,
                fps=fps, ms=round(1000 / fps, 1), max_ms=round(1080 / fps + 3 + wave, 1),
                frame=n * 14, drops=0, xdr_free=64102400 + int(wave * 1500000),
                xdr_total=227540992, rsx_used=176160768, rsx_total=249561088,
                textures=87883776, pools=pools, spu_jobs=32*n,
                spu=dict(us=500000, frames=14, view=int(4500+900*wave), roof=540,
                         voxel=int(6300+1800*wave), wait=147, peak=755, jobs=32, missed=0),
                draws=19348 * n, triangles=1126580 * n,
                uploads=574 * n, waits=42 * n, wait_us=38240 * n)


def simulate(bridge, stop):
    session = "0123456789abcdef"
    seq = count(1)
    incoming = Queue()
    cheats = True

    def emit(kind, when=None, **fields):
        if kind == "stats":
            fields.update(cheats=cheats, cheats_control=True, screenshot=False, xmb=True)
            if fields["frame"] // 14 % 43 == 28:
                fields["max_ms"] = 165.4
        msg = dict(v=1, session=session, type=kind, seq=next(seq), **fields)
        bridge.receive(json.dumps(msg).encode(), PS3, when)

    logs = cycle(("Loaded map The Mines · level 3", "Player 1 assigned to controller 1",
                  "Audio stream ready · 48 kHz stereo", "Room visibility updated",
                  "Inventory opened", "Inventory closed", "Autosave complete"))
    with bridge.lock:
        bridge.load_limits()
        bridge.send = incoming.put
        start = time.monotonic()
        for n in range(1, 122):
            emit("stats", start - (121 - n) * .5, **sample(n))
        for _ in range(4):
            emit("log", text=next(logs))
    n = 121
    while not stop.wait(.5):
        n += 1
        emit("stats", **sample(n))
        if n % 8 == 0:
            emit("log", text=next(logs))
        try:
            while True:
                _, sid, ident, command = incoming.get_nowait().decode("ascii").split(" ", 3)
                validate(command)
                if sid == session:
                    if command in ("/cheats 0", "/cheats 1"):
                        cheats = command.endswith("1")
                    result = "Playing · The Mines · level 3" if command == "/status" else "Accepted in simulation"
                    emit("reply", id=int(ident), ok=True, text=result)
        except Empty:
            pass
