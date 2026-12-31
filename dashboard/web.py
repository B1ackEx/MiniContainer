#!/usr/bin/env python3
# Web dashboard for MiniContainer. Reads the same files as dashboard.py.
# Run from the project folder:   python3 dashboard/web.py
# Start it with sudo to enable the Stop button.
import argparse
import os
import re
import secrets
import subprocess
import sys
import threading
import time
from collections import deque
from pathlib import Path

import uvicorn
from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import HTMLResponse, JSONResponse

sys.path.insert(0, str(Path(__file__).parent))
import dashboard   # the terminal dashboard; we reuse its collect() function

ROOT = Path(__file__).resolve().parent.parent
MINIC = ROOT / "minic"
STATE = Path("/run/minic")
ID_PATTERN = re.compile(r"[0-9a-f]{6}")
HISTORY_LENGTH = 60
INTERVAL = 2

token = secrets.token_urlsafe(16)
allowed_hosts = set()
latest = {"rows": [], "time": 0}
history = {}
lock = threading.Lock()


def sampler():
    """Reads all containers every couple of seconds and keeps a short history for the charts."""
    last = {}
    while True:
        rows, last = dashboard.collect(last)
        with lock:
            latest["rows"] = rows
            latest["time"] = time.time()
            for r in rows:
                if r["status"] == "running" and r["mem"] is not None:
                    samples = history.setdefault(r["id"], deque(maxlen=HISTORY_LENGTH))
                    samples.append({"mem": round(r["mem"] / 1048576, 1),
                                    "cpu": round(r["cpu"] or 0, 1)})
            for gone in set(history) - {r["id"] for r in rows}:
                del history[gone]
        time.sleep(INTERVAL)


app = FastAPI(docs_url=None, redoc_url=None, openapi_url=None)


@app.middleware("http")
async def protect(request: Request, call_next):
    # A page on another site cannot reach us through DNS tricks if the Host header is wrong
    if request.headers.get("host") not in allowed_hosts:
        return JSONResponse({"error": "bad host"}, status_code=403)
    response = await call_next(request)
    response.headers["Cache-Control"] = "no-store"
    response.headers["X-Content-Type-Options"] = "nosniff"
    response.headers["Content-Security-Policy"] = (
        "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
        "frame-ancestors 'none'")
    return response


def check_id(cid):
    if not ID_PATTERN.fullmatch(cid) or not (STATE / cid).is_dir():
        raise HTTPException(404, "no such container")


@app.get("/api/containers")
def containers():
    with lock:
        rows = [dict(r) for r in latest["rows"]]
        for r in rows:
            r["history"] = list(history.get(r["id"], []))
        taken = latest["time"]
    return {"containers": rows, "can_stop": os.geteuid() == 0, "time": taken}


@app.get("/api/containers/{cid}/logs")
def logs(cid: str):
    check_id(cid)
    path = STATE / cid / "output.log"
    if not path.exists():
        return {"text": "(no log: only background containers keep one)"}
    return {"text": path.read_bytes()[-20000:].decode(errors="replace")}


@app.post("/api/containers/{cid}/stop")
def stop(cid: str, request: Request):
    if not secrets.compare_digest(request.headers.get("x-token", ""), token):
        raise HTTPException(403, "bad token")
    if os.geteuid() != 0:
        raise HTTPException(403, "start the dashboard with sudo to enable Stop")
    check_id(cid)
    result = subprocess.run([str(MINIC), "stop", cid], cwd=ROOT,
                            capture_output=True, text=True, timeout=15)
    if result.returncode != 0:
        raise HTTPException(400, (result.stderr or result.stdout).strip() or "stop failed")
    return {"ok": True}


PAGE = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>MiniContainer</title>
<style>
  :root { --bg:#10151c; --panel:#18202b; --line:#273142; --text:#dbe4ef; --dim:#8394a8;
          --blue:#5aa9ff; --green:#4cc38a; --amber:#e3a33b; --red:#e5534b; }
  * { box-sizing: border-box; }
  body { margin:0; background:var(--bg); color:var(--text);
         font:14px/1.45 system-ui, -apple-system, "Segoe UI", sans-serif; }
  header { display:flex; align-items:center; gap:12px; padding:18px 24px; border-bottom:1px solid var(--line); }
  h1 { font-size:18px; margin:0; }
  .dot { width:9px; height:9px; border-radius:50%; background:var(--dim); }
  .dot.ok { background:var(--green); } .dot.bad { background:var(--red); }
  .grow { flex:1; }
  label { color:var(--dim); cursor:pointer; user-select:none; }
  main { padding:20px 24px; max-width:1200px; margin:0 auto; }
  .cards { display:grid; grid-template-columns:repeat(auto-fit, minmax(180px, 1fr)); gap:12px; margin-bottom:20px; }
  .card { background:var(--panel); border:1px solid var(--line); border-radius:8px; padding:14px 16px; }
  .card .label { color:var(--dim); font-size:12px; text-transform:uppercase; letter-spacing:.05em; }
  .card .value { font-size:26px; margin-top:2px; }
  .wrap { background:var(--panel); border:1px solid var(--line); border-radius:8px; overflow-x:auto; }
  table { width:100%; border-collapse:collapse; }
  th, td { text-align:left; padding:10px 14px; border-bottom:1px solid var(--line); vertical-align:middle; white-space:nowrap; }
  th { color:var(--dim); font-weight:500; font-size:12px; text-transform:uppercase; letter-spacing:.05em; }
  tr:last-child td { border-bottom:none; }
  code { font-family:ui-monospace, Consolas, monospace; font-size:13px; }
  .cmd { max-width:240px; overflow:hidden; text-overflow:ellipsis; }
  .status::before { content:""; display:inline-block; width:8px; height:8px; border-radius:50%;
                    margin-right:7px; background:var(--dim); }
  .status.running::before { background:var(--green); }
  .status.signal::before { background:var(--amber); }
  .status.dead::before { background:var(--red); }
  .bar { width:110px; height:6px; background:#0c1117; border-radius:3px; overflow:hidden; margin-bottom:4px; }
  .bar > div { height:100%; background:var(--blue); }
  .small { color:var(--dim); font-size:12px; }
  .cell { display:flex; align-items:center; gap:10px; }
  canvas.spark { width:120px; height:28px; }
  button { background:#223047; color:var(--text); border:1px solid var(--line); border-radius:6px;
           padding:4px 10px; font:inherit; cursor:pointer; }
  button:hover { background:#2a3b57; }
  button.danger:hover { background:#6b2a27; }
  .empty { padding:40px; text-align:center; color:var(--dim); }
  #modal { position:fixed; inset:0; background:rgba(0,0,0,.6); display:none; align-items:center; justify-content:center; }
  #modal.open { display:flex; }
  #modal .box { background:var(--panel); border:1px solid var(--line); border-radius:8px;
                width:min(760px, 92vw); max-height:80vh; display:flex; flex-direction:column; }
  #modal .top { display:flex; justify-content:space-between; align-items:center; padding:12px 16px; border-bottom:1px solid var(--line); }
  #modal pre { margin:0; padding:14px 16px; overflow:auto; font-family:ui-monospace, Consolas, monospace; font-size:13px; white-space:pre-wrap; }
</style>
</head>
<body>
<header>
  <span class="dot" id="dot"></span>
  <h1>MiniContainer</h1>
  <span class="small" id="note"></span>
  <span class="grow"></span>
  <label><input type="checkbox" id="finished"> show finished</label>
</header>
<main>
  <div class="cards">
    <div class="card"><div class="label">Running</div><div class="value" id="c-running">0</div></div>
    <div class="card"><div class="label">Memory in use</div><div class="value" id="c-mem">0 MiB</div></div>
    <div class="card"><div class="label">CPU in use</div><div class="value" id="c-cpu">0%</div></div>
    <div class="card"><div class="label">Finished</div><div class="value" id="c-done">0</div></div>
  </div>
  <div class="wrap">
    <table>
      <thead><tr><th>ID</th><th>Status</th><th>Command</th><th>Memory</th><th>CPU</th><th>PIDs</th><th>Up</th><th></th></tr></thead>
      <tbody id="rows"></tbody>
    </table>
    <div class="empty" id="empty" style="display:none">No containers. Start one with <code>sudo ./minic run -d ...</code></div>
  </div>
</main>

<div id="modal"><div class="box">
  <div class="top"><strong id="modal-title"></strong><button id="modal-close">Close</button></div>
  <pre id="modal-text"></pre>
</div></div>

<script>
const TOKEN = "__TOKEN__";
const finishedBox = document.getElementById("finished");
let latest = null;

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function uptime(sec) {
  if (sec < 60) return Math.floor(sec) + "s";
  if (sec < 3600) return Math.floor(sec / 60) + "m " + Math.floor(sec % 60) + "s";
  return Math.floor(sec / 3600) + "h " + Math.floor(sec % 3600 / 60) + "m";
}

function spark(values, max) {
  const c = el("canvas", "spark");
  c.width = 240; c.height = 56;               // drawn at 2x, shown at 120x28
  const g = c.getContext("2d");
  g.strokeStyle = "#5aa9ff"; g.lineWidth = 3; g.beginPath();
  values.forEach((v, i) => {
    const x = values.length < 2 ? 2 : 2 + i * (c.width - 4) / (values.length - 1);
    const y = c.height - 4 - Math.min(v / max, 1) * (c.height - 8);
    if (i) g.lineTo(x, y); else g.moveTo(x, y);
  });
  g.stroke();
  return c;
}

function statusClass(s) {
  if (s === "running") return "running";
  if (s === "dead") return "dead";
  if (s.startsWith("signal")) return "signal";
  return "";
}

function render() {
  if (!latest) return;
  const all = latest.containers;
  const running = all.filter(c => c.status === "running");
  document.getElementById("c-running").textContent = running.length;
  document.getElementById("c-done").textContent = all.length - running.length;
  const mem = running.reduce((s, c) => s + (c.mem || 0), 0) / 1048576;
  const cpu = running.reduce((s, c) => s + (c.cpu || 0), 0);
  document.getElementById("c-mem").textContent = mem.toFixed(1) + " MiB";
  document.getElementById("c-cpu").textContent = cpu.toFixed(0) + "%";
  document.getElementById("note").textContent = latest.can_stop ? "" : "read-only (start with sudo to enable Stop)";

  const shown = all.filter(c => finishedBox.checked || c.status === "running").reverse();
  document.getElementById("empty").style.display = shown.length ? "none" : "block";
  const body = document.getElementById("rows");
  body.replaceChildren();

  for (const c of shown) {
    const tr = el("tr");
    tr.append(el("td", "", c.id));
    tr.append(el("td", "status " + statusClass(c.status), c.status));
    const cmd = el("td", "cmd"); cmd.append(el("code", "", c.command)); cmd.title = c.command;
    tr.append(cmd);

    const memCell = el("td"); const memWrap = el("div", "cell"); const memInfo = el("div");
    if (c.mem !== null) {
      const used = c.mem / 1048576, limit = c.mem_limit ? c.mem_limit / 1048576 : null;
      const bar = el("div", "bar"); const fill = el("div");
      fill.style.width = (limit ? Math.min(100, used / limit * 100) : 0) + "%";
      bar.append(fill); memInfo.append(bar);
      memInfo.append(el("div", "small", used.toFixed(1) + (limit ? " / " + limit.toFixed(0) : "") + " MiB"));
      memWrap.append(memInfo);
      if (c.history.length > 1) memWrap.append(spark(c.history.map(h => h.mem), limit || Math.max(...c.history.map(h => h.mem), 1)));
    } else memInfo.textContent = "-", memWrap.append(memInfo);
    memCell.append(memWrap); tr.append(memCell);

    const cpuCell = el("td"); const cpuWrap = el("div", "cell");
    cpuWrap.append(el("div", "", c.cpu === null ? "-" :
      c.cpu.toFixed(0) + "%" + (c.cpu_limit ? " of " + c.cpu_limit.toFixed(0) + "%" : "")));
    if (c.history.length > 1) cpuWrap.append(spark(c.history.map(h => h.cpu), c.cpu_limit || 100));
    cpuCell.append(cpuWrap); tr.append(cpuCell);

    tr.append(el("td", "", c.pids === null ? "-" : c.pids + (c.pids_limit ? " / " + c.pids_limit : "")));
    tr.append(el("td", "", c.status === "running" ? uptime(latest.time - c.started) : "-"));

    const actions = el("td", "cell");
    const logBtn = el("button", "", "Logs");
    logBtn.onclick = () => showLogs(c.id);
    actions.append(logBtn);
    if (latest.can_stop && c.status === "running") {
      const stopBtn = el("button", "danger", "Stop");
      stopBtn.onclick = () => stopContainer(c.id);
      actions.append(stopBtn);
    }
    tr.append(actions);
    body.append(tr);
  }
}

async function refresh() {
  const dot = document.getElementById("dot");
  try {
    const res = await fetch("/api/containers");
    latest = await res.json();
    dot.className = "dot ok";
    render();
  } catch (e) {
    dot.className = "dot bad";
  }
}

async function showLogs(id) {
  document.getElementById("modal-title").textContent = "Output of " + id;
  document.getElementById("modal-text").textContent = "loading...";
  document.getElementById("modal").classList.add("open");
  try {
    const res = await fetch("/api/containers/" + id + "/logs");
    const data = await res.json();
    document.getElementById("modal-text").textContent = data.text || "(empty)";
  } catch (e) {
    document.getElementById("modal-text").textContent = "could not load the log";
  }
}

async function stopContainer(id) {
  if (!confirm("Stop container " + id + "? This kills it immediately.")) return;
  const res = await fetch("/api/containers/" + id + "/stop", { method: "POST", headers: { "X-Token": TOKEN } });
  if (!res.ok) {
    const data = await res.json().catch(() => ({}));
    alert("Could not stop it: " + (data.detail || res.status));
  }
  refresh();
}

document.getElementById("modal-close").onclick = () => document.getElementById("modal").classList.remove("open");
document.getElementById("modal").onclick = e => { if (e.target.id === "modal") e.target.classList.remove("open"); };
finishedBox.onchange = render;
refresh();
setInterval(refresh, 2000);
</script>
</body>
</html>
"""


@app.get("/", response_class=HTMLResponse)
def index():
    return PAGE.replace("__TOKEN__", token)


def main():
    parser = argparse.ArgumentParser(description="MiniContainer web dashboard")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    allowed_hosts.update({f"127.0.0.1:{args.port}", f"localhost:{args.port}"})
    threading.Thread(target=sampler, daemon=True).start()
    mode = "Stop button enabled" if os.geteuid() == 0 else "read-only (use sudo to enable Stop)"
    print(f"MiniContainer dashboard: http://127.0.0.1:{args.port}   [{mode}]")
    uvicorn.run(app, host="127.0.0.1", port=args.port, log_level="warning")


if __name__ == "__main__":
    main()
