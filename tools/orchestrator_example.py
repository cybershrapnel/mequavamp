#!/usr/bin/env python3
"""MEQUAVAMP orchestrator example — how OTHER apps (ComfyUI video, LLM text,
DAWs) coordinate GPU/VRAM with the music generator.

MEQUAVAMP publishes its generation queue + model-memory state three ways:

  HTTP   GET  http://127.0.0.1:8181/api/orch        (needs WebOn + AceOrch)
         POST http://127.0.0.1:8181/api/orch  {"cmd":"free_vram"|"hold"|"release"}
         POST http://127.0.0.1:8181/api/cmd   {"cmd":"gen","caption":...}  (WebGen)
  files  %APPDATA%\\Mequavamp\\ace\\orchestrator.json   (read-only snapshot, ~1.6 s)
  agent  %APPDATA%\\Mequavamp\\agent\\incoming\\*.json  (full command protocol,
         no web server needed — see AGENT_PROTOCOL.md / agent_cli.py)

State schema (orchestrator.json == GET /api/orch):
  ts        unix time of the snapshot
  engine    "internal" (C++ ONNX) | "python" (worker)
  hold      bool — queue paused by an orchestrator
  depth     int — queue length (queued + running); 0 = idle
  queue     [{id, state: "queued"|"generating", pct, caption}]
  resident  bool — internal-engine model sessions loaded right now
  vram_mb   int — Python worker's reserved VRAM (0 for the CPU kernel)
  ram_cache / free_idle — the two memory-policy flags
  done      [recent take ids]

Commands:
  free_vram  release ALL model memory now. Refuses while a job is generating
             ({"ok":false,"why":"internal queue busy"}) — poll again later.
  hold       pause queue processing (queued jobs wait, nothing loads).
  release    resume after a hold.

Typical video-app pattern (before a big ComfyUI render):
    st = query()
    if st["depth"] or st["resident"] or st["vram_mb"]:
        command("free_vram")                 # polite; refuses while busy
        waitidle(timeout=600, free=True)     # block until GPU is truly free
    ...run the render...
    command("release")                       # let MEQUAVAMP queue again

Typical LLM-app pattern: hold audio while loading a huge model,
release when done — audio jobs queue up and run after.

Usage:
  python orchestrator_example.py status
  python orchestrator_example.py waitidle [--timeout 300] [--free]
  python orchestrator_example.py hold | release | free
  python orchestrator_example.py gen "dark synthwave, 100 BPM" [--tier fast]
  python orchestrator_example.py watch [--interval 2]

Env: MQ_BASE overrides the web base URL (default http://127.0.0.1:8181).
Falls back to the agent file protocol when the web server is off.
"""
import json
import os
import sys
import time
import uuid
import urllib.request

APPDATA = os.environ.get("APPDATA", "")
ACE_DIR = os.path.join(APPDATA, "Mequavamp", "ace")
AGENT_DIR = os.path.join(APPDATA, "Mequavamp", "agent")
ORCH_JSON = os.path.join(ACE_DIR, "orchestrator.json")
BASE = os.environ.get("MQ_BASE", "http://127.0.0.1:8181")


# ---------------------------------------------------------------- transports
def http_get(path):
    with urllib.request.urlopen(BASE + path, timeout=5) as r:
        return json.load(r)


def http_post(path, obj):
    req = urllib.request.Request(BASE + path, data=json.dumps(obj).encode(),
                                 headers={"Content-Type": "application/json"},
                                 method="POST")
    with urllib.request.urlopen(req, timeout=5) as r:
        return json.load(r)


def agent(cmd, timeout=20):
    """File-based agent protocol — works with the web server off."""
    inc = os.path.join(AGENT_DIR, "incoming")
    os.makedirs(inc, exist_ok=True)
    cid = "orchx%d-%d" % (int(time.time() * 1000), uuid.uuid4().int % 10 ** 6)
    with open(os.path.join(inc, cid + ".json"), "w", encoding="utf-8") as f:
        json.dump(cmd, f)
    t0 = time.time()
    while time.time() - t0 < timeout:
        p = os.path.join(AGENT_DIR, "outgoing", cid + ".json")
        if os.path.exists(p):
            time.sleep(0.15)
            try:
                with open(p, encoding="utf-8") as f:
                    return json.load(f)
            except Exception:
                pass
        time.sleep(0.1)
    return None


def file_state():
    try:
        with open(ORCH_JSON, encoding="utf-8") as f:
            return json.load(f)
    except Exception:
        return None


# ------------------------------------------------------------------ API bits
def query():
    """Queue + memory state. HTTP -> agent file -> raw JSON snapshot."""
    try:
        return http_get("/api/orch")
    except Exception:
        pass
    r = agent({"cmd": "orch"})
    if r and r.get("ok") and r.get("state"):
        try:
            return json.loads(r["state"])
        except Exception:
            pass
    return file_state()


def command(action):
    """free_vram | hold | release. HTTP first, agent-file fallback."""
    try:
        return http_post("/api/orch", {"cmd": action})
    except Exception:
        pass
    r = agent({"cmd": "orch", "action": action})
    if r is not None:
        return {"ok": bool(r.get("ok", True)), "via": "agent",
                "why": r.get("why", ""), "freed": r.get("freed")}
    return {"ok": False, "why": "player unreachable (web off + agent files missing)"}


def generate(caption, tier="fast", **extra):
    cmd = {"cmd": "gen", "caption": caption, "tier": tier}
    cmd.update(extra)
    try:
        return http_post("/api/cmd", cmd)
    except Exception:
        pass
    return agent(cmd)


def waitidle(timeout=300, free=False, interval=2.0, verbose=True):
    """Block until the queue is empty (and, with free=True, model memory is
    released too). Returns the final state, or None on timeout."""
    t0 = time.time()
    last = None
    while time.time() - t0 < timeout:
        st = query()
        if st is None:
            if verbose:
                print("  player not reachable yet...", flush=True)
        else:
            depth = st.get("depth", -1)
            resident = st.get("resident", False)
            vram = st.get("vram_mb", 0)
            busy = depth > 0 or resident or (free and vram > 0)
            if verbose and st != last:
                q = st.get("queue", [])
                cur = q[0] if q else {}
                print(f"  [{time.time()-t0:5.0f}s] depth={depth} "
                      f"resident={resident} vram_mb={vram} "
                      f"{'GEN ' + str(cur.get('pct')) + '% ' if cur.get('state')=='generating' else ''}"
                      f"{str(cur.get('caption',''))[:48]}", flush=True)
                last = st
            if not busy:
                if verbose:
                    print(f"  idle after {time.time()-t0:.0f}s", flush=True)
                return st
        time.sleep(interval)
    if verbose:
        print(f"  TIMEOUT after {timeout}s", flush=True)
    return None


# --------------------------------------------------------------------- main
def main(argv):
    if not argv:
        print(__doc__)
        return 2
    c = argv[0]
    if c == "status":
        st = query()
        print(json.dumps(st, indent=2) if st else "player unreachable")
        return 0 if st else 1
    if c == "waitidle":
        timeout, free = 300.0, False
        args = argv[1:]
        i = 0
        while i < len(args):
            if args[i] == "--timeout" and i + 1 < len(args):
                timeout = float(args[i + 1]); i += 2
            elif args[i] == "--free":
                free = True; i += 1
            else:
                i += 1
        st = waitidle(timeout, free)
        print(json.dumps(st) if st else "null")
        return 0 if st else 1
    if c in ("hold", "release", "free"):
        action = {"free": "free_vram"}.get(c, c)
        print(json.dumps(command(action)))
        return 0
    if c == "gen":
        if len(argv) < 2:
            print("gen needs a caption")
            return 2
        tier = "fast"
        if "--tier" in argv:
            j = argv.index("--tier")
            if j + 1 < len(argv):
                tier = argv[j + 1]
                del argv[j:j + 2]
        print(json.dumps(generate(argv[1], tier)))
        return 0
    if c == "watch":
        interval = 2.0
        if "--interval" in argv:
            j = argv.index("--interval")
            interval = float(argv[j + 1])
        last = None
        try:
            while True:
                st = query()
                if st and st != last:
                    print(time.strftime("%H:%M:%S"),
                          f"depth={st.get('depth')} resident={st.get('resident')} "
                          f"vram_mb={st.get('vram_mb')} hold={st.get('hold')}",
                          flush=True)
                    last = st
                time.sleep(interval)
        except KeyboardInterrupt:
            pass
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
