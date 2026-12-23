# MEQUAVAMP 🧛

A Winamp-shaped music player with a vampire's appetite. Pure Win32 + GDI +
XAudio2 + [minimp3](https://github.com/lieff/minimp3) — no frameworks, no
runtime dependencies, one ~250 KB exe.

## Features

- **MP3 & WAV playback** — streaming decode (producer thread → 8-buffer pool →
  XAudio2 float32 source voice), sample-accurate position tracking
- **Classic transport** — prev / play / pause / stop / next, draggable seek bar,
  volume bar, LED time readout
- **Shuffle (SH) & Repeat (RP: off → all → one)** toggles
- **Playlist window** — add files/folders, drag & drop, double-click to play,
  keyboard navigation (arrows / Enter / Delete / Home / End / PgUp / PgDn),
  auto-saved to `%APPDATA%\Mequavamp\playlist.mqp`
- **Spectrum visualizer** — 1024-point FFT, 52 log-spaced bars with peak caps
  and auto-gain, separate window (VZ button)
- **ID3 tags** — ID3v1 + ID3v2.2/2.3/2.4 (title/artist/album), track display
  shows `Artist - Title`, scrolling marquee for long titles
- **Seeking** — byte-estimate + decode-discard correction (MP3), exact (WAV)
- **Hotkeys** (player focused): `Space` play/pause · `Z`/`X` prev/next ·
  `S` stop · `↑`/`↓` volume · `←`/`→` seek ∓5 s
- **Right-click menus** on both windows; drop MP3/WAV files onto either window
- **Remembers everything** — window positions, volume, shuffle/repeat,
  playlist visibility (`%APPDATA%\Mequavamp\mequavamp.ini`)
- Skinned title bar: drag anywhere on the top strip, double-click to minimize

## Build

Requires MSYS2 ucrt64 (MinGW-w64 GCC, C++17):

```bat
build.bat        :: or: make
```

Output: `mequavamp.exe` (links only system DLLs: gdi32, user32, comdlg32,
shell32, ole32, xaudio2_9).

## Run

```bat
mequavamp.exe
```

First run: click `ADD` (or drop files) to fill the playlist, then hit play.
Two test tones (`testtone.mp3`, `testtone.wav`) ship in the repo folder for a
quick sound check.

## Layout

```
src/common.h    theme, string/IO helpers, brush cache
src/fft.h       iterative radix-2 FFT (visualizer)
src/tags.h/cpp  ID3v1/v2 tag reading
src/decoders.h/cpp  MP3 (minimp3) + WAV decoders, streaming, seeking
src/engine.h/cpp    XAudio2 engine: producer thread, buffer pool, voice cb
src/main.cpp    all three windows, playlist logic, persistence, menus
minimp3/        vendored public-domain MP3 decoder
test_decoder.cpp / test_mp3raw.cpp  headless decoder verification harnesses
```

## Notes (hard-won)

- **XAudio2 has no `SetPause`.** Pause is implemented as `Stop()` — which
  *retains* the buffer queue — plus `Start()` to resume rendering exactly
  where it stopped (verified empirically; the producer thread self-gates
  because rendering halts → no `OnBufferEnd` → it stays blocked on its
  buffer event).
- **COM must be initialized** before `CreateMasteringVoice` (it activates the
  endpoint enumerator internally); `XAudio2Create` alone does not need it.
  `engine.cpp` does `CoInitializeEx(MTA)` in `init()` and on the producer
  thread.
- **Buffer events are auto-reset.** Manual-reset events left stale signals:
  the producer would run a pool cycle ahead and overwrite buffers XAudio2 was
  still rendering (inaudible in timing tests — position stayed perfect — but
  corrupted audio content). Auto-reset makes each wait consume its signal.
- MP3 seeking decodes a small correction window after the byte estimate —
  near-instant for CBR, bounded for VBR. Position is reported absolutely
  (`landedSec()` + rendered frames), so the time readout survives seeks.
- GDI: set `SetBkMode(TRANSPARENT)` *before* any `DrawText` on a fresh memory
  DC, or glyphs get painted on opaque white boxes.
