# Features

An exhaustive reference. For the *why* behind things see [ARCHITECTURE.md](ARCHITECTURE.md);
for the command/agent surface see [AGENT_PROTOCOL.md](../AGENT_PROTOCOL.md).

## Playback

- **Gapless.** Next track pre-decoded into a standby producer; voice swap with no teardown
  gap (< 150 ms measured, typically ~30 ms).
- **Sample-exact pause.** Pause stops the voice at a *buffer boundary*; resume is
  sample-exact — no rewind stutter, no pops.
- **Click-free.** Master-volume fades on load/stop/pause/resume live on the mastering voice.
- **10-band equalizer** (60 Hz … 16 kHz, ±12 dB, RBJ biquads, soft-clip) applied in the
  decode path — the visualizer shows the EQ'd signal, exactly what the speakers get.
- **MP3 + WAV.** minimp3 (frame-carry, byte-estimate seek + correction) and a native
  RIFF/WAV reader (8/16/24/32-bit PCM + 32-bit float). Multichannel WAVs are **downmixed**,
  not rejected.
- **Robust.** Single-instance (a second launch focuses the running one); unplayable files
  are skipped automatically (loop-guarded); rotating debug log.

## Library & tags

- **Playlist editor:** index / title / duration, now-playing marker, hover rows,
  drag-to-reorder, ADD/DIR/DEL/CLR/SAVE/LOAD, wheel + scrollbar + keyboard, double-click
  to play, resizable.
- **ID3v1 + ID3v2** read/write (incl. unsync frames), UTF-8/ANSI. `fixtag` rewrites tags
  (MP3) and preserves embedded art.
- **Embedded album art** (APIC/PIC) decoded via GDI+, shown in its own skinned window.
- **Drag & drop** files/folders onto either window; `build` filters a playlist by
  artist/title/album/path, random subset, or index range; `dupes` finds duplicates.

## Windows & chrome

- **Frameless, dockable.** Every window is borderless with a hand-drawn skin, a drag strip,
  and magnetic edge-snapping. No ugly title bars anywhere.
- **Main bar** (275×110): EQ/PL/VZ buttons, scrolling title, transport, shuffle/repeat
  glyphs, LED time panel, seek bar with hover-time preview, volume + speaker icon, codec
  readout, fangs + wordmark + state LED.
- **UI scale modes** 1× / 2× / 3× for the player windows (the ACE Studio V3 has its own
  independent decimal zoom — see below).
- **System tray** icon; **taskbar caption** shows the current track; **global hotkeys**.

## Visualizers

- **Spectrum:** 52-band log-spaced FFT (1024-pt, Hann), peak caps, glow, standby wave.
- **MEGADROP** shader visualizer (D3D11): 8 presets — BLOOD PLASMA, DEEP EMBER, SPECTRUM
  RINGS, RING STORM, WAVE RIBBONS, VOID KALEIDOSCOPE, EMBER TUNNEL, PARTICLE FIELD.
  Borderless fullscreen, follows the active skin's accent colors. Click = next preset,
  wheel = preset, F/right-click = fullscreen, X/ESC = close.

## ACE Studio — AI music generation

Two interchangeable engines behind one studio (switch per generation):

| | PY worker | Internal C++ engine |
|---|---|---|
| Backend | ACE-Step-1.5 (Python, CUDA) | ONNX Runtime DiT + tokenizer |
| Hardware | GPU (orchestrated) | GPU (CUDA EP, default) / CPU fallback |
| Pipeline | full LM + DiT | DiT-only (conditions on lyric text) |
| Parity | reference | corr **1.000000** vs Python |

- **Prompt → track** from a caption (+ optional lyrics), with **title** auto-dedup
  (`_N` suffix, never overwrites).
- **Instrumentals** just work (forces the model's `[Instrumental]` marker on PY; the C++
  engine routes instrumentals to PY).
- **COMPUTE: GPU/CPU** — the C++ engine runs on CUDA by default and falls back to CPU
  automatically when the card can't take it; toggle it in SETUP (all UI modes) or via
  the agent (`cppgpu`).
- **Remix / base-latent:** reuse any finished take as the source latent (`task_type=cover`,
  `src_audio`), with cover strength / repaint range.
- **Dynamic durations** (T = duration × 25; guarded minimum), BPM, key scale, seed, steps,
  guidance, batch (1–8), thinking mode.
- **Live queue** with per-job state + progress; RAM-cache / free-VRAM-when-idle toggles;
  orchestrator-aware GPU sharing.
- **Self-sufficient first run:** asks for a model folder, downloads fast (~27 GB) or
  quality (~46 GB) sets, resumable.

Full detail: [ACESTEP.md](ACESTEP.md).

## Studio UI modes

- **V1** — classic deck. **V2** — compact. **V3** — a roomy **two-column studio**
  (left = creation, right = results) in a large window.
- The **V** button cycles V1 → V2 → V3.
- **V3 has its own decimal zoom** (`−  100%  +`, 10% steps) that scales window + layout +
  fonts together, **independent** of the player's 1×/2×/3× scale — so it never inherits a
  mismatched size.

## ltx-strata bridge (music video)

- Every finished track grows an **LTX** button — shown only when ltx-strata is reachable
  (a background probe hits `/api/status` on `:8791` every 5 s).
- Clicking it **stages** the track in ltx-strata's UI as the source-audio driver for a full
  music-video generation (it does *not* auto-render — you set ltx's options and press
  Generate there).
- **Local** ltx-strata → the file *path* is passed over. **Remote** → the audio *file is
  uploaded* first, then generated from the returned path.

Full detail: [LTX_INTEGRATION.md](LTX_INTEGRATION.md).

## Web server & deck

- Optional embedded HTTP server (`src/web.cpp`), default `http://127.0.0.1:8181`
  (loopback). Vampire-themed single-page deck + JSON APIs.
- Endpoints: `GET /` (deck), `GET /api/state`, `GET /api/list`, `POST /api/cmd` (any agent
  command), `GET /api/gen/status`, `GET /api/orch`, `GET /api/audio?path=…` (Range
  streaming; float WAV transcoded to PCM16 on the fly for browsers).
- Gating: generation commands need the generator toggle; library commands need the library
  toggle; `/api/audio` only serves playlist/ACE-output files.

## Agent protocol & orchestrator

- **File-based JSON agent protocol** (`%APPDATA%\Mequavamp\agent\`) — drop a command, get a
  result; `agent_cli.py` wraps the cycle. Driven by AI agents, scripts, hotkey daemons.
- **Cross-app GPU orchestrator** (`%APPDATA%\gpu-orch\`) — a dependency-free lock + state
  exchange so MEQUAVAMP and ltx-strata (or any peer) share one GPU without OOM.
  See [GPU_ORCHESTRATOR.md](GPU_ORCHESTRATOR.md).

## Controls

- **Space** play/pause · **Z/X** prev/next · **S** stop · **↑/↓** volume · **←/→** seek 5 s
- **Ctrl+Alt+←/→/P/S** the same, globally (toggle via right-click menu)
- Drag files onto either window · double-click a playlist row to play
- **ART / EQ / PL / VZ** title buttons toggle the extra windows · right-click for menus

## Configuration

`%APPDATA%\Mequavamp\mequavamp.ini` (requires the `[Main]` header).

| Key | Meaning |
|---|---|
| `Skin` | active skin name |
| `UiScale` | player window scale (1 / 2 / 3) |
| `WebOn` `WebPort` `WebHost` `WebLib` `WebGen` | web server toggle, port, bind host, library/generator gating |
| `AceVisible` | ACE Studio open on launch |
| `AceEngine` | generation engine (Python worker vs internal C++) |
| `AceCppGpu` | C++ engine compute device: 1 = GPU (CUDA, default), 0 = CPU |
| `AceTorchLib` | folder with the CUDA runtime DLLs (default: ACE-Step venv `torch\lib`) |
| `AceRamCache` | keep/warm models in system RAM |
| `AceFreeIdle` | free model memory when the queue drains |
| `AceOrch` | publish/obey the GPU orchestrator |
| `AceQueueOpen` | queue panel open |
| `AceMax` | studio maximized (0/1) |
| `AceUiMode` | studio UI mode (0 = V1, 1 = V2, 2 = V3) |
| `AceV3Scale` | V3 decimal zoom, percent (e.g. 100) |
| `AceRepo` `AceModels` `AceOut` | model / output folders (default on `J:\AceStep`) |
| `LtxHost` `LtxPort` | ltx-strata address for the video bridge (default `127.0.0.1:8791`) |
