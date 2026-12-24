# MEQUAVAMP 🧛

A vampire's jukebox. Winamp-shaped, blood-dark, zero mercy for silence.

C++17 / Win32 / GDI / XAudio2 / [minimp3](https://github.com/lieff/minimp3). One
284 KB exe, no runtime dependencies, no installer.

![window](docs/skin.png)

## What it is

The classic three-window layout — skinned main bar, playlist editor, spectrum
visualizer — plus the things Winamp never had:

- **Gapless playback.** The next track is pre-decoded while the current one
  plays; the transition swaps voices with no teardown gap (measured < 150 ms,
  typically ~30 ms). Winamp had audible gaps between tracks. This doesn't.
- **10-band equalizer** (60 Hz … 16 kHz, ±12 dB, RBJ biquads, soft-clip
  protection) applied in the decode path — the visualizer shows the EQ'd
  signal, exactly what the speakers get.
- **Click-free everything.** Master-volume fades on load/stop/pause/resume;
  pause stops the voice at a *buffer boundary* so resume is sample-exact
  (no rewind stutter, no pops).
- **Embedded album art** — ID3v2 APIC/PIC cover decoding (GDI+), shown in
  its own skinned window. Winamp never had this natively.
- MP3 **and** WAV, ID3v1/v2 tags, drag & drop, global hotkeys, taskbar
  caption with the current track, rotating debug log.

Built to survive real use: **single-instance** (a second launch focuses the
running one instead of doubling the audio), unplayable files are **skipped
automatically** (loop-guarded), multichannel WAVs are **downmixed** rather
than rejected, and a **system-tray** icon keeps it reachable when minimized.

## Windows

| Window | What's in it |
|---|---|
| **MEQUAVAMP** (275×110) | title strip with EQ/PL/VZ buttons, scrolling track title, transport, shuffle/repeat glyphs, LED time panel, seek bar with hover time preview, volume with speaker icon, codec readout, fangs + wordmark + state LED |
| **Playlist** | index / title / duration columns, now-playing marker, hover rows, drag-to-reorder, ADD/DIR/DEL/CLR/SAVE/LOAD bar, wheel + scrollbar + keyboard nav |
| **Visualizer** | 52-band log-spaced FFT spectrum (1024-pt, Hann), peak caps, glow, and a standby wave when nothing's playing so it never looks dead |
| **Equalizer** | 10 sliders (drag, double-click to zero a band), ON/OFF LED, RESET, persisted |
| **Album Art** | current track's embedded cover, scale-to-fit; fang placeholder when there's none |

## Controls

- **Space** play/pause · **Z/X** prev/next · **S** stop · **↑/↓** volume · **←/→** seek 5 s
- **Ctrl+Alt+←/→/P/S** the same, globally (toggle via right-click menu)
- Drag files onto either window · double-click a playlist row to play
- **ART / EQ / PL / VZ** title buttons toggle the extra windows
- Right-click anything for the menu

## Build

Needs MSYS2 ucrt64 (`g++`, `windres`):

```bat
build.bat
```

or:

```bash
export PATH="/c/msys64/ucrt64/bin:$PATH"
make
```

`g++` exits silently (code 1) unless `/c/msys64/ucrt64/bin` is on PATH — that
bit me once, it's in the skill now.

Test media is generated, not shipped: `tools/make_icon.py` (the fang icon) and
`tools/make_demo.py` (a 19 s synthesized Am-F-C-G demo with kick/snare/hats/
bass/pad/melody). MP3 encoding used ffmpeg; WAV plays natively.

Headless verification harnesses (compile against `src/`, console):
`test_decoder.cpp` (codec exactness + seek), `test_engine.cpp` (EQ math,
pause-rate, gapless swap timing, seek, stop — all passing).

## Data

`%APPDATA%\Mequavamp\`: `mequavamp.ini` (settings, needs the `[Main]` header),
`playlist.mqp` (UTF-8 paths), `mequavamp.log` (rotating at 256 KB).

## Architecture

```
main.cpp    Win32 UI: 4 skinned windows, GDI painting, DnD, hotkeys, INI
engine.cpp  XAudio2: 8-buffer producer pool, boundary pause, fades,
            gapless prep thread, absolute position tracking
decoders    minimp3 (MP3, frame-carry, byte-estimate seek + correction),
            native RIFF/WAV (8/16/24/32-bit PCM + float32)
eq.cpp      10-band RBJ biquads, direct-form I, soft-clip
tags.cpp    ID3v1 + ID3v2 (incl. unsync + APIC/PIC cover art), UTF-8/ANSI
art.cpp     GDI+ cover-art decode (memory stream) + scale-to-fit draw
fft.h       iterative radix-2, precomputed tables
```

Audio path: decoder → **EQ** → visualizer tap → XAudio2 float32 stereo
source voice → mastering voice (fades live here) → device.

## Notes (hard-won)

- **XAudio2 has no `SetPause`.** Pause is `Stop()` — which *retains* the
  buffer queue — plus `Start()`, gated at a buffer boundary so resume is
  sample-exact. Verified at 1.000× real-time.
- **COM must be initialized** before `CreateMasteringVoice` (it activates the
  endpoint enumerator internally).
- **Buffer events must be auto-reset.** Manual-reset left stale signals and
  the producer overwrote live buffers — timing stayed perfect while audio
  corrupted. Only `fastReturns` instrumentation caught it.
- **GDI:** `SetBkMode(TRANSPARENT)` before any `DrawText`; `Arc()` takes
  endpoint *points*, not angles (use a polyline); `Ellipse` uses the selected
  pen/brush; `PtInRect` takes `POINT` by value.
- **ICO files are BGR(A).** Getting the channel order wrong paints your
  blood-dark icon blue-purple.
