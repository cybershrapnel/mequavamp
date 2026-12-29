# MEQUAVAMP Agent Protocol

MEQUAVAMP can be driven by external programs — AI agents, scripts, hotkey
daemons — through a simple **file-based JSON command protocol**. No network, no
dependencies: drop a file, get a result file.

## How it works

```
%APPDATA%\Mequavamp\agent\
├── incoming\    <- you drop command files here   (<id>.json)
├── outgoing\    <- the player writes results here (<id>.json)
└── processed\   <- commands are archived here after running
```

1. Write a command file to `incoming\` with any unique name, e.g. `0007.json`:
   ```json
   {"cmd": "status"}
   ```
2. The player polls `incoming\` every **400 ms**, executes each command on its
   UI thread (in name order), and:
   - writes the JSON result to `outgoing\<same-name>.json`
   - moves the command to `processed\<same-name>.json`
3. Read `outgoing\<id>.json` for the result. Every result carries an `ok` flag:
   ```json
   {"ok": true,  "...": "..."}        // success
   {"ok": false, "error": "..."}      // failure
   ```

You may also send a **JSON array** of commands in one file; the result is then
`{"ok": true, "results": [ ...one result per command, in order... ]}`.

## The CLI

`agent_cli.py` wraps the whole cycle — write a command, wait for the result,
print it — so you can drive the player from a shell:

```
python agent_cli.py status
python agent_cli.py list tags=true
python agent_cli.py play 0
python agent_cli.py sort title
python agent_cli.py dupes
python agent_cli.py vol 50
python agent_cli.py fixtag 0 title="New Title" artist="Someone"
python agent_cli.py '{"cmd":"build","filter":{"artist_contains":"ado"}}'
python agent_cli.py batch commands.json
```

**Shorthand:** the first token is the command name. A following bare token maps
to that command's natural parameter (`sort`→`by`, `seek`→`seconds`,
`volume`/`vol`→`level`, `play`/`remove`/`fixtag`→`index`). Any `key=value`
token is passed through as a JSON key (numbers / `true` / `false` are coerced).
For anything more complex, pass a full JSON object as one quoted argument.

## Command reference

### Playback & transport
| Command | Params | Result fields |
|---|---|---|
| `play` | `index` (int) | `playing` (new index) |
| `stop` | — | — |
| `pause` | — | — |
| `resume` / `unpause` | — | — |
| `playpause` / `toggle` | — | — |
| `next` | — | — |
| `prev` / `previous` | — | — |
| `volume` / `vol` | `level` (0–100) | `volume` |
| `seek` | `seconds` (float, or `position`) | `position` |
| `shuffle` | `on` (bool; omitted = toggle) | `shuffle` |
| `repeat` | `mode` ("off"/"all"/"one") **or** `level` (0–2) | `repeat` |

### Playlist
| Command | Params | Result fields |
|---|---|---|
| `list` | `tags` (bool; add ID3 tags per track) | `tracks[]`, `count` |
| `status` | — | see below |
| `add` | `path` (str) or `paths` (array; folders are expanded) | `added`, `count` |
| `remove` / `rm` / `del` / `delete` | `index` (int) | `count` |
| `clear` | — | `cleared` (how many were removed) |
| `sort` | `by`: "title"/"artist"/"album"/"name"/"filename"/"path"/"display" | `sorted`, `by` |
| `build` | one rule, see below | `kept` |

`status` returns: `playing`, `paused`, `hasTrack`, `cur`, `sel`, `count`,
`position`, `duration`, `volume`, `shuffle`, `repeat`, `codec`, and (when a
track is loaded) `path`, `display`.

Each `list` track is `{index, playing, path, display, dur}` — plus `title`,
`artist`, `album`, `track`, `year` when you pass `tags:true`.

### `build` — build a playlist from the loaded one
`build` keeps a subset of the current playlist. Give exactly one rule:

```json
{"cmd":"build","filter":{"artist_contains":"ado","title_contains":"live"}}
{"cmd":"build","random":{"count":10}}
{"cmd":"build","range":{"from":0,"to":5}}
```

- `filter` — any of `artist_contains`, `title_contains`, `album_contains`,
  `path_contains` (case-insensitive substring; **all** given fields must match).
- `random` — keep `count` randomly-chosen tracks.
- `range` — keep indices `[from, to)`.

### Library maintenance
| Command | Params | Result fields |
|---|---|---|
| `dupes` / `duplicates` | — | `groups[]` (`{key, tracks[]}`), `redundant` |
| `fixtag` / `tag` / `settags` | `index` **or** `path`; optional `title`,`artist`,`album`,`track`,`year` | `title`,`artist`,`album`,`track`,`year` |

- `dupes` groups tracks sharing title+artist+album (falls back to path for
  untagged tracks). `redundant` = total number of extra copies found.
- `fixtag` rewrites a file's ID3v2.3 tags. **MP3 only.** Omitted fields keep
  their current values, and embedded album art is preserved automatically.

### Music generation (ACE-Step)

The player embeds [ACE-Step 1.5](https://github.com/ACE-Music/ACE-Step-1.5)
generation. A hidden Python worker (`ace\worker.py`, spawned from the ACE-Step
venv) processes a file-based job queue; the player bridges it via
`src/ace.cpp`. Models live in a **pickable folder** (ini `AceModels`,
Studio's FOLDER button; default `J:\AceStep\models`).

| Command | Params | Result fields |
|---|---|---|
| `gen` | `title` (names the output file; `_N` dedup, never overwrites), `caption`, `lyrics`, `instrumental` (bool — forces the `[Instrumental]` lyrics marker, the real ACE-Step mechanism), `tier` ("fast"=2B turbo / "quality"=4B XL turbo), `dit`/`lm` (explicit model names), `thinking` (bool, default true), `bpm`, `duration` (s; internal engine clamps 10-600), `keyscale`, `vocal_language`, `steps`, `batch` (1-8), `seed` (-1 random), `guidance`, `shift`, `format` ("wav" default), `offload` ("auto"/"on"/"off"), `quant`, and remix/cover: `task_type` ("cover"), `src_audio`/`reference_audio` (file path = base latent), `audio_cover_strength`, `repainting_start`/`repainting_end` | `id`, `state:"queued"` |
| `genstatus` | — | `worker{alive,state,pct,desc,msg,vram_mb,dit,lm}`, `pending`, `takes[]` (`{id,file,seed,bpm,duration,keyscale,tier,secs,caption,lyrics,title,instrumental}` newest-first — caption/lyrics feed the Studio's reuse buttons) |
| `genadd` | `id` | `added`, `first` (playlist index), `count`, `file` |

Worker states: `loading` (importing/boot), `loading`+desc (model load),
`generating` (pct 0-100 + desc), `idle`, `error`. `status.json` in
`%APPDATA%\Mequavamp\ace` mirrors this for direct reading. Generated files
land in the outputs dir (ini `AceOut`, default `J:\AceStep\outputs`) as
**32-bit-float 48 kHz WAV** — the player decodes those natively.

### Player + web control

| Command | Params | Result fields |
|---|---|---|
| `state` | — | `status{...}` + `list{tracks[]...}` combined (what the web deck polls) |
| `web` | `on` (bool), `lib` (bool), `gen` (bool), `port` (int), `host` (str) | `running`, `port`, `lib`, `gen` |

### AceStep engine & first-run setup

| Command | Params | Result fields |
|---|---|---|
| `aimode` | `engine`: "python" \| "internal" | `engine`, `available`, `backend` |
| `acesetup` | `folder` (str), `component` (str), `set`: "fast"/"quality"/"all" | `models`, `started`, `active`, `done`, `pct`, `bytesDone`, `bytesTotal`, `current`, `error`, `modelsMissing`, `engine` |
| `dropviz` | `on` (bool), `fullscreen` (bool), `preset` (int) | `visible`, `available`, `backend`, `preset`, `presetCount`, `presetName`, `fullscreen`, `fps`, `frames`, `error` |

- The Studio carries an engine toggle (**PY** = Python worker, **C++** = the
  internal native engine) and a **SETUP** button. On first run (empty model
  folder) the MODEL SETUP overlay appears automatically: choose the folder,
  then download the fast set (~27 GB: turbo 2B DiT + LM 1.7B + VAE + text
  encoder) or the quality set (~46 GB: adds the XL 4B DiT). Downloads resume
  across runs and skip files that are already complete.
- `acesetup` with no action params is a pure status query. `component`
  downloads exactly one component (fast-set names, `acestep-v15-xl-turbo`,
  or the optional LMs `acestep-5Hz-lm-0.6B` / `acestep-5Hz-lm-4B`).
- The internal C++ engine runs generation in-process (no Python at runtime)
  once its ONNX Runtime kernel is present; until then `available` is false
  and generation uses the Python worker.
- Sources: ModelScope first (no auth), HuggingFace fallback, with a
  built-in file manifest as last resort.

### MEGADROP shader visualizer

- The `dropviz` agent command opens/closes the MEGADROP window, toggles
  borderless fullscreen, and switches among the 8 built-in presets
  (BLOOD PLASMA, DEEP EMBER, SPECTRUM RINGS, RING STORM, WAVE RIBBONS,
  VOID KALEIDOSCOPE, EMBER TUNNEL, PARTICLE FIELD). `frames`/`fps` report
  the render loop; `backend` is `d3d11-hardware` or `d3d11-warp`.
- In-window controls: click canvas = next preset, wheel = preset, F or
  right-click = fullscreen, X or ESC = close, top strip drags, edges
  resize. The shader follows the active skin's accent colors.

## Examples

**Sort by artist, then list everything with tags** (one batched file):
```json
[
  {"cmd":"sort","by":"artist"},
  {"cmd":"list","tags":true}
]
```

**Fix a track's tags:**
```json
{"cmd":"fixtag","path":"C:\\Music\\song.mp3","title":"Song","artist":"Artist","album":"Album","track":3,"year":2024}
```

**Build a random 10-track party subset:**
```json
{"cmd":"build","random":{"count":10}}
```

**Generate a track, then add it to the playlist when it's done:**
```json
{"cmd":"gen","caption":"gothic vampire waltz, pipe organ and strings","tier":"fast","instrumental":true,"duration":30}
```
```json
{"cmd":"genstatus"}
```
```json
{"cmd":"genadd","id":"job20261225-003743-1"}
```

**Turn the web deck on for the LAN:**
```json
{"cmd":"web","on":true,"host":"0.0.0.0"}
```

## Web server & deck

An optional embedded HTTP server (`src/web.cpp`) serves a vampire-themed
single-page deck plus JSON APIs. Toggle from the player menu
(**Web server / serve library / serve generator**) or the `web` command.

- **Default**: `http://127.0.0.1:8181` — loopback only. ini keys: `WebOn`,
  `WebPort`, `WebHost` (`0.0.0.0` for LAN — no auth, so only do that on
  trusted networks), `WebLib`, `WebGen`.
- **Endpoints**: `GET /` (deck UI), `GET /api/state`, `GET /api/list`,
  `POST /api/cmd` (any agent command as the JSON body), `GET /api/gen/status`,
  `GET /api/audio?path=<file>` (streaming with HTTP Range).
- **Gating**: `gen`/`genstatus`/`genadd` require the generator toggle; every
  other command requires the library toggle; otherwise `403`.
- **Audio security**: `/api/audio` serves only files that are in the current
  playlist or under the ACE-Step outputs dir — anything else is `403`.
- **Browser compatibility**: ACE-Step writes 32-bit-float WAV, which browsers
  handle unreliably in `<audio>`; the server transcodes float WAV to PCM16 on
  the fly (mp3/PCM stream untouched). Range requests work on both paths.
- Every API call runs through the same agent file protocol above, so the web
  deck and external agents are interchangeable clients.

## Orchestrator — cross-app GPU/queue coordination

MEQUAVAMP shares its generation queue + model-memory state so video (ComfyUI),
text (LLM) and audio (ACE-Step) jobs can coexist on one GPU. Toggle: the
Studio's **ORCH** checkbox (ini `AceOrch`, default on). While on, the player
publishes:

- **`ace\orchestrator.json`** — refreshed ~1.6 s, read-only snapshot:
  `{ts, engine, hold, depth, queue:[{id,state,pct,caption}], resident,
  vram_mb, ram_cache, free_idle, done:[ids]}`
  - `depth` = queue length (queued + running); `0` = idle.
  - `state` per job: `queued` | `generating` (with live `pct`).
  - `resident` = internal-engine model sessions loaded now; for the Python
    worker watch `vram_mb` instead.
- **HTTP** — `GET /api/orch` returns the same JSON (web server on + AceOrch).
  `POST /api/orch` with `{"cmd":"free_vram"|"hold"|"release"}`:
  - `free_vram` — release ALL model memory now; refuses while generating
    (`{"ok":false,"why":"internal queue busy"}`) — retry when idle.
  - `hold` / `release` — pause / resume queue processing (jobs stay queued).
- **Agent command** `orch` — same surface without the web server:
  `{"cmd":"orch"}` → `{ok, state, hold, engine}`;
  `{"cmd":"orch","action":"free_vram"|"hold"|"release"}` → `{ok, freed?, why?}`.

Memory-policy checkboxes (Studio / ini):

- **RAM CACHE** (`AceRamCache`) — keep/warm the models in system RAM. Internal
  engine: ORT sessions stay resident (~10 GB RAM; warm reload ~0 s vs ~13 s
  cold). Python worker: OS page cache warmed so re-init reads from RAM.
- **FREE IDLE** (`AceFreeIdle`) — when the queue drains, release model memory
  (internal: sessions freed; Python: worker frees VRAM). GPU then belongs to
  the other apps; the next generation reloads (instant with RAM CACHE on).
- **`ace\idle_policy.json`** — what the Python worker reads each loop:
  `{ram_cache, free_idle, orch, hold, ts}`.

Coordination patterns (working reference: `tools/orchestrator_example.py`):

1. Video/LLM app wants the GPU → `free_vram` (or just wait — FREE IDLE
   releases naturally when the audio queue drains).
2. Block on `depth==0 && !resident` (`waitidle --free`) before the heavy job.
3. Run it; MEQUAVAMP keeps accepting jobs — they queue and run after.
4. `release` to unpause; MEQUAVAMP reloads from the RAM cache when configured.

Note: agent/web `gen` respects the Studio's engine mode (PY worker or the
internal C++ kernel) — external apps do not need to care which runs.
**Internal-engine v1 limit**: the DiT-only kernel conditions on lyric TEXT —
`gen` with the internal engine requires a non-empty `lyrics` (and refuses
`instrumental`) with a clear error instead of producing junk. It also enforces the DiT's
conditioning rule **tokens <= T/2** (T = duration*25): lyrics+prompt too long
for the duration are rejected up front with an actionable message ("need >= Xs
of audio ... raise DUR or shorten lyrics") instead of an ORT crash. Lyrics-free or
instrumental generation → use the PY engine (full pipeline; its LM handles
both). LM glue for the kernel is the planned phase B.

**Internal-engine parity (2026-12-27)**: the kernel now reproduces the real
ACE-Step pipeline at fp32 epsilon — captured real run (seed 42, turbo 2B,
10 s) vs kernel with the same injected noise: **audio corr 1.000000,
rel 7.5e-6**, all 8 DiT steps matching ~1e-6. Requirements for parity:

- **Real conditioning templates**: text = `SFT_GEN_PROMPT` (instruction +
  caption + metas + `<|endoftext|>`, ≤256 tokens); lyrics =
  `# Languages\n{lang}\n\n# Lyric\n{lyrics}<|endoftext|>` (≤2048) run through
  the **embedding table only** (`embed_tokens`, kit `verify/qwen3_embed.bin`).
- **fp32 condition encoder REQUIRED**: `encoders/condition_encoder.onnx`
  (+`.data`, 2.4 GB) — re-exported from `acestep-v15-turbo` with
  `scripts/export_encoders.py` (skip part 1 on torch 2.7.1 — the text-encoder
  re-export crashes; `qwen3_embedding.onnx` is already bit-exact). The int8
  export shifts enc_h ~2.5% and the DiT amplifies that into ~26% velocity
  error (audio corr ~0.8 = degraded audio). The kernel prefers fp32 and
  falls back to int8 when absent.
- **Per-step DCW** (turbo default): orthonormal Haar double-band correction
  after every Euler update — matches `pytorch_wavelets` to 7.5e-8.
- **Peak normalization to −1 dBFS** (0.891) on output, like the real
  pipeline's `normalize_audio()` — unnormalized VAE output peaks >1.0 and
  clips on DACs.
- **Tokenizer**: added/special tokens (`<|endoftext|>`) are split out BEFORE
  pre-tokenization (HF-exact two-pass). A lyrics string ending in `.` used to
  fragment the eos token (`.<|` piece) → +5 lyric tokens → wrong enc_h length
  (119 vs 114) → garbled audio. This was the user-facing garble.

## Notes for agent authors

- Commands run on the player's UI thread, one at a time, in filename order —
  they are serialized and safe to batch.
- A result appears within ~400 ms of the command being dropped, plus execution
  time (`fixtag` and `list tags:true` re-read files from disk).
- Use a unique command filename; the result is written under the same name.
- If the player isn't running, commands simply wait in `incoming\` until it
  starts.
- `agent_cli.py` handles the write/wait/read cycle and removes the command on
  timeout, so a stale file is never re-run by a later launch.
