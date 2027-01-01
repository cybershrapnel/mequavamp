# Cross-App GPU Orchestrator

A tiny, dependency-free protocol that lets every GPU app on one machine agree on
**who holds the GPU right now**, so apps like **MEQUAVAMP** (ACE-Step music) and
**ltx-strata** (LTX-Video) can share a single card (e.g. one RTX 3060 12 GB)
without OOM-ing each other — and can see each other's queues ("cross talk").

There is no daemon and no required network port: coordination happens through a
shared folder of small JSON files. Any language that can read/write a file can
participate.

---

## 1. The shared folder

```
%APPDATA%\gpu-orch\
```

(On this box: `C:\Users\shrap\AppData\Roaming\gpu-orch\`. Every app runs as the
same Windows user, so `%APPDATA%` resolves identically for all of them.)

Three kinds of files live there:

| File              | Written by            | Purpose                          |
|-------------------|-----------------------|----------------------------------|
| `gpu-owner.json`  | whoever holds the GPU | the GPU **lock**                 |
| `mequavamp.json`  | MEQUAVAMP             | its published state (queue/vram) |
| `ltx-strata.json` | ltx-strata            | its published state              |
| `<other>.json`    | any peer app          | that app's published state       |

All writes are **atomic**: write `<name>.json.tmp`, then rename over
`<name>.json` (Windows `MoveFileEx`/`os.replace`; readers never see a partial
file).

---

## 2. `gpu-owner.json` — the lock

```json
{ "owner": "ltx-strata", "ts": 1798456800.5, "ttl": 240.0 }
```

- `owner` — app name holding the GPU, or `null` when free.
- `ts`    — epoch seconds the lock was last (re)written.
- `ttl`   — seconds the lock stays valid **without a refresh**.

### Rules
1. **Acquire** before heavy GPU work: if `owner` is `null`, missing, equal to
   your name, or **stale** (`now - ts > ttl`), atomically write
   `{owner: <you>, ts: now, ttl: 240}`. Otherwise a live peer holds it — **wait**.
2. **Refresh** `ts` **during** long work (every < ttl seconds). MEQUAVAMP's
   worker does this from its progress callback. A peer that forgets to refresh
   will have its lock stolen after `ttl` — refresh or use a larger `ttl`.
3. **Release** when done: if `owner == <you>`, write `{owner: null, ts: now}`.
4. **Yield / wait**: while a *fresh* peer lock exists, do not start GPU work.
   Poll every ~2 s. Never hard-steal a fresh lock (that OOMs the peer).
5. **Crash safety**: a stale lock (`now - ts > ttl`) is treated as free, so a
   crashed app can't hold the GPU forever. MEQUAVAMP also has a last-resort
   deadlock escape (force-acquire after 30 min) — peers should not rely on it.

`ttl = 240 s` is the default. Music generations finish well inside it; video
generations can be longer, so **ltx-strata must refresh** (rule 2) or raise its
`ttl`.

---

## 3. `<app>.json` — published state (the "cross talk")

Each app publishes its own state so peers can see the queue and decide whether
to wait. MEQUAVAMP writes `mequavamp.json` ~1.6×/s:

```json
{
  "ts": 1798456800,
  "engine": "python",          // "python" (ACE-Step worker, GPU) | "internal" (C++ DiT, GPU or CPU)
  "hold": false,               // queue paused by orchestrator
  "depth": 1,                  // jobs waiting/running
  "queue": [ { "id": "...", "state": "generating", "pct": 42, "caption": "..." } ],
  "resident": true,            // models loaded in RAM/VRAM
  "vram_mb": 8123,             // reserved VRAM
  "ram_cache": true,
  "free_idle": true,
  "done": [ "..." ],           // last few finished job ids
  "gpu_owner": { "owner": "mequavamp", "ts": 1798456800.5, "ttl": 240.0 },
  "peer":      { "ts": 1798456799, "state": "rendering", "depth": 1, "vram_mb": 9000 }
}
```

`gpu_owner` and `peer` are copied verbatim from the shared `gpu-owner.json` and
the current holder's `<app>.json` (or `null`). **ltx-strata** should publish an
analogous `ltx-strata.json` — at minimum:

```json
{ "ts": 1798456800, "state": "idle|loading|rendering", "depth": 0,
  "queue": [], "vram_mb": 0, "wants_gpu": false }
```

Reading a peer's file tells you its queue depth and whether it is mid-render, so
you can avoid grabbing the GPU while it is busy (and vice-versa).

---

## 4. HTTP surface (MEQUAVAMP only, optional)

MEQUAVAMP also exposes its state over loopback HTTP (gated by `[Main] AceOrch=1`):

- `GET  http://127.0.0.1:8181/api/orch` → the full `mequavamp.json` above
  (includes `gpu_owner` + `peer`).
- `POST http://127.0.0.1:8181/api/orch` `{"cmd":"hold"|"release"|"free_vram"}`
  → pause/resume the MEQUAVAMP queue, or free its VRAM now.

Peers **may** use these instead of (or in addition to) the files, but the files
are the canonical, app-agnostic interface — ltx-strata is not required to run an
HTTP client.

---

## 5. ltx-strata integration (what to build)

ltx-strata is a C++/CUDA app; it already has an HTTP server and file I/O. To join
the orchestrator:

1. **On startup**: `CreateDirectory("%APPDATA%\\gpu-orch")`.
2. **Before a video generation** (in `generate_cmd`, before the encoder/DiT):
   - loop: read `gpu-owner.json`; if free/stale/you → write yourself as owner and
     break; else sleep 2 s and retry (publish `waiting_gpu` meanwhile).
   - write `ltx-strata.json` with `state:"rendering"`, queue depth, VRAM.
3. **During** the generation: refresh `gpu-owner.json.ts` every < 240 s (a timer
   thread, or bump it between pipeline stages).
4. **After**: write `gpu-owner.json {owner:null}`, set `ltx-strata.json`
   `state:"idle"`.
5. **Idle**: keep publishing `ltx-strata.json` (state/depth/vram) so MEQUAVAMP can
   see you; optionally read `mequavamp.json` to avoid starting a render while
   MEQUAVAMP is mid-generation (polite, not required — the lock is the authority).

Pseudocode (language-agnostic):

```text
acquire_gpu():
    loop:
        o = read_json("gpu-owner.json")
        if o.owner in (null, me) or now - o.ts > o.ttl:
            write_json("gpu-owner.json", {owner: ME, ts: now, ttl: 240})
            return true
        sleep(2)

release_gpu():
    o = read_json("gpu-owner.json")
    if o.owner == ME:
        write_json("gpu-owner.json", {owner: null, ts: now, ttl: 240})
```

---

## 6. MEQUAVAMP implementation map

- **Worker (`ace/worker.py`)** — the GPU user. `gpu_wait_for_turn()` yields to a
  peer then acquires; `gpu_refresh()` runs from the progress callback; the job's
  `finally` calls `gpu_release()`. While waiting it heartbeats `state:"waiting_gpu"`
  so the player never sees it as dead.
- **App (`src/main.cpp`)** — the publisher/hub. The poller reads `gpu-owner.json`
  + the holder's `<app>.json`, folds them into `orchestrator.json` (and the shared
  `mequavamp.json`) as `gpu_owner` / `peer`, and serves them via `/api/orch`.
- **Note** — both GPU users take the lock: the PY worker (`ace/worker.py`) and the
  internal C++ engine. `src/acecpp.cpp` ports the same acquire / refresh / release /
  wait-for-turn protocol in C++ (240 s TTL, 1800 s force-take, honors cancel + hold,
  heartbeats `state:"waiting_gpu"` while queued). C++ runs that fell back to CPU never
  contend, so they skip the lock entirely.
