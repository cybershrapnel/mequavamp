# ACE-Step Music Generation

MEQUAVAMP embeds [ACE-Step 1.5](https://github.com/ACE-Music/ACE-Step-1.5) text-to-music
generation. The studio drives it through **two interchangeable engines**; the UI and the
agent/web commands don't care which one runs.

## The two engines

### PY worker — full pipeline, GPU

A hidden Python worker (`ace/worker.py`, spawned from the ACE-Step venv) runs the complete
ACE-Step pipeline — language model + DiT + VAE — on CUDA. `src/ace.cpp` bridges it with a
file-based job queue: the studio writes a job, the worker processes it and writes a
32-bit-float 48 kHz WAV, and a poller mirrors `status.json` into the queue UI. This is the
reference path and the only one that handles **instrumentals** and **lyric-free**
generation end to end (its LM does the heavy lifting).

### Internal C++ engine — ONNX Runtime, GPU or CPU

`src/acecpp.cpp` runs generation **in-process** (no Python at runtime) via ONNX Runtime:
HF-exact tokenizer → fp32 condition encoder → DiT steps with per-step DCW → VAE →
−1 dBFS normalize → WAV. It runs on the **GPU (CUDA EP) by default**; if CUDA can't initialize (missing provider,
driver, or OOM on a busy card) the whole session cycle falls back to **CPU** with the
reason recorded (agent `cppgpu`, SETUP status line). It is **parity-verified** against
the real pipeline (seed 42, turbo 2B, 10 s): **audio corr 1.000000, rel 7.5e-6**, all
8 DiT steps matching ~1e-6; GPU vs CPU on the same seed measures **corr 0.999986**
(cuBLAS/cuDNN reduction order + TF32-level noise). The device toggles in SETUP
(**COMPUTE: GPU/CPU**; ini `AceCppGpu`, default 1 = GPU) and the CUDA runtime DLLs
(cuBLAS/cuDNN/cuFFT) are picked up from the ACE-Step venv's `torch\lib` (ini
`AceTorchLib`) — no system-wide CUDA install needed.

Its **v1 is DiT-only**: it conditions on lyric *text*, so it requires non-empty `lyrics`
and **refuses instrumentals** (those route to the PY engine). It also enforces the DiT's
conditioning rule **tokens ≤ T/2** (T = duration × 25) up front, with an actionable error
("need ≥ X s of audio … raise DUR or shorten lyrics") instead of an ORT crash. LM glue for
the kernel is the planned phase B.

Parity requirements (all implemented): real conditioning templates run through the
embedding table only; **fp32 condition encoder required** (int8 shifts `enc_h` ~2.5% →
~26% velocity error → degraded audio); per-step orthonormal Haar DCW; peak normalization
to −1 dBFS; and a two-pass tokenizer that splits special tokens (`<|endoftext|>`) *before*
pre-tokenization — the fix for the historical "garbled audio" bug.

## Models

| Set | Size | Components |
|---|---|---|
| **fast** | ~27 GB | turbo 2B DiT + LM 1.7B + VAE + text encoder |
| **quality** | ~46 GB | fast set + XL 4B DiT |

First run with an empty model folder pops the **MODEL SETUP** overlay: choose a folder,
then download. Downloads are **resumable**, skip completed files, and pull from
**ModelScope** first (no auth) → **HuggingFace** fallback → a built-in manifest. Models
live in `AceModels` (default `J:\AceStep\models`), outputs in `AceOut`
(default `J:\AceStep\outputs`). You can point at an existing folder or fetch a single
component from the studio.

## Generation parameters

| Param | Meaning |
|---|---|
| `caption` | the prompt / style description |
| `lyrics` | lyrics (or empty for instrumental on PY) |
| `title` | names the output file; `_N` dedup, never overwrites |
| `instrumental` | forces the `[Instrumental]` lyrics marker (the real ACE-Step mechanism) |
| `tier` | `fast` = 2B turbo, `quality` = 4B XL turbo |
| `dit` / `lm` | explicit model overrides |
| `duration` | seconds (internal engine clamps 10–600; T = duration × 25) |
| `bpm`, `keyscale`, `vocal_language` | musical conditioning |
| `seed` | −1 = random |
| `steps`, `guidance`, `shift`, `thinking` | sampler controls |
| `batch` | 1–8 takes |
| `format` | `wav` (default; 32-bit float 48 kHz) |
| `offload`, `quant` | memory / precision knobs |
| `task_type=cover` + `src_audio` | remix: use a file as the base latent |

## Remix / base-latent

Set `task_type=cover` and point `src_audio`/`reference_audio` at an existing track: ACE-Step
uses it as the **base latent** and skips the LM, so the new generation builds on the source.
The studio exposes this as **SNG / "reuse song"** on any finished take, with cover strength
and repaint-range controls.

## Dynamic durations & the T/2 guard

Duration maps to a latent length **T = duration × 25** with a guarded **minimum T = 250**
(10 s) — shorter clips crash the DiT's cross-attention. The packed condition tokens must
satisfy **L ≤ T/2** or `/decoder/layers.0/cross_attn` fails; the C++ engine rejects an
over-long lyrics+prompt up front with an actionable message instead of crashing.

## Queue & memory policy

- **Live queue:** per-job state (`queued` / `generating` with live % / `done` / `failed`),
  progress, and per-take reuse buttons.
- **RAM CACHE** (`AceRamCache`): keep/warm models in system RAM — internal engine keeps ORT
  sessions resident (~10 GB; warm reload ~0 s vs ~13 s cold); PY worker warms the OS page
  cache.
- **FREE IDLE** (`AceFreeIdle`): when the queue drains, release model memory so the GPU/RAM
  belongs to other apps; the next generation reloads (instant with RAM CACHE on).
- **Orchestrator** (`AceOrch`): publish queue/VRAM state and yield to a live GPU peer —
  see [GPU_ORCHESTRATOR.md](GPU_ORCHESTRATOR.md). The PY worker acquires/refreshes/releases
  the GPU lock around each job — and so does the internal C++ engine now (its CUDA EP
  runs are lock-aware; CPU-fallback runs never contend and skip the lock).

## Output

Generated files land in the outputs dir as **32-bit-float 48 kHz WAV** — which the player
decodes natively (and the web deck transcodes to PCM16 for browsers). Titles are deduped so
a regenerated track never overwrites an earlier one.

## Driving it externally

The whole surface is reachable without the GUI through the agent protocol / web API:

```json
{"cmd":"gen","caption":"gothic vampire waltz, pipe organ and strings","tier":"fast","instrumental":true,"duration":30}
{"cmd":"genstatus"}
{"cmd":"genadd","id":"job20261225-003743-1"}
{"cmd":"aimode","engine":"internal"}
```

See [AGENT_PROTOCOL.md](../AGENT_PROTOCOL.md) for the full command reference.
