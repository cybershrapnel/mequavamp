// MEQUAVAMP - shader visualizer ("MEGADROP"): our own newer-and-better
// MilkDrop/Geiss. D3D11 pixel shaders compiled at runtime, per-pixel effects,
// feedback trails, audio-reactive (waveform + spectrum + bass/mid/treble +
// beat), preset system, borderless fullscreen, WARP software fallback.
// No MilkDrop code or presets — built from scratch for MEQUAVAMP.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include <cstddef>

namespace dropviz {

struct Status {
    bool available = false;
    std::string backend;        // "d3d11-hardware" | "d3d11-warp" | "none"
    unsigned long long frames = 0;
    double fps = 0.0;
    int preset = 0;
    int presetCount = 0;
    bool fullscreen = false;
    std::string error;
};

// Create the device, swap chain (attached to hwnd), render targets and
// compile all shaders. Tries hardware first, then WARP (software). Returns
// false with *err on total failure — the window then shows a GDI fallback.
bool init(HWND hwnd, std::string* err);
void shutdown();
bool available();
Status status();

// Per-frame render. samples: mono float audio (may be empty when stopped);
// rate: sample rate; colA/B/C: theme accent colors (0xFFRRGGBB) so the
// visualizer follows the active skin. dt is computed internally.
void renderFrame(HWND hwnd, const float* samples, size_t n, int rate,
                 unsigned int colA, unsigned int colB, unsigned int colC);

// Preset control (cycles the 8 built-in presets across 6 effect families).
void nextPreset();
void prevPreset();
void setPreset(int i);
int presetCount();
const wchar_t* presetName(int i);

// Borderless fullscreen on the monitor under the window (or primary).
bool toggleFullscreen();
bool isFullscreen();

// Window-mode resize (main.cpp calls after WM_SIZE / SetWindowPos).
void resizeBuffers(UINT w, UINT h);

}  // namespace dropviz
