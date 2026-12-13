"""Build a local frame-time report from successful, matching PS3 walk runs."""
import argparse
import html
import json
from pathlib import Path

import cadence
from summary import decode, require, stats


def travel(path):
    info = json.loads((path / "build.json").read_bytes())
    review = json.loads((path / "assessment.json").read_bytes())
    require(info["run"] == path.name == review["run"] and review["status"] == "PASS"
            and info["scenario"] == "walk" and review["environment"] == "DEX",
            "expected a verified DEX walk")
    with (path / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        header, samples, dropped = decode(log, info)
        require(dropped == 0, "incomplete timing data")
        log.seek(0)
        events = [json.loads(row[4:]) for row in log if row.startswith("BNY {")]
        log.seek(0)
        recorded = any(row.startswith("BNY_FLIP drained=") for row in log)
    labels = cadence.phases(samples, events, "walk")
    rows = [(sample, leg) for sample, (kind, leg) in zip(samples, labels) if kind == "travel"]
    require({leg for _, leg in rows} == {1, 2} and all(not s.failures for s, _ in rows),
            "expected two complete travel legs without GPU failures")
    summary = stats([s for s, _ in rows], header)
    gcm = cadence.measure(path, "travel")["phases"]["travel"] if recorded else None
    return dict(run=path.name, commit=html.escape(info["commit"][:8]), seed=int(header["seed"]),
                resolution=[header["width"], header["height"]], summary=summary, gcm=gcm,
                points=[[s.frame, leg, s.tick, s.dt, s.wait_us, s.triangles, s.draws, s.uploads]
                        for s, leg in rows])


def render(paths):
    runs = [travel(path) for path in paths]
    require(all(r["seed"] == runs[0]["seed"] and r["resolution"] == runs[0]["resolution"]
                for r in runs), "different seed or resolution")
    options, lines = [], []
    for i, run in enumerate(runs):
        g = run["gcm"]
        s = run["summary"]
        f = s["frame_ms"]
        name = html.escape(run["run"])
        options.append(f'<option value="{i}">{i+1} / {name}</option>')
        rate = f'{g["fps"]:.2f}' if g else '—'
        lines.append(f'<tr><th>{i+1} &nbsp; {name}</th><td>{run["commit"]}</td>'
                     f'<td>{s["frames"]:,}</td><td>{s["fps"]:.2f}</td><td>{rate}</td>'
                     f'<td>{f["p50"]:.2f}</td><td>{f["p95"]:.2f}</td><td>{f["max"]:.2f}</td>'
                     f'<td>{s["stalls_100ms"]}</td><td>{s["ticks_per_second"]:.2f}</td></tr>')
    width, height = runs[0]["resolution"]
    # Script receives only validated counters, never strings from game logs.
    data = json.dumps([r["points"] for r in runs], separators=(',', ':'))
    return (PAGE.replace("@@SEED@@", str(runs[0]["seed"])).replace("@@SIZE@@", f"{width} × {height}")
            .replace("@@OPTIONS@@", "".join(options)).replace("@@TABLE@@", "".join(lines))
            .replace("@@DATA@@", data))


PAGE = """<!doctype html>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Barony · PS3 frame timings</title>
<style>
body{background:#10151b;color:#dae1e4;font:15px/1.55 system-ui;margin:4vh auto;max-width:1120px;padding:0 18px}
h1{font-size:26px;margin:6px 0}h2{font-size:19px;margin:32px 0 12px}
small,label{color:#83d6dd;letter-spacing:.08em}section{overflow:auto}
table{width:100%;border-collapse:collapse;white-space:nowrap;font:14px/1.5 monospace}
th,td{padding:9px 8px;border-bottom:1px solid #303d4b;text-align:right}
th:first-child{text-align:left}thead{color:#b5c4cf}tbody tr.active{background:#203540;color:#a4f0ec}
select,output{font:14px/1.6 monospace;color:#d4ecf4}select{padding:4px;background:#1e2e39;margin:4px 8px}
svg,input{display:block;width:100%}svg{background:#0a1016;margin:12px 0;touch-action:pan-y}
input{accent-color:#87d7e2;margin:10px 0}p{color:#acbfc9;max-width:94ch}b{color:#f2c68c}
</style>
<small>BARONY / PS3 &nbsp; · &nbsp; DEX &nbsp; · &nbsp; @@SIZE@@ &nbsp; · &nbsp; SEED @@SEED@@</small>
<h1>Frame times across two floors</h1>
<p>Each run starts from the same save. The route can change with combat and pathfinding.
Travel includes slow frames and excludes loading between floors and scripted screenshots.</p>
<section><table><thead><tr><th>Run</th><th>Source</th><th>Frames</th><th>FPS</th><th>Display FPS</th>
<th>p50 ms</th><th>p95 ms</th><th>Max ms</th><th>&gt;100 ms</th><th>Ticks/s</th></tr></thead>
<tbody>@@TABLE@@</tbody></table></section>
<p>FPS covers every travel frame. Display FPS counts completed flips from hardware timestamps
for whole sampling windows inside each floor. A dash means that the build predates flip tracking.</p>
<h2>Inspect an individual frame</h2>
<label>RUN<select id="run">@@OPTIONS@@</select></label>
<label>FLOOR<select id="floor"><option value="0">Both</option><option value="1">1</option><option value="2">2</option></select></label>
<svg id="plot" viewBox="0 0 1000 265" aria-label="Frame time by frame index, capped visually at 66.7 milliseconds"></svg>
<input id="scrub" type="range" min="0" value="0" aria-label="Frame index">
<output id="details" aria-live="polite"></output>
<p>The cyan line shows submission interval. <b>Amber marks the 16.67 ms budget for 60 FPS.</b>
The chart clips spikes above 66.7 ms. Select a frame for its exact time, GPU wait, triangles,
draws and uploads. GPU wait can span work begun on an earlier frame.</p>
<script>
const all=@@DATA@@, by=id=>document.getElementById(id);
const run=by('run'),floor=by('floor'),plot=by('plot'),scrub=by('scrub');
let points=[];
const x=i=>48+940*i/Math.max(1,points.length-1), y=us=>246-224*Math.min(1,us/66667);
function focusFrame(){
 const i=Number(scrub.value),[frame,leg,tick,dt,wait,tri,draws,uploads]=points[i];
 by('pointer').setAttribute('transform','translate('+x(i)+' 0)');
 by('details').textContent=['Floor '+leg,'Frame '+frame,'Tick '+tick,(dt/1000).toFixed(2)+' ms',
   'GPU wait '+(wait/1000).toFixed(2)+' ms',tri+' triangles',draws+' draws',uploads+' uploads'].join('   ·   ');
}
function redraw(){
 points=all[+run.value].filter(p=>!+floor.value || p[1]===+floor.value);
 document.querySelectorAll('tbody tr').forEach((tr,i)=>tr.classList.toggle('active',i===+run.value));
 let markup='';
 for(let j=0;j<5;j++){
   const v=j*1000000/60,h=y(v),color=j===1?'#f2c68c':'#354553';
   markup+='<path stroke="'+color+'" d="M48 '+h+'H988"/><text fill="#bac7cd" x="4" y="'+(h+4)+'" font-size="12">'+(v/1000).toFixed(1)+'</text>';
 }
 let d='',worst=0;
 points.forEach((p,i)=>{
   const edge=!i||points[i-1][1]!==p[1];
   if(edge&&i) markup+='<path stroke="#bac7cd" stroke-dasharray="4 4" d="M'+x(i)+' 8V246"/>';
   if(p[3]>points[worst][3])worst=i;
   d+=(edge?'M':'L')+x(i).toFixed(2)+' '+y(p[3]).toFixed(2);
 });
 plot.innerHTML=markup+'<path stroke="#7adade" fill="none" stroke-width="1" d="'+d+'"/><path id="pointer" stroke="white" d="M0 6V246"/>';
 scrub.max=points.length-1;scrub.value=worst;focusFrame();
}
plot.onpointermove=plot.onpointerdown=e=>{
 const rect=plot.getBoundingClientRect();
 scrub.value=Math.round((((e.clientX-rect.left)/rect.width)*1000-48)/940*(points.length-1));focusFrame();
};
run.onchange=floor.onchange=redraw;scrub.oninput=focusFrame;run.selectedIndex=all.length-1;redraw();
</script>"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("runs", type=Path, nargs="+")
    args = parser.parse_args()
    args.output.write_text(render(args.runs), encoding="utf-8")
