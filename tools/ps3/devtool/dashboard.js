"use strict";
const $ = id => document.getElementById(id);
const text = (id, value) => { $(id).textContent = value ?? "—"; };
const visible = (id, show) => { $(id).hidden = !show; };
const fmt = (n, precision=0) => Number.isFinite(n) ? n.toLocaleString("en-US",
  {minimumFractionDigits:precision, maximumFractionDigits:precision}) : "—";
const ms = n => Number.isFinite(n) ? fmt(n,1)+" ms" : "—";
const mib = n => fmt(n / 1048576,1);
let config, snapshot, seconds=30, cursor=0, paused=false, rows=[], frozen=[], sending=false;
let resultId=0, lastCommand=0, historyIndex=0;
let following=true, lastVisible=0, waiting=0;
let capturing=false, lastIncident="", captureTimer;
const commands=[];

function plot() {
  if($("consolePanel").hidden) return;
  const samples=(snapshot?.samples || []).filter(([age]) => age<=seconds);
  const values=samples.map(sample => sample[1]);
  text("window", seconds+"s");
  text("range", values.length ? fmt(Math.min(...values),1)+"–"+fmt(Math.max(...values),1) : null);
  const canvas=$("chart"), ctx=canvas.getContext("2d");
  const w=canvas.clientWidth, h=canvas.clientHeight, scale=devicePixelRatio || 1;
  canvas.width=w*scale;
  canvas.height=h*scale;
  ctx.scale(scale,scale);
  if (w<80 || h<60) return;
  const top=12, bottom=h-23, left=31, right=w-14;
  const limit=Math.max(40,Math.ceil(Math.max(0,...values)/20)*20);
  const x=age => right-age*(right-left)/seconds;
  const y=fps => bottom-fps*(bottom-top)/limit;
  ctx.font="12px Consolas, monospace";
  ctx.fillStyle="#98a3b1";
  ctx.textAlign="right";
  ctx.textBaseline="middle";
  for(let tick=0;tick<=limit;tick+=limit/4) {
    const py=Math.round(y(tick))+.5;
    ctx.fillText(tick,left-9,py);
    ctx.strokeStyle="#2b323c";
    ctx.beginPath();ctx.moveTo(left,py);ctx.lineTo(right,py);ctx.stroke();
  }
  ctx.textAlign="center";
  const marks=w>470 ? 6 : 3;
  for(let i=0;i<=marks;i++){
    const age=seconds*i/marks;
    ctx.fillText(age ? "−"+age+"s" : "NOW",x(age),h-7);
    ctx.setLineDash([2,4]);
    ctx.beginPath();ctx.moveTo(x(age),top);ctx.lineTo(x(age),bottom);ctx.stroke();
    ctx.setLineDash([]);
  }
  if(!samples.length) {
    ctx.fillText(snapshot?.online ? "Collecting frames…" : "Waiting for frames",w/2,(top+bottom)/2-11);
    return;
  }
  const fill=ctx.createLinearGradient(0,top,0,bottom);
  fill.addColorStop(0,"rgba(146,188,222,.18)");
  fill.addColorStop(1,"rgba(146,188,222,.01)");
  ctx.lineJoin="round";ctx.lineWidth=1.8;ctx.strokeStyle="#9acbf0";
  let start=0;
  for(let i=0;i<samples.length;i++){
    const px=x(samples[i][0]), py=y(samples[i][1]);
    if(i===start) { ctx.beginPath(); ctx.moveTo(px,py); }
    else ctx.lineTo(px,py);
    if (i+1===samples.length || samples[i][0]-samples[i+1][0]>3) {
      ctx.stroke();
      ctx.lineTo(px,bottom);ctx.lineTo(x(samples[start][0]),bottom);ctx.closePath();
      ctx.fillStyle=fill;ctx.fill();
      ctx.fillStyle="#c6e2ff";ctx.fillRect(px-3,py-3,6,6);
      start=i+1;
    }
  }
  for(const event of snapshot?.hitches || []) {
    if(event.age>seconds) continue;
    const px=Math.round(x(event.age))+.5;
    ctx.lineWidth=1;ctx.strokeStyle=event.kind==="frame" ? "#f3b965" : "#ec897a";
    ctx.setLineDash([3,3]);ctx.beginPath();ctx.moveTo(px,top);ctx.lineTo(px,bottom);ctx.stroke();
    ctx.fillStyle=ctx.strokeStyle;ctx.fillRect(px-2,top-2,4,4);
  }
}

function incidents(data) {
  const count=data.hitch_count || 0, events=data.hitches || [];
  const key=[data.stats.session,count,events.at(-1)?.time].join("/");
  if(key===lastIncident) return;
  lastIncident=key;
  text("hitchCount",fmt(count));
  const box=$("hitches"), oldTop=box.scrollTop, previous=box.scrollHeight;
  const lines=document.createDocumentFragment();
  for(const event of events.slice().reverse()) {
    const row=document.createElement("div");
    row.className="incident "+event.kind;
    row.title=event.text;
    for(const value of [event.time.substring(11,19),event.kind==="frame" ? "Frame" : "Gap",
        event.kind==="frame" ? ms(event.ms) : fmt(event.ms/1000,2)+" s", "F "+fmt(event.frame)]) {
      const cell=document.createElement("span"); cell.textContent=value;row.append(cell);
    }
    lines.append(row);
  }
  box.replaceChildren(lines);
  if(!events.length) box.textContent="No incidents recorded";
  else if(oldTop>1) box.scrollTop=oldTop+box.scrollHeight-previous;
}

function memory(id, used, total) {
  const valid=total>0 && used>=0 && used<=total;
  $(id).value=valid ? used/total : 0;
  const caption=valid ? mib(used)+" / "+mib(total)+" MiB" : "Unavailable";
  text(id+"_txt",caption);
  $(id).setAttribute("aria-valuetext",caption);
  $(id).title=valid ? mib(total-used)+" MiB free" : caption;
  return valid;
}

function amount(bytes, signed=false) {
  if(!Number.isFinite(bytes)) return "—";
  const value=Math.abs(bytes), sign=bytes<0 ? "−" : signed && bytes>0 ? "+" : "";
  return sign+(value<1024 ? fmt(value)+" B" : value<1048576 ?
    fmt(value/1024,1)+" KiB" : fmt(value/1048576,2)+" MiB");
}

function showPools(data) {
  const pools=data?.pools || [], stats=data?.stats || {};
  const alerts=pools.filter(p=>p.alert).length;
  visible("poolBadge",!!data?.online && alerts>0);
  text("poolBadge",alerts);
  if($("memoryPanel").hidden) return;
  const xdr=memory("poolXdr",stats.xdr_total-stats.xdr_free,stats.xdr_total);
  const rsx=memory("poolRsx",stats.rsx_used,stats.rsx_total);
  text("poolXdrFree",xdr ? amount(stats.xdr_free)+" free" : null);
  text("poolRsxFree",rsx ? amount(stats.rsx_total-stats.rsx_used)+" free" : null);
  visible("poolTable",pools.length>0);
  visible("poolNote",pools.length>0);
  visible("poolEmpty",!pools.length);
  if(!pools.length) {
    text("poolStatus","");
    text("poolEmpty",!stats.session ? "Waiting for telemetry." :
      !data.online || ["loading","starting"].includes(stats.state) ? "Waiting for memory counters…" :
      !Array.isArray(data.pools) ? "Restart the updated Barony Dev Tool to load pool tracking." :
      "This build reports totals only. Pool tracking requires Barony PS3 1.10 or later.");
    $("poolRows").replaceChildren();
    return;
  }
  const status=!data.online ? "Last sample · offline" :
    alerts ? alerts+(alerts===1 ? " warning" : " warnings") : "No warnings";
  if($("poolStatus").textContent!==status) text("poolStatus",status);
  $("poolStatus").classList.toggle("warn",!!alerts && data.online);

  // Reuse rows so a reading stays selectable as new samples arrive.
  const body=$("poolRows"), headings=$("poolTable").tHead.rows[0].cells;
  const ordered=pools.filter(p=>p.space==="XDR").concat(pools.filter(p=>p.space==="RSX"));
  while(body.rows.length>ordered.length) body.deleteRow(-1);
  ordered.forEach((p,i)=>{
    const row=body.rows[i] || body.insertRow();
    if(row.dataset.pool!==p.id) {
      row.dataset.pool=p.id;
      const name=document.createElement("th"), label=document.createElement("div");
      const tag=document.createElement("span"), detail=document.createElement("small");
      name.scope="row";
      name.title="pool_limits.json key · "+p.id;
      tag.textContent=p.space;
      detail.textContent=p.detail || "";
      label.append(tag,p.label);
      name.append(label,detail);
      row.replaceChildren(name);
      for(let col=1;col<headings.length;col++) row.insertCell().dataset.label=headings[col].textContent;
    }
    row.classList.toggle("warn",p.alert);
    row.classList.toggle("video",p.space==="RSX");
    [p.bytes,p.peak,p.delta,p.warn].forEach((n,j)=>{
      const cell=row.cells[j+1];
      const key=n==null ? "" : String(n);
      if(cell.dataset.bytes===key) return;
      cell.dataset.bytes=key;
      cell.textContent=amount(n,j===2);
      cell.title=n==null ? "" : fmt(n)+" bytes";
    });
    const state=p.alert ? "Warning" : p.warn==null ? "—" : p.bytes>=p.warn ? "High" : "OK";
    if(row.cells[5].textContent!==state) row.cells[5].textContent=state;
  });
}

function show(data) {
  const s=data.stats, alive=data.online;
  $("connection").className=alive ? "online" : s.session ? "lost" : "";
  text("status",alive ? "Connected" : s.session ? "Offline" : "Waiting");
  const notice=data.error || (!alive && (s.session ? "Telemetry paused. Showing the last reported values." :
    "Waiting for Barony on the dedicated PS3 connection."));
  visible("notice",!!notice);
  text("notice",notice || "");
  text("map",s.map || s.region || (s.state==="menu" ? "Main menu" : s.state ? "Barony" : "Awaiting telemetry"));
  text("state",s.state);visible("state",!!s.state);
  text("level",s.level>=0 ? (s.secret ? "Secret level " : "Level ")+s.level+
    (s.region && s.region!==s.map ? " · "+s.region : "") : "Game session");
  text("seed",s.level>=0 ? s.seed : null);
  for(const key of ["frame","ticks"]) text(key,fmt(s[key]));
  for(const key of ["hp","mp"]) text(key,s["max_"+key]>0 ? s[key]+" / "+s["max_"+key] : null);
  text("fps",fmt(s.fps,1));text("ms",ms(s.ms));text("max_ms",ms(s.max_ms));
  memory("xdr",s.xdr_total-s.xdr_free,s.xdr_total);
  memory("rsx",s.rsx_used,s.rsx_total);
  showPools(data);
  text("spu",s.spu_jobs==null || s.spu_jobs===4294967295 ? "SPU jobs unavailable" : "SPU jobs "+fmt(s.spu_jobs));
  for(const key of ["draws","triangles","uploads","waits"])
    text(key,fmt(s[key+"_per_frame"],key==="waits" ? 1 : 0));
  text("wait",ms(s.wait_us_per_frame/1000));
  text("textures",s.textures==null ? null : mib(s.textures)+" MiB");
  text("drops","Telemetry drops "+fmt(s.drops));
  text("build",s.build ? s.build+" build" : "");
  text("session",s.session ? "Session "+s.session : "");
  text("freshness",data.age==null ? "" : "Last sample "+fmt(data.age,1)+"s ago");
  permissions();
  if(!$("consolePanel").hidden) {
    incidents(data);
    plot();
    if (!paused && (data.events.length || !$("entries").firstChild)) renderLog();
  }
  const reply=data.results.at(-1);
  if (reply && reply.n>resultId) {
    resultId=reply.n;
    outcome(reply.kind,"#"+reply.id+"  "+reply.text);
  }
}

function category(row) {
  return row.kind==="game" && /\b(error|failed|warn(ing)?|fatal|exception)\b/i.test(row.text) ? "warn" : row.kind;
}

function atEnd(box) {
  return box.scrollHeight-box.clientHeight-box.scrollTop<=1;
}

function renderLog(reset=false) {
  const box=$("entries"), group=$("category").value, query=$("filter").value.trim().toLowerCase();
  const matches=(paused ? frozen : rows).filter(row => {
    if(query && !row.text.toLowerCase().includes(query)) return false;
    if(group==="commands") return !!row.id;
    if(group==="errors") return ["error","timeout","warn"].includes(category(row));
    return group==="all" || row.kind===group;
  });
  // Hold the actual visible rows while reading. A pixel offset alone would drift
  // each time the rolling window evicted a row, particularly with wrapped text.
  if (!reset && (!following || !atEnd(box))) {
    following=false;
    waiting=matches.reduce((n,row)=>n+Number(row.n>lastVisible),0);
    updateFollow();
    return;
  }
  following=true;
  waiting=0;
  const fragment=document.createDocumentFragment(), listing=matches.slice(-500);
  if (reset || !listing.length || !lastVisible) {
    box.replaceChildren();
    lastVisible=0;
  }
  // Only add new rows in the usual live case. Preserve the other DOM nodes.
  for(const row of listing) {
    if (row.n<=lastVisible) continue;
    const line=document.createElement("div"), time=document.createElement("time");
    const tag=document.createElement("span"), msg=document.createElement("div"), kind=category(row);
    line.className="row "+kind;
    time.textContent=row.time.substring(11);
    tag.textContent=kind;
    msg.textContent=(row.id ? "#"+row.id+"  " : "")+row.text;
    line.append(time,tag,msg);fragment.append(line);
    lastVisible=row.n;
  }
  if (!listing.length) {
    const empty=document.createElement("div");
    empty.className="empty";empty.textContent=rows.length ? "No matching events" : "Waiting for log messages…";
    fragment.append(empty);
  }
  box.append(fragment);
  // Filtered matches also age out of the 5,000-event history.
  while (box.childElementCount>Math.max(1,listing.length)) box.firstElementChild.remove();
  box.scrollTop=box.scrollHeight;
  text("count",(matches.length>500 ? "500 / " : "")+fmt(matches.length)+(matches.length===1 ? " event" : " events"));
  updateFollow();
}

function updateFollow() {
  visible("tracking",following);
  visible("follow",!following);
  text("tracking",paused ? "Paused" : "Following");
  text("follow",waiting ? fmt(waiting)+" new ↓" : "Jump to latest ↓");
  $("follow").title=paused ? "Jump to the end of the paused log" : "Jump to latest and resume following";
}

function trackScroll() {
  if($("consolePanel").hidden) return;
  const bottom=atEnd($("entries"));
  if (following===bottom) return;
  following=bottom;
  if (bottom && waiting) renderLog();
  else updateFollow();
}

function allowed(name) {
  const s=snapshot?.stats;
  if(!config || !snapshot?.online) return false;
  if(name==="/status") return true;
  if(name==="/xmb") return !!s.xmb && ["menu","paused","playing"].includes(s.state);
  if(name==="/cheats") return !!s.cheats_control;
  if(["loading","starting"].includes(s.state)) return false;
  return !config.cheats.includes(name) || (s.cheats && s.hp>0 && s.state==="playing");
}

function permissions() {
  const s=snapshot?.stats || {};
  const name=$("cmd").value.split(" ")[0] || "/status";
  const bounds=config?.ranges[name], valid=!!config && Object.hasOwn(config.commands,name);
  $("send").disabled=sending || !valid || !allowed(name);
  const toggle=$("cheats");
  toggle.disabled=sending || !allowed("/cheats");
  text("cheats",s.cheats_control ? (s.cheats ? "Disable cheats" : "Enable cheats") :
    s.cheats ? "Cheats on" : "Cheats off");
  toggle.classList.toggle("enabled",!!s.cheats);
  toggle.title=s.cheats_control ? "Change cheats in this run" : s.cheats_control==null ?
    "Requires Barony PS3 1.03" : "Requires active solo play in a normal run";
  $("screenshot").disabled=!!(capturing || !snapshot?.online || !s.screenshot ||
    !["menu","playing","paused"].includes(s.state) || snapshot.demo);
  $("screenshot").title=s.screenshot ? "Download the current game frame as a PNG" : "Requires Barony PS3 1.03";
  let hint="";
  if (!snapshot?.online) hint="Commands are disabled until connected.";
  else if(name==="/xmb") hint=!s.xmb ? "Return to XMB requires PS3 build 1.04." :
    allowed(name) ? "Exit the game. Save your progress first." : "Wait for loading to finish.";
  else if(!snapshot.demo && s.cheats_control==null) hint="Screenshots and cheat control require PS3 build 1.03.";
  else if(!valid) hint="Choose a supported game command.";
  else if(name==="/cheats") hint=s.cheats_control ? "/cheats 1 enables cheats. /cheats 0 disables them." : toggle.title;
  else if(!allowed(name)) hint=["starting","loading"].includes(snapshot.stats.state) ?
    "Only /status is available while loading." : "Requires cheats and a living player in game.";
  else if(bounds) hint=name+" requires a number from "+bounds.join(" to ")+".";
  else if(config.cheats.includes(name)) hint=name==="/levelup" ? "Single player or host only." : "Single player only.";
  text("hint",hint);
  visible("hint",!!hint);
}

function outcome(kind,message) {
  $("outcome").className=kind;
  text("outcome",message);
}

async function send(command) {
  if(sending || !snapshot?.online) return;
  if(command==="/xmb" && !confirm("Quit Barony and return to XMB? Unsaved progress will be lost.")) return;
  if(command==="/cheats 1" && !snapshot.stats.cheats &&
      !confirm("Enable cheats? Achievements and score uploads will stay disabled for this run, even if you turn cheats off.")) return;
  sending=true;permissions();
  try {
    const res=await fetch("/api/command",{
      method:"POST",headers:{"Content-Type":"application/json","X-Barony-Token":config.token},
      body:JSON.stringify({command,session:snapshot.stats.session}),signal:AbortSignal.timeout(3000)
    });
    const body=await res.json();
    if(!res.ok) {outcome("error",body.error);return;}
    if(lastCommand!==body.id) outcome("sent","#"+body.id+"  "+command+" · awaiting reply");
    if(commands.at(-1)!==command) commands.push(command);
    if(commands.length>50) commands.shift();
    historyIndex=commands.length;
    $("cmd").value="";
  } catch {
    outcome("error","Send status unknown. Check the log before trying again.");
  } finally { sending=false;permissions(); }
}

async function screenshot() {
  if(capturing || $("screenshot").disabled) return;
  capturing=true;
  clearTimeout(captureTimer);
  text("captureStatus","Transferring frame…");
  permissions();
  try {
    const res=await fetch("/api/screenshot",{
      method:"POST",headers:{"Content-Type":"application/json","X-Barony-Token":config.token},
      body:JSON.stringify({session:snapshot.stats.session}),signal:AbortSignal.timeout(32000)
    });
    if(!res.ok) throw Error((await res.json()).error);
    const blob=await res.blob();
    if(blob.type!=="image/png") throw Error("Expected a PNG frame.");
    const link=document.createElement("a");
    link.href=URL.createObjectURL(blob);
    link.download="Barony-"+new Date().toISOString().replace(/[:.]/g,"-")+".png";
    link.click();
    setTimeout(()=>URL.revokeObjectURL(link.href),30000);
    text("captureStatus","PNG downloaded");
  } catch(err) {
    text("captureStatus","Capture failed");
    outcome("error",err.message);
  } finally {
    capturing=false;
    captureTimer=setTimeout(()=>text("captureStatus",""),5000);
    permissions();
  }
}

let relay, relayTimer, relayRequest=0, relayAction="", relayProblem="", editedHost=false;
function showRelay() {
  const demo=config?.demo, on=!!relay?.running, host=$("relayHost"), toggle=$("relayToggle");
  const disabled=!config || demo || !relay || !!relayAction;
  visible("relayBadge",on);
  const state=demo ? "Simulation · UDP disabled" : relayAction==="start" ? "Checking ZeroTier…" :
    relayAction==="stop" ? "Stopping…" : relay?.state || (relay===null ? "Status unavailable" : "Checking…");
  if($("relayState").textContent!==state) text("relayState",state);
  $("relayState").classList.toggle("active",on);
  host.disabled=disabled || on;
  if(relay?.host && (on || !editedHost) && host.value!==relay.host) host.value=relay.host;
  toggle.disabled=disabled || (!on && !host.value.trim());
  toggle.classList.toggle("stop",on);
  text("relayToggle",on ? "Stop relay" : "Start relay");
  const error=relayProblem || relay?.error || "";
  if($("relayError").textContent!==error) text("relayError",error);
  visible("relayError",!!error);
  text("relayLocal",relay?.local || null);
  text("relayClient",relay?.client_port ? "10.1.1.2:"+relay.client_port : null);
  for(const key of ["up_packets","up_bytes","down_packets","down_bytes"]) text(key,fmt(relay?.[key]));
  for(const key of ["last_up","last_down"]) {
    const age=relay?.[key];
    text(key,age==null ? null : age<1 ? "<1 s ago" : fmt(Math.floor(age))+" s ago");
  }
}

// A slow interface lookup must never delay the console or its telemetry.
// Ignore a GET that finishes after a newer start/stop request.
async function updateRelay(action="") {
  if(relayAction) return;
  clearTimeout(relayTimer);
  const request=++relayRequest;
  if(!config || config.demo) { relay=undefined;showRelay();return; }
  const options={signal:AbortSignal.timeout(action ? 15000 : 2500)};
  if(action) {
    const body={action};
    if(action==="start") body.host=$("relayHost").value.trim();
    options.method="POST";
    options.headers={"Content-Type":"application/json","X-Barony-Token":config.token};
    options.body=JSON.stringify(body);
    relayAction=action;relayProblem="";showRelay();
  }
  try {
    const res=await fetch("/api/relay",options);
    const data=await res.json();
    if(request!==relayRequest) return;
    if(res.ok) relay=data;
    else if(res.status===404) {
      // An already running pre-relay server can serve updated UI files.
      relay=null;
      relayProblem="Restart Barony Dev Tool.cmd to load the integrated Network tab.";
    }
    else if(action) relayProblem=data.error;
    else throw Error();
  } catch {
    if(request!==relayRequest) return;
    relay=null;
    if(action) relayProblem="Request interrupted. Check the relay state before retrying.";
  }
  relayAction="";
  showRelay();
  if(!$("networkPanel").hidden || relay?.running)
    relayTimer=setTimeout(updateRelay,$("networkPanel").hidden ? 5000 : 1000);
}

$("relayHost").oninput=()=>{editedHost=true;relayProblem="";showRelay();};
$("relayForm").onsubmit=e=>{
  e.preventDefault();
  if(!$("relayToggle").disabled) updateRelay(relay.running ? "stop" : "start");
};

let logTop=0;
const tabs=Array.from($("views").children);
function switchView(tab) {
  if(tab.getAttribute("aria-selected")==="true") return;
  const box=$("entries");
  if(!$("consolePanel").hidden) logTop=box.scrollTop;
  for(const button of tabs) {
    const active=button===tab;
    button.setAttribute("aria-selected",String(active));
    button.tabIndex=active ? 0 : -1;
    visible(button.getAttribute("aria-controls"),active);
  }
  history.replaceState(null,"",tab.id==="consoleTab" ? "/" : "#"+tab.id.replace(/Tab$/,""));
  if(tab.id==="networkTab") updateRelay();
  else if(tab.id==="memoryTab") showPools(snapshot);
  else {
    box.scrollTop=following ? box.scrollHeight : logTop;
    if(!paused) renderLog();
    if(snapshot) incidents(snapshot);
    plot();
  }
}
for(const tab of tabs) tab.onclick=()=>switchView(tab);
window.onhashchange=()=>switchView(tabs.find(tab=>tab.id===location.hash.slice(1)+"Tab") || tabs[0]);
$("views").onkeydown=e=>{
  if(!["ArrowLeft","ArrowRight","Home","End"].includes(e.key)) return;
  e.preventDefault();
  const step=e.key==="ArrowRight" ? 1 : -1;
  const tab=e.key==="Home" ? tabs[0] : e.key==="End" ? tabs.at(-1) :
    tabs[(tabs.indexOf(e.target)+step+tabs.length)%tabs.length];
  switchView(tab);tab.focus();
};

async function poll() {
  try {
    if (!config) {
      const res=await fetch("/api/config",{signal:AbortSignal.timeout(2500)});
      if(!res.ok) throw Error();
      config=await res.json();
      updateRelay();
      visible("demo",config.demo);
      if(config.demo) text("route","Local simulation · UDP disabled");
      $("commands").replaceChildren();
      for(const [key,title] of Object.entries(config.commands)) {
        const suffix=config.ranges[key] ? " "+config.ranges[key].join("–") : "";
        $("commands").append(new Option(title+suffix,key+(suffix ? " " : "")));
      }
    }
    const res=await fetch("/api/state?after="+cursor,{signal:AbortSignal.timeout(2500)});
    if(!res.ok) throw Error();
    const data=await res.json();
    if(data.cursor<cursor || data.demo!==config.demo) {
      cursor=resultId=0;rows=[];frozen=[];config=snapshot=null;showPools();renderLog(true);permissions();return;
    }
    cursor=data.cursor;
    rows=rows.concat(data.events).slice(-5000);
    snapshot=data;
    lastCommand=data.results.at(-1)?.id || 0;
    show(snapshot);
  } catch {
    config=null;snapshot=null;
    showPools();
    showRelay();
    text("status","Disconnected");$("connection").className="lost";
    text("notice","Local dashboard server unavailable. Reconnecting…");visible("notice",true);
    permissions();
  } finally { setTimeout(poll,500); }
}

$("control").onsubmit=e=>{e.preventDefault();send($("cmd").value || "/status");};
$("cheats").onclick=()=>send(snapshot.stats.cheats ? "/cheats 0" : "/cheats 1");
$("screenshot").onclick=screenshot;
$("showHitches").onclick=()=>{
  $("filter").value="";
  $("category").value=$("category").value==="hitch" ? "all" : "hitch";
  $("category").onchange();
  $("entries").focus();
};
$("cmd").oninput=permissions;
$("cmd").onkeydown=e=>{
  if(!commands.length || !["ArrowUp","ArrowDown"].includes(e.key)) return;
  e.preventDefault();
  historyIndex=Math.max(0,Math.min(commands.length,historyIndex+(e.key==="ArrowUp" ? -1 : 1)));
  $("cmd").value=commands[historyIndex] || "";permissions();
};
document.onkeydown=e=>{
  if(!$("consolePanel").hidden && e.key==="/" && !e.ctrlKey && !e.altKey && !e.metaKey && !e.target.matches("input,select")){
    e.preventDefault();$("cmd").focus();
  }
};
for(const button of $("duration").children) button.onclick=()=>{
  seconds=parseInt(button.textContent,10);
  for(const other of $("duration").children) other.setAttribute("aria-pressed",String(other===button));
  plot();
};
$("freeze").onclick=()=>{
  paused=!paused;frozen=paused ? rows.slice() : [];
  const button=$("freeze");
  button.setAttribute("aria-pressed",String(paused));
  button.title=paused ? "Resume the log view" : "Pause the log view";
  button.setAttribute("aria-label",button.title);
  button.textContent=paused ? "Resume" : "Pause";
  if (paused) updateFollow();
  else renderLog(true);
};
$("entries").onscroll=trackScroll;
$("follow").onclick=()=>{
  $("entries").scrollTop=$("entries").scrollHeight;
  trackScroll();
  $("entries").focus({preventScroll:true});
};
$("category").onchange=$("filter").oninput=()=>{
  text("showHitches",$("category").value==="hitch" ? "All events" : "Filter log");
  renderLog(true);
};
new ResizeObserver(()=>{
  if($("consolePanel").hidden) return;
  const box=$("entries");
  if(following) box.scrollTop=box.scrollHeight;
  else trackScroll();
}).observe($("entries"));
new ResizeObserver(plot).observe($("chart").parentElement);
outcome("empty","");
window.onhashchange();
permissions();poll();
