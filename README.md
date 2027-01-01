<div align="center">

<img src="docs/banner.png" alt="MEQUAVAMP" width="100%"/>

### A vampire's jukebox. Winamp-shaped, blood-dark, zero mercy for silence.

**Now with AI music generation and a built-in music-video bridge.**

[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=c%2B%2B&logoColor=white)]()
[![Platform](https://img.shields.io/badge/platform-Windows-0078D6?logo=windows&logoColor=white)]()
[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Release](https://img.shields.io/badge/release-v2.2.0-CRIMSON)](https://github.com/cybershrapnel/mequavamp/releases)
[![Audio](https://img.shields.io/badge/audio-XAudio2%20gapless-8A2BE2)]()

</div>

---

MEQUAVAMP is a complete reimagining of the classic Winamp experience, written from
scratch in **C++17 / Win32 / GDI / XAudio2** — one small executable, no installer,
no runtime bloat. On top of the player sits a full **AI music-generation studio**
(two interchangeable engines), a **cross-app GPU orchestrator**, and a **bridge that
hands any generated track to [ltx-strata](https://github.com/cybershrapnel) for
music-video rendering**.

<img src="docs/logo.png" align="right" width="120" alt="logo"/>

## What it is

The classic three-window layout — skinned main bar, playlist editor, spectrum
visualizer — plus a built-in AI studio and the extras below:

- **Gapless playback, on by default.** The next track is pre-decoded while the current one plays;
  the transition swaps voices with no teardown gap (measured < 150 ms, typically
  ~30 ms).
- **AI music generation, built in.** Generate whole tracks from a text prompt with
  **ACE-Step-1.5** — either through the Python/CUDA worker or a **native C++ engine** (GPU by default)
  (ONNX Runtime) that runs on CPU with bit-for-bit parity against the reference.
- **A music-video pipeline.** Every finished track gets an **LTX** button that stages
  it straight into **ltx-strata** for full music-video generation — no file juggling.
- **Cross-app GPU sharing.** A tiny dependency-free orchestrator lets MEQUAVAMP and
  ltx-strata agree on *who holds the GPU right now* so they never OOM each other.
- **Click-free everything.** Master-volume fades on load/stop/pause/resume; pause
  stops the voice at a *buffer boundary* so resume is sample-exact.
- **Embedded album art** (ID3v2 APIC/PIC via GDI+), MP3 **and** WAV, ID3v1/v2 tags,
  drag & drop, global hotkeys, system tray, taskbar caption, rotating debug log.

Built to survive real use: **single-instance** (a second launch focuses the running
one), unplayable files are **skipped automatically** (loop-guarded), multichannel WAVs
are **downmixed** rather than rejected.

<br clear="right"/>

## Interface

<img src="docs/ui-overview.png" width="100%" alt="MEQUAVAMP interface"/>

*The schematic above is illustrative. Frameless, magnetically-dockable windows: the
main bar, playlist, visualizer, equalizer, album art, and the ACE Studio — which ships
in three switchable skins (**V1** classic deck, **V2** compact, **V3** a roomy
two-column studio with its own decimal zoom, independent of the player's 1×/2×/3× scale).*

| Window | What's in it |
|---|---|
| **MEQUAVAMP** (main bar) | title strip with EQ/PL/VZ buttons, scrolling track title, transport, shuffle/repeat, LED time panel, seek bar with hover preview, volume, codec readout, fangs + state LED |
| **Playlist** | index / title / duration, now-playing marker, drag-to-reorder, ADD/DIR/DEL/CLR/SAVE/LOAD, wheel + keyboard nav, double-click to play |
| **Visualizer** | 52-band log-spaced FFT spectrum with peak caps + glow, plus a MilkDrop-style drop visualizer mode |
| **Equalizer** | 10 sliders (drag, double-click to zero), ON/OFF LED, RESET, persisted |
| **Album Art** | current track's embedded cover, scale-to-fit; fang placeholder when there's none |
| **ACE Studio** | prompt/lyrics/title composition, model + duration + instrumental controls, generation queue, per-take reuse / remix / **LTX** actions |

## AI music generation (ACE-Step)

Two engines, one studio — switchable per generation:

| | **PY worker** | **Internal C++ engine** |
|---|---|---|
| Backend | ACE-Step-1.5 (Python, CUDA) | ONNX Runtime (DiT + tokenizer) |
| Hardware | GPU | GPU (CUDA EP, default) with automatic CPU fallback |
| Quality | full LM + DiT pipeline | parity-verified vs Python (**corr 1.000000**); GPU↔CPU same-seed **0.999986** |
| Models | 2B (fast) / 4B (quality) | exported ONNX, self-downloading |

- **Instrumentals** just work (the studio forces the model's instrumental marker).
- **Remix / base-latent**: reuse any finished take as the source latent for a new
  generation (`task_type=cover`).
- **Dynamic durations** (T = duration × 25, guarded minimum), unique auto-titling that
  never overwrites, a live queue with progress, and RAM-cache / free-VRAM-when-idle
  toggles.
- First run is **self-sufficient**: it asks where to keep models and downloads them.

See **[docs/ACESTEP.md](docs/ACESTEP.md)** for the full picture.

## Dual-app integration: ltx-strata

Every generated track carries an **LTX** button (it appears only when ltx-strata is
reachable). Clicking it hands the track to ltx-strata as the **source-audio driver for
a full music-video generation**:

- **ltx-strata on this PC** → the audio *file path* is passed straight over.
- **ltx-strata on another machine** → the audio *file is uploaded* first, then
  generated from the path it lands on.

The hand-off **stages** the track in ltx-strata's UI (it does *not* auto-render), so
you can set ltx's prompt/images/knobs and press Generate yourself. A background probe
watches for ltx-strata every few seconds, and the [GPU orchestrator](docs/GPU_ORCHESTRATOR.md)
keeps the two apps from fighting over the card.

See **[docs/LTX_INTEGRATION.md](docs/LTX_INTEGRATION.md)**.

## Quick start

1. Grab the latest **`MEQUAVAMP-v2.2.0-win64.zip`** from
   [Releases](../../releases), extract anywhere, run `mequavamp.exe`.
   *(The zip bundles every runtime DLL — nothing else to install.)*
2. Drop music onto the window, or open **ACE Studio** and generate a track.
3. To enable music-video hand-off, run **ltx-strata** on this PC (or set `LtxHost` in
   the ini to a network box) — the **LTX** buttons appear on your tracks.

## Build

Needs MSYS2 ucrt64 (`g++`, `windres`) and ONNX Runtime for the C++ engine:

```bat
build.bat
```

or

```bash
export PATH="/c/msys64/ucrt64/bin:$PATH"
make
```

Full instructions, dependencies, and the runtime-DLL notes live in
**[docs/BUILD.md](docs/BUILD.md)**.

## Controls

- **Space** play/pause · **Z/X** prev/next · **S** stop · **↑/↓** volume · **←/→** seek 5 s
- **Ctrl+Alt+←/→/P/S** the same, globally (toggle via right-click menu)
- Drag files onto either window · double-click a playlist row to play
- **ART / EQ / PL / VZ** title buttons toggle the extra windows · right-click for menus

## Architecture

<img src="docs/architecture.png" width="100%" alt="architecture"/>

One `main.cpp` Win32 UI over a small set of focused modules; audio flows
decoder → **EQ** → visualizer tap → XAudio2 source voice → mastering voice → device.
Generation runs out-of-process (PY worker) or in-process (C++ engine). Full detail in
**[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**.

## Data & configuration

`%APPDATA%\Mequavamp\`: `mequavamp.ini` (settings, needs the `[Main]` header),
`playlist.mqp` (UTF-8 paths), `mequavamp.log` (rotating at 256 KB), and the `ace\`
job folder. Models live wherever you point them (default `J:\AceStep`).

## Documentation

| Doc | Covers |
|---|---|
| [ARCHITECTURE.md](docs/ARCHITECTURE.md) | modules, audio path, generation path, design decisions |
| [BUILD.md](docs/BUILD.md) | toolchain, dependencies, runtime DLLs, first-run model setup |
| [FEATURES.md](docs/FEATURES.md) | exhaustive feature reference |
| [ACESTEP.md](docs/ACESTEP.md) | the two generation engines, models, remix, queue |
| [LTX_INTEGRATION.md](docs/LTX_INTEGRATION.md) | the ltx-strata audio-import bridge |
| [GPU_ORCHESTRATOR.md](docs/GPU_ORCHESTRATOR.md) | the cross-app GPU lock protocol |
| [AGENT_PROTOCOL.md](AGENT_PROTOCOL.md) | file-based JSON control/monitoring inbox |

## Notes (hard-won)

- **XAudio2 has no `SetPause`.** Pause is `Stop()` — which *retains* the buffer queue —
  plus `Start()`, gated at a buffer boundary so resume is sample-exact.
- **COM must be initialized** before `CreateMasteringVoice`.
- **Buffer events must be auto-reset.** Manual-reset left stale signals and the producer
  overwrote live buffers — timing stayed perfect while audio corrupted.
- **The exe needs its runtime DLLs beside it** (`libgcc_s_seh-1`, `libstdc++-6`,
  `libwinpthread-1`, `onnxruntime`) — the release zip includes them; a bare rebuild must
  copy them or the loader kills the app before it draws a pixel.
- **ICO files are BGR(A).** Getting the channel order wrong paints your blood-dark icon
  blue-purple.

## Honest limitations

MEQUAVAMP is a focused rebuild, not a full Winamp superset — Winamp's plugin era
shipped years of features this doesn't have (yet):

- **Formats:** MP3 and WAV only — no FLAC / M4A / OGG / module support yet.
- **No plugin API** — no input/output plugins, no ML playlists, no media library,
  no internet radio.
- **AI generation is a big download** — ACE-Step models are multi-GB; the C++
  ONNX engine set is ~14 GB. Both download in-app.
- **GPU generation shares the card** — the C++ engine takes the orchestrator lock
  like the PY worker; on a saturated GPU it waits its turn, and if CUDA can't allocate
  it falls back to CPU automatically (reason shown in SETUP / agent `cppgpu`).
- **Known bug:** launching a second instance while one is already running can
  crash instead of focusing the existing window.

## License

[MIT](LICENSE) © 2026 MEQUAVAMP contributors.

<div align="center">

**MEQUAVAMP** — bite into your music. 🧛

</div>
