# Build

MEQUAVAMP builds with **MSYS2 ucrt64 (MinGW-w64)** and links **ONNX Runtime** for the
internal C++ generation engine. The canonical build is `build.bat`; it produces a runnable
`mequavamp.exe` and drops the required runtime DLLs beside it.

## Prerequisites

| Need | Used for | Notes |
|---|---|---|
| **MSYS2 ucrt64** (`g++`, `windres`) | compiler + resource compiler | `C:\msys64\ucrt64\bin` must be on PATH |
| **ONNX Runtime C++ 1.32.0** | internal C++ engine | headers + `onnxruntime.dll` + CUDA provider DLLs; default location `J:\AceStep\ort\onnxruntime-win-x64-gpu_cuda12-1.32.0` |
| **Python venv (ACE-Step)** | the PY generation worker | e.g. `J:\AceStep\ACE-Step-1.5\.venv`; only needed for PY-engine generation |
| **CUDA** (optional) | PY worker on GPU | the C++ engine runs on CPU and needs none of this |

`g++` exits silently (code 1) unless `C:\msys64\ucrt64\bin` is on PATH — `build.bat`
prepends it for you.

## Quick build

```bat
build.bat
```

That runs `windres` (icon → `res/app_res.o`), compiles every translation unit including
`src/kernel/*.cpp`, links against ONNX Runtime, and copies `onnxruntime.dll` + the CUDA provider DLLs
next to the exe. The CUDA runtime (cuBLAS/cuDNN/cuFFT) is loaded at runtime from the
ACE-Step venv's `torch\lib` (ini `AceTorchLib`) — no system-wide CUDA install needed. Point it at a different ONNX Runtime by editing the `ORT=` line at the top.

## Manual build

```bash
export PATH="/c/msys64/ucrt64/bin:$PATH"
ORT=J:/AceStep/ort/onnxruntime-win-x64-gpu_cuda12-1.32.0
windres res/app.rc -O coff -o res/app_res.o
g++ -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode \
  -Iminimp3 -Isrc -I"$ORT/include" \
  src/main.cpp src/ace.cpp src/web.cpp src/dl.cpp src/acecpp.cpp src/dropviz.cpp \
  src/decoders.cpp src/engine.cpp src/tags.cpp src/eq.cpp src/art.cpp \
  src/kernel/chain.cpp src/kernel/ort_session.cpp src/kernel/tokenizer.cpp \
  res/app_res.o -o mequavamp.exe -mwindows \
  -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9 -lgdiplus -luuid \
  -lws2_32 -lwinhttp -ld3d11 -ldxgi -ld3dcompiler \
  -L"$ORT/lib" -lonnxruntime
```

> The checked-in `Makefile` is a legacy simplification (it predates the ONNX kernel and
> omits `src/kernel/*.cpp`). Use `build.bat` or the command above for a full build.

## Runtime DLLs — read this before shipping a build

The loader resolves these **beside the exe** at startup. If any is missing, Windows kills
the process *before `wWinMain` runs* — no window, no log line, no crash dump. Keep these
four next to `mequavamp.exe`:

| DLL | From |
|---|---|
| `libgcc_s_seh-1.dll` | `C:\msys64\ucrt64\bin` |
| `libstdc++-6.dll` | `C:\msys64\ucrt64\bin` |
| `libwinpthread-1.dll` | `C:\msys64\ucrt64\bin` |
| `onnxruntime.dll`, `onnxruntime_providers_cuda.dll`, `onnxruntime_providers_shared.dll` | `%ORT%\lib` (`build.bat` copies them) |

The three MinGW runtime DLLs are **not** copied by `build.bat` — copy them yourself (or
link statically). The **release zip bundles all four**, which is why a release-extracted
copy runs with nothing else installed.

## First-run model setup

The internal engine and the PY worker need ACE-Step models. On first run with an empty
model folder, the studio's **MODEL SETUP** overlay appears: pick a folder, then download

- **fast set** (~27 GB): turbo 2B DiT + LM 1.7B + VAE + text encoder, or
- **quality set** (~46 GB): adds the XL 4B DiT.

Downloads are resumable, skip completed files, and pull from ModelScope first (no auth),
HuggingFace fallback, then a built-in manifest. Models live wherever you point them
(ini `AceModels`; default `J:\AceStep\models`), outputs in `AceOut`
(default `J:\AceStep\outputs`). You can also point at an existing folder or download a
single component from the studio.

## Configuration

Settings live in `%APPDATA%\Mequavamp\mequavamp.ini` (needs the `[Main]` header). Keys are
documented in [FEATURES.md](FEATURES.md#configuration). Generated audio is
32-bit-float 48 kHz WAV, which the player decodes natively.

## Tests

Headless harnesses compile against `src/` (console, no UI):

```bash
g++ -std=gnu++17 -O2 -DUNICODE -D_UNICODE -Iminimp3 -Isrc -I"$ORT/include" \
  test_engine.cpp src/engine.cpp src/eq.cpp src/decoders.cpp src/tags.cpp \
  res/app_res.o -o test_engine.exe -lgdiplus -lxaudio2_9 -lonnxruntime -L"$ORT/lib" ...
```

`test_decoder.cpp` (codec exactness + seek) and `test_engine.cpp` (EQ math, pause-rate,
gapless swap timing, seek, stop) are the core regression checks. `tools/make_demo.py`
synthesizes a demo track; `tools/make_icon.py` regenerates the fang icon.

## Release packaging

A release is a single zip — `MEQUAVAMP-vX.Y.Z-win64.zip` — containing `mequavamp.exe` plus
the four runtime DLLs above. Extract-and-run; no installer, no system changes.
