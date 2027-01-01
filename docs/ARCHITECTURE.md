# Architecture

MEQUAVAMP is a single C++17/Win32 executable: a frameless-window music player with an
embedded AI music-generation studio, a cross-app GPU orchestrator, and a bridge to
ltx-strata for music-video rendering. There is no framework, no installer, and no
mandatory runtime — just `mequavamp.exe` beside a handful of DLLs.

<img src="architecture.png" width="100%" alt="architecture"/>

## Design principles

1. **One small exe.** Everything (UI, audio, generation bridge, HTTP server, downloader)
   lives in one process tree. No daemon is *required*; every cross-process protocol is
   file-based so any language can participate.
2. **Frameless windows, custom chrome.** Every window is `WS_POPUP` with hand-drawn
   borders, a drag strip, and `WM_NCHITTEST` hit-testing — no ugly title bars, magnetic
   edge-snapping when docked.
3. **Skins are data.** The theme is a table of mutable `COLORREF`s; a skin swap repaints
   everything. Preset skins + a color editor.
4. **Two generation engines behind one studio.** The Python worker (full ACE-Step
   pipeline, GPU) and the internal C++ engine (ONNX Runtime DiT, CPU) are interchangeable;
   the UI and agent commands don't care which runs.
5. **Politeness on shared hardware.** The GPU orchestrator and the ltx-strata bridge both
   assume another app may own the GPU and coordinate rather than contend.

## Source map

| Path | Role |
|---|---|
| `src/main.cpp` | The whole Win32 UI: frameless/dockable windows, GDI + GDI+ painting, skins, drag & drop, hotkeys, INI, the ACE Studio (V1/V2/V3), the playlist, the ltx-strata bridge, and the 400 ms poller that drives generation/agent/orchestrator state. |
| `src/engine.cpp/.h` | XAudio2 playback: 8-buffer producer pool, boundary-gated pause, master fades, gapless prep thread, absolute position tracking. |
| `src/decoders.cpp/.h` | minimp3 (MP3, frame-carry, byte-estimate seek + correction) and a native RIFF/WAV reader (8/16/24/32-bit PCM + 32-bit float), multichannel downmix. |
| `src/eq.cpp/.h` | 10-band RBJ biquad equalizer, direct-form I, soft-clip protection, applied in the decode path. |
| `src/tags.cpp/.h` | ID3v1 + ID3v2 reading/writing (incl. unsync frames and APIC/PIC cover art), UTF-8/ANSI. |
| `src/art.cpp/.h` | GDI+ embedded-cover decode (memory stream) + scale-to-fit draw. |
| `src/fft.h` | Iterative radix-2 FFT with precomputed tables (feeds the spectrum). |
| `src/dropviz.cpp/.h` | MEGADROP shader visualizer (D3D11, 8 presets, skin-accent aware). |
| `src/ace.cpp/.h` | Bridge to the **Python** ACE-Step worker: writes job JSON, polls `status.json`/results. |
| `src/acecpp.cpp/.h` | The **internal C++** generation engine (ONNX Runtime), in-process. |
| `src/kernel/chain.cpp` | DiT conditioning + Euler/DCW step chain for the C++ engine. |
| `src/kernel/ort_session.cpp` | ONNX Runtime session wrapper (providers, IO binding). |
| `src/kernel/tokenizer.cpp` | HF-exact tokenizer (two-pass, special-token split before pre-tokenization). |
| `src/web.cpp/.h`, `src/web_ui.h` | Embedded HTTP server (`:8181`): vampire deck UI + JSON APIs + Range audio streaming. |
| `src/dl.cpp/.h` | WinHTTP downloader (resumable model fetch, ModelScope → HF → manifest). |
| `src/common.h` | String/file helpers, `logLine` (open-write-close per call, crash-safe), theme colors. |
| `src/json.h` | Tiny JSON parse/dump (`mj::parse`, `Value`). |
| `ace/worker.py` | The Python ACE-Step worker (spawned from the ACE-Step venv); GPU user, orchestrator peer. |
| `agent_cli.py` | Shell client for the file-based agent protocol. |
| `tools/` | `make_icon.py`, `make_demo.py`, `make_kit_bins.py`, `orchestrator_example.py`. |
| `test_*.cpp` | Headless verification harnesses (compile against `src/`). |

## Audio path

```
file → decoder (MP3/WAV → float32 stereo) → EQ (10-band) → visualizer tap
     → XAudio2 source voice → mastering voice (all fades live here) → device
```

The next track is pre-decoded into a standby producer so the gapless swap has no
teardown gap. Pause is `Stop()` + `Start()` gated at a *buffer boundary* (XAudio2 has no
`SetPause`), which keeps resume sample-exact.

## Generation path

**PY engine** — `main.cpp` writes a job file; `ace/worker.py` (ACE-Step venv, CUDA) runs
the full LM + DiT pipeline, acquires the GPU through the orchestrator, and writes a
32-bit-float 48 kHz WAV. The poller mirrors `status.json` into the queue UI.

**C++ engine** — `main.cpp` calls `acecpp` in-process: HF-exact tokenizer → fp32 condition
encoder → DiT steps (per-step DCW) → VAE → −1 dBFS normalize → WAV. No Python at runtime.
It is parity-verified against the real pipeline (audio corr **1.000000**, rel 7.5e-6;
GPU vs CPU same-seed **0.999986**) and runs on the **GPU (CUDA EP) by default**, falling
back to CPU automatically when CUDA can't initialize. Its v1 is DiT-only: it conditions on lyric
*text*, requires non-empty lyrics, and refuses instrumentals (those route to PY). See
[AGENT_PROTOCOL.md](../AGENT_PROTOCOL.md) for the full command surface and parity notes.

## Cross-process protocols (all file-based)

| Channel | Location | Purpose |
|---|---|---|
| Agent inbox | `%APPDATA%\Mequavamp\agent\{incoming,outgoing,processed}` | External control/monitoring (drop JSON, get JSON). |
| ACE jobs | `%APPDATA%\Mequavamp\ace\` | Studio ↔ Python worker job queue + `status.json`. |
| GPU orchestrator | `%APPDATA%\gpu-orch\` | Cross-app GPU lock + per-app state ("cross talk"). |

The 400 ms poller in `main.cpp` services all three and folds the results into the UI.
Details: [AGENT_PROTOCOL.md](../AGENT_PROTOCOL.md) and [GPU_ORCHESTRATOR.md](GPU_ORCHESTRATOR.md).

## The ltx-strata bridge

A background probe thread watches ltx-strata (`GET /api/status` on `:8791`) every 5 s.
When it's up, each finished track in the studio grows an **LTX** button. Clicking it runs
`aceTakeSendToLtx`: the transport (`ltxDeliverAudio`) hands the audio to ltx-strata — the
file *path* when local, an *upload* when remote — then POSTs `/api/audio-import` to **stage**
the track in ltx-strata's UI (no auto-render). See [LTX_INTEGRATION.md](LTX_INTEGRATION.md).

## Hard-won notes

- **XAudio2 has no `SetPause`** — pause retains the buffer queue via `Stop()`; resume is
  `Start()` at a buffer boundary.
- **COM must be initialized** before `CreateMasteringVoice`.
- **Buffer events must be auto-reset** — manual-reset left stale signals and corrupted audio
  while timing stayed perfect.
- **The exe dies at load time without its runtime DLLs** (`libgcc_s_seh-1`, `libstdc++-6`,
  `libwinpthread-1`, `onnxruntime`) beside it — before a single log line or pixel. The
  release zip bundles them; a bare rebuild must copy them. See [BUILD.md](BUILD.md).
- **ICO files are BGR(A)** — wrong channel order paints the blood-dark icon blue-purple.
