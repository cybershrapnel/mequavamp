// MEQUAVAMP - embedded web deck UI (vampire theme, no dependencies)
#pragma once
static const char* WEB_UI_HTML = R"HTMLDOC(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MEQUAVAMP — web deck</title>
<style>
:root{
  --bg:#0a0507; --panel:#160a0c; --panel2:#1f0d11; --line:#3a1015;
  --red:#9e121a; --redhi:#e83a34; --dim:#96706c; --txt:#eee0da;
  --led:#2a0a0c;
}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);
  font-family:'Segoe UI',system-ui,-apple-system,sans-serif;font-size:14px}
header{display:flex;align-items:baseline;gap:12px;padding:12px 16px 6px}
.wordmark{font-family:Georgia,serif;font-style:italic;font-weight:700;
  font-size:26px;color:var(--redhi);letter-spacing:1px;
  text-shadow:0 0 14px rgba(232,58,52,.35)}
.sub{color:var(--dim);font-size:12px;letter-spacing:2px;text-transform:uppercase}
main{display:grid;grid-template-columns:1fr 1fr;gap:14px;padding:10px 16px 24px;
  max-width:1280px;margin:0 auto}
@media(max-width:920px){main{grid-template-columns:1fr}}
.panel{background:var(--panel);border:1px solid var(--line);border-radius:8px;
  padding:14px;box-shadow:0 2px 14px rgba(0,0,0,.5)}
.panel h2{margin:0 0 10px;font-size:12px;letter-spacing:2px;color:var(--dim);
  text-transform:uppercase;border-bottom:1px solid var(--line);padding-bottom:6px}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
.grow{flex:1}
button{background:var(--panel2);color:var(--txt);border:1px solid var(--line);
  border-radius:5px;padding:6px 12px;cursor:pointer;font-size:13px}
button:hover{border-color:var(--redhi);color:var(--redhi)}
button.on{background:var(--red);border-color:var(--redhi);color:#fff}
button.big{width:100%;padding:10px;font-size:15px;letter-spacing:1px;
  background:linear-gradient(180deg,#2a0f13,#1a090c);border-color:var(--red)}
button.big:hover{background:linear-gradient(180deg,#3a141a,#220c10);
  box-shadow:0 0 12px rgba(232,58,52,.25)}
button:disabled{opacity:.45;cursor:default}
.tbtn{min-width:44px;font-size:16px;padding:6px 8px;text-align:center}
input,select,textarea{background:var(--led);color:var(--txt);
  border:1px solid var(--line);border-radius:5px;padding:6px 8px;font-size:13px;
  font-family:inherit}
textarea{width:100%;resize:vertical}
input:focus,select:focus,textarea:focus{outline:none;border-color:var(--redhi)}
input[type=range]{padding:0;border:none;background:transparent;
  -webkit-appearance:none;appearance:none;height:18px;cursor:pointer}
input[type=range]::-webkit-slider-runnable-track{height:4px;background:var(--line);border-radius:2px}
input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:12px;height:12px;
  border-radius:50%;background:var(--redhi);margin-top:-4px;
  box-shadow:0 0 6px rgba(232,58,52,.6)}
.nowtitle{font-size:17px;color:var(--txt);min-height:22px;
  white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.nowmeta{color:var(--dim);font-size:12px;min-height:16px;margin-bottom:6px}
.time{font-family:Consolas,monospace;color:var(--redhi);font-size:13px;min-width:86px;
  text-align:right}
.tracks{max-height:340px;overflow-y:auto;margin-top:8px;border:1px solid var(--line);
  border-radius:5px}
.trk{display:flex;gap:8px;padding:5px 8px;cursor:pointer;border-bottom:1px solid #1c0b0e;
  align-items:center}
.trk:hover{background:var(--panel2)}
.trk.cur{background:#2c1013;color:var(--redhi)}
.trk .ix{color:var(--dim);width:26px;text-align:right;font-size:12px}
.trk .tt{flex:1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.trk .du{color:var(--dim);font-size:12px;font-family:Consolas,monospace}
.bar{height:10px;background:var(--led);border:1px solid var(--line);border-radius:5px;
  overflow:hidden;margin:8px 0}
.bar>i{display:block;height:100%;width:0%;
  background:linear-gradient(90deg,var(--red),var(--redhi));transition:width .4s}
.status{color:var(--dim);font-size:12px;min-height:17px;margin:4px 0;
  white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.status.err{color:var(--redhi)}
.takes{max-height:260px;overflow-y:auto;margin-top:8px}
.take{display:flex;gap:8px;padding:5px 6px;border-bottom:1px solid #1c0b0e;align-items:center}
.take .nm{flex:1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-size:13px}
.take .mt{color:var(--dim);font-size:11px;font-family:Consolas,monospace}
.lbl{color:var(--dim);font-size:11px;letter-spacing:1px;text-transform:uppercase;
  margin:10px 0 4px}
.chk{display:inline-flex;gap:5px;align-items:center;color:var(--txt);font-size:13px;
  cursor:pointer;user-select:none}
.rad{display:inline-flex;gap:5px;align-items:center;cursor:pointer;font-size:13px}
.ledot{width:9px;height:9px;border-radius:50%;background:var(--red);display:inline-block;
  box-shadow:0 0 6px rgba(232,58,52,.8)}
.ledot.busy{animation:pulse 1s infinite}
@keyframes pulse{50%{opacity:.35}}
audio{width:100%;height:32px;margin-top:6px;filter:hue-rotate(-10deg)}
footer{color:#5c4340;font-size:11px;text-align:center;padding:0 0 18px}
</style>
</head>
<body>
<header>
  <div class="wordmark">MEQUAVAMP</div>
  <div class="sub">web deck</div>
  <div class="grow"></div>
  <span class="ledot" id="led"></span>
  <span class="sub" id="srvstate">connecting…</span>
</header>
<main>
  <section class="panel">
    <h2>Now Playing</h2>
    <div class="nowtitle" id="nt">—</div>
    <div class="nowmeta" id="nm"></div>
    <div class="row">
      <span class="time" id="tcur">0:00</span>
      <input type="range" class="grow" id="seek" min="0" max="1000" value="0">
      <span class="time" id="tdur">0:00</span>
    </div>
    <div class="row" style="margin-top:8px">
      <button class="tbtn" id="bprev" title="previous">⏮</button>
      <button class="tbtn" id="bplay" title="play/pause">▶</button>
      <button class="tbtn" id="bstop" title="stop">⏹</button>
      <button class="tbtn" id="bnext" title="next">⏭</button>
      <div class="grow"></div>
      <button class="tbtn" id="bshuf" title="shuffle">🔀</button>
      <button class="tbtn" id="brep" title="repeat">🔁</button>
      <span style="color:var(--dim);font-size:12px">vol</span>
      <input type="range" id="vol" min="0" max="100" style="width:110px">
    </div>
    <h2 style="margin-top:14px">Library <span id="lcount" style="float:right"></span></h2>
    <div class="row">
      <select id="sortby">
        <option value="title">sort: title</option>
        <option value="artist">sort: artist</option>
        <option value="album">sort: album</option>
        <option value="name">sort: filename</option>
      </select>
      <button id="bsort">Sort</button>
      <button id="bdupe">Dupes</button>
      <div class="grow"></div>
      <button id="bclear">Clear</button>
    </div>
    <div class="tracks" id="tracks"></div>
    <div class="status" id="libstat"></div>
  </section>

  <section class="panel">
    <h2>AceStep Studio <span id="gworker" style="float:right"></span></h2>
    <div class="lbl">Prompt</div>
    <textarea id="cap" rows="3" placeholder="dark vampire waltz, pipe organ and strings, candlelight…"></textarea>
    <div class="lbl">Lyrics <span style="text-transform:none">(empty = auto · tick instrumental for none)</span></div>
    <textarea id="lrc" rows="3" placeholder="[Verse]…"></textarea>
    <div class="row" style="margin-top:8px">
      <label class="rad"><input type="radio" name="tier" value="fast" checked> FAST 2B</label>
      <label class="rad"><input type="radio" name="tier" value="quality"> QUALITY 4B</label>
      <label class="chk"><input type="checkbox" id="think" checked> thinking</label>
      <label class="chk"><input type="checkbox" id="instr"> instrumental</label>
    </div>
    <div class="row" style="margin-top:8px">
      <span style="color:var(--dim);font-size:12px">dur</span>
      <select id="dur">
        <option value="">auto</option><option>15</option><option>30</option>
        <option>60</option><option>120</option><option>300</option>
      </select>
      <span style="color:var(--dim);font-size:12px">bpm</span>
      <input id="bpm" type="number" min="30" max="300" placeholder="auto" style="width:70px">
      <div class="grow"></div>
      <span style="color:var(--dim);font-size:12px">steps</span>
      <input id="steps" type="number" min="1" max="50" placeholder="8" style="width:60px">
    </div>
    <div style="margin-top:10px"><button class="big" id="bgen">GENERATE</button></div>
    <div class="bar"><i id="gprog"></i></div>
    <div class="status" id="gstat">worker offline</div>
    <h2 style="margin-top:12px">Takes <span id="tcount" style="float:right"></span></h2>
    <div class="takes" id="takes"></div>
    <audio id="aprev" controls class="hidden" style="display:none"></audio>
  </section>
</main>
<footer>MEQUAVAMP web deck · generated tracks land in the playlist with ＋add · float-WAV previews stream as browser-native PCM</footer>
<script>
const $ = id => document.getElementById(id);
let st = null, genBusy = false, lastTakes = "";

async function api(cmd) {
  const r = await fetch("/api/cmd", {method:"POST", body:JSON.stringify(cmd)});
  return r.json();
}
async function getState() {
  try {
    const r = await fetch("/api/state"); st = await r.json();
    $("srvstate").textContent = "online";
    render();
  } catch(e) { $("srvstate").textContent = "offline"; }
}
function fmt(s){ s=Math.max(0,s|0); return (s/60|0)+":"+String(s%60).padStart(2,"0"); }
function render() {
  if (!st || !st.ok) return;
  const s = st.status || {}, l = st.list || {};
  $("nt").textContent = s.display || (s.playing ? "…" : "— stopped —");
  $("nm").textContent = [s.codec ? s.codec : "", s.path ? "" : ""].filter(Boolean).join(" ");
  $("tcur").textContent = fmt(s.position||0);
  $("tdur").textContent = fmt(s.duration||0);
  if (!seekDrag) {
    const d = s.duration||0;
    $("seek").value = d>0 ? Math.round(1000*(s.position||0)/d) : 0;
  }
  $("bplay").textContent = s.paused ? "▶" : (s.playing ? "⏸" : "▶");
  $("bplay").classList.toggle("on", !!s.playing && !s.paused);
  $("bshuf").classList.toggle("on", !!s.shuffle);
  $("brep").classList.toggle("on", !!s.repeat);
  if (document.activeElement !== $("vol")) $("vol").value = s.volume||0;
  const tr = l.tracks || [];
  $("lcount").textContent = tr.length + " tracks";
  $("tracks").innerHTML = tr.map(t =>
    `<div class="trk${t.index===s.cur?" cur":""}" data-i="${t.index}">
       <span class="ix">${t.index+1}</span>
       <span class="tt">${t.playing?"▶ ":""}${esc(t.display||t.path)}</span>
       <span class="du">${t.dur>0?fmt(t.dur):"--:--"}</span></div>`).join("");
  $("tracks").querySelectorAll(".trk").forEach(el =>
    el.onclick = () => api({cmd:"play", index:+el.dataset.i}).then(getState));
}
function esc(s){ return (s||"").replace(/&/g,"&amp;").replace(/</g,"&lt;"); }

// transport
$("bplay").onclick = async () => {
  if (st && st.status && (st.status.playing || st.status.paused))
    await api({cmd: st.status.paused ? "resume" : "pause"});
  else if (st && st.status && st.status.cur >= 0) await api({cmd:"play", index:st.status.cur});
  else await api({cmd:"play", index:0});
  getState();
};
$("bstop").onclick = () => api({cmd:"stop"}).then(getState);
$("bnext").onclick = () => api({cmd:"next"}).then(getState);
$("bprev").onclick = () => api({cmd:"prev"}).then(getState);
$("bshuf").onclick = () => api({cmd:"shuffle"}).then(getState);
$("brep").onclick  = () => api({cmd:"repeat"}).then(getState);
let volT = null;
$("vol").oninput = e => { clearTimeout(volT);
  volT = setTimeout(()=>api({cmd:"volume", value:+e.target.value}).then(getState), 250); };
let seekDrag = false;
$("seek").oninput = () => seekDrag = true;
$("seek").onchange = async e => {
  seekDrag = false;
  const d = (st && st.status && st.status.duration) || 0;
  if (d > 0) { await api({cmd:"seek", seconds: d * (+e.target.value/1000)}); getState(); }
};

// library tools
$("bsort").onclick = () => api({cmd:"sort", by:$("sortby").value})
  .then(r => { $("libstat").textContent = r.ok ? "sorted" : (r.error||"failed"); getState(); });
$("bdupe").onclick = () => api({cmd:"dupes"}).then(r => {
  $("libstat").textContent = r.ok ? (r.count ? r.count+" duplicate(s): "+(r.paths||[]).map(p=>p.split(/[\\/]/).pop()).join(", ") : "no duplicates") : (r.error||"failed"); });
$("bclear").onclick = () => { if (confirm("Clear the whole playlist?")) api({cmd:"clear"}).then(getState); };

// studio
function tier(){ return document.querySelector("input[name=tier]:checked").value; }
$("bgen").onclick = async () => {
  const body = {cmd:"gen", tier:tier(), thinking:$("think").checked, instrumental:$("instr").checked};
  if ($("cap").value.trim()) body.caption = $("cap").value.trim();
  if ($("lrc").value.trim()) body.lyrics = $("lrc").value.trim();
  if ($("dur").value) body.duration = +$("dur").value;
  if ($("bpm").value) body.bpm = +$("bpm").value;
  if ($("steps").value) body.steps = +$("steps").value;
  if (!body.caption && !body.lyrics && !body.instrumental) {
    flash("gstat","need a prompt, lyrics, or instrumental", true); return; }
  $("bgen").disabled = true;
  const r = await api(body);
  if (!r.ok) { flash("gstat", r.error||"queue failed", true); $("bgen").disabled=false; return; }
  flash("gstat","queued "+(r.id||"")+" — worker is starting…");
  genBusy = true;
};
function flash(id, msg, err){ const el=$(id); el.textContent=msg;
  el.classList.toggle("err", !!err); setTimeout(()=>{el.classList.remove("err");}, 6000); }

async function pollGen() {
  try {
    const r = await fetch("/api/gen/status"); const g = await r.json();
    if (g.ok) {
      const w = g.worker || {};
      const busy = w.state === "generating" || w.state === "loading";
      $("led").classList.toggle("busy", busy);
      $("gworker").textContent = (w.alive? "worker " : "worker off ") + (w.state||"");
      $("gprog").style.width = (w.pct||0) + "%";
      const bits = [w.state, w.desc, w.pct?(" "+w.pct+"%"):"",
                    w.vram_mb?("VRAM "+(w.vram_mb/1000).toFixed(1)+"GB"):"", w.dit||""].filter(Boolean);
      if (!genBusy) $("gstat").textContent = bits.join(" · ") || "idle";
      if (busy || genBusy) { $("gstat").textContent = bits.join(" · ");
        if (w.state==="idle" && genBusy) { genBusy=false; $("bgen").disabled=false; } }
      const tk = g.takes || [];
      $("tcount").textContent = tk.length + " takes";
      const sig = tk.map(t=>t.id).join(",");
      if (sig !== lastTakes) { lastTakes = sig; renderTakes(tk); }
    }
  } catch(e) { $("gworker").textContent = ""; }
}
function renderTakes(tk) {
  $("takes").innerHTML = tk.map(t => {
    const nm = (t.file||"").split(/[\\/]/).pop();
    return `<div class="take" data-id="${esc(t.id)}" data-f="${esc(t.file||"")}">
      <span class="nm">${esc(nm)}</span>
      <span class="mt">${t.duration?("· "+fmt(t.duration)):""}${t.bpm?(" · "+t.bpm+"bpm"):""}${t.seed!=null?(" · #"+t.seed):""} ${esc(t.tier||"")}</span>
      <button data-a="prev">▶</button><button data-a="add">＋</button></div>`;
  }).join("");
  $("takes").querySelectorAll(".take button").forEach(b => b.onclick = ev => {
    ev.stopPropagation();
    const row = b.closest(".take"), id = row.dataset.id, f = row.dataset.f;
    if (b.dataset.a === "add") api({cmd:"genadd", id}).then(r =>
      flash("gstat", r.ok ? "added to playlist (#"+r.first+")" : (r.error||"add failed"), !r.ok));
    else { const a = $("aprev"); a.style.display=""; a.src = "/api/audio?path="+encodeURIComponent(f); a.play(); }
  });
}

getState(); pollGen();
setInterval(getState, 1500);
setInterval(pollGen, 800);
</script>
</body>
</html>
)HTMLDOC";
