// MEQUAVAMP - MEGADROP: shader visualizer engine (D3D11 + runtime HLSL).
// See dropviz.h. Everything here runs on the UI thread (timer-driven).
#include "dropviz.h"
#include "fft.h"
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <cmath>
#include <cstring>
#include <algorithm>

using Microsoft::WRL::ComPtr;

#ifndef D3D11_SDK_VERSION
#define D3D11_SDK_VERSION 7
#endif

namespace dropviz {
namespace {

// ---------------------------------------------------------------------------
// HLSL sources
// ---------------------------------------------------------------------------
const char* kVS = R"HL(
struct VSOut { float4 pos : SV_Position; };
VSOut main(uint id : SV_VertexID) {
    float2 uv = float2(float((id << 1) & 2), float(id & 2));
    VSOut o;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
)HL";

const char* kPrelude = R"HL(
Texture2D uWave   : register(t0);
Texture2D uSpec   : register(t1);
Texture2D uPrev   : register(t2);
Texture2D uOsdTex : register(t3);
SamplerState uSamp : register(s0);
cbuffer Frame : register(b0) {
    float4 uTime;   // x=time, y=beat, z=bass, w=treble
    float4 uAudio;  // x=mid, y=energy, z=zoomPulse, w=spare
    float4 uColA;   // accent (rgb, 0..1)
    float4 uColB;   // accent bright
    float4 uColC;   // ember
    float4 uRes;    // x=width, y=height
    float4 uP1;     // speed, warp, symmetry, ribbons
    float4 uP2;     // density, zoomAmt, sparkle, spare
    float4 uOsd;    // x=alpha, y=frac, z=spare, w=spare
};
static const float PI = 3.14159265358979323846;
float hash21(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), f.x),
                lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), f.x), f.y);
}
float fbm(float2 p) {
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) { v += a * vnoise(p); p *= 2.03; a *= 0.5; }
    return v;
}
float2 P(float2 frag) { return (frag - 0.5 * uRes.xy) / uRes.y; }
float specAt(float u) { return uSpec.SampleLevel(uSamp, float2(clamp(u, 0.0, 1.0), 0.5), 0).r; }
float waveAt(float u) { return uWave.SampleLevel(uSamp, float2(clamp(u, 0.0, 1.0), 0.5), 0).r; }
float3 feedback(float2 frag, float2 offPx, float zoom, float rot) {
    float2 uv = frag / uRes.xy;
    float2 c = uv - 0.5;
    float cr = cos(rot), sr = sin(rot);
    c = float2(c.x * cr - c.y * sr, c.x * sr + c.y * cr) * zoom + 0.5 + offPx / uRes.xy;
    return uPrev.SampleLevel(uSamp, saturate(c), 0).rgb;
}
)HL";

const char* kOsdTail = R"HL(
    if (frag.y < uRes.y * uOsd.y && uOsd.x > 0.001) {
        float2 ouv = float2(frag.x / uRes.x, frag.y / max(uRes.y * uOsd.y, 1.0));
        float4 o = uOsdTex.Sample(uSamp, ouv);
        col = lerp(col, o.rgb, o.a * uOsd.x);
    }
    return float4(col, 1.0);
}
)HL";

// effect bodies: assign to `col` (declared by makePS) — never redeclare it
const char* kBody0 = R"HL(
    float t = uTime.x * uP1.x;
    float2 q = p * (2.0 + uP1.y);
    float w1 = fbm(q + float2(t * 0.30, -t * 0.21));
    float w2 = fbm(q * 1.7 - float2(t * 0.17, t * 0.26));
    q += float2(w1, w2) * (0.9 + uTime.z * 1.1);
    float v = fbm(q * 1.4 + float2(t * 0.45, -t * 0.30));
    v = v * 0.55 + 0.45 * sin(v * 6.2 + t * 1.3);
    col = lerp(uColA.rgb * 0.55, uColB.rgb, smoothstep(-0.25, 0.65, v));
    col += uColC.rgb * pow(max(v, 0.0), 3.0) * (0.55 + uTime.y * 0.9);
    float3 prev = feedback(frag, float2(0.0, -0.6), 0.985 - uAudio.z * 0.01, 0.0015 * uP1.x);
    col = lerp(col, max(col, prev * 0.86), 0.72);
)HL";

const char* kBody1 = R"HL(
    float n = max(uP1.z, 2.0);
    float t = uTime.x * 0.12 * uP1.x;
    float r = length(p);
    float a = atan2(p.y, p.x) + t;
    float seg = PI * 2.0 / n;
    float af = fmod(a, seg);
    float am = abs(af - seg * 0.5) * 2.0 / seg;
    float sv = specAt(am);
    float base = 0.16 + uTime.z * 0.10;
    float bar = base + sv * 0.62;
    col = float3(0.02, 0.005, 0.01);
    float edge = smoothstep(bar + 0.02, bar - 0.01, r);
    float glow = exp(-abs(r - bar) * 34.0) * (0.5 + sv);
    col = lerp(col, uColA.rgb * 0.85, edge * 0.8);
    col += uColB.rgb * glow * 0.9;
    col += uColC.rgb * smoothstep(bar, bar * 0.4, r) * 0.25;
    float ringR = (1.0 - uTime.y) * 0.9 + 0.1;
    col += uColB.rgb * exp(-abs(r - ringR) * 60.0) * uTime.y * 0.8;
    col += uColC.rgb * exp(-r * 9.0) * (0.5 + uAudio.y);
    float3 prev = feedback(frag, float2(0, 0), 0.90, 0.004 * uP1.x);
    col = max(col, prev * 0.55);
)HL";

const char* kBody2 = R"HL(
    float t = uTime.x * uP1.x;
    float nb = max(uP1.w, 1.0);
    col = float3(0.015, 0.004, 0.008);
    float amp = 0.30 + uTime.z * 0.34 + uAudio.y * 0.15;
    for (int k = 0; k < 3; k++) {
        if (float(k) >= nb) break;
        float fk = float(k);
        float u = frag.x / uRes.x + t * (0.10 + 0.05 * fk) + fk * 0.37;
        float w = waveAt(u) * amp;
        float yc = (0.5 + w * 0.5 - fk * 0.16 + 0.16) * uRes.y;
        float d = abs(frag.y - yc);
        float3 rc = k == 0 ? uColB.rgb : (k == 1 ? uColA.rgb : uColC.rgb);
        col += rc * exp(-d * d * 0.0035) * (0.75 + 0.25 * sin(t * 2.0 + fk));
        col += rc * exp(-d * d * 0.0004) * 0.22;
    }
    float3 prev = feedback(frag, float2(-1.2, 0), 0.995, 0.0);
    col = lerp(col, max(col, prev * 0.88), 0.5);
)HL";

const char* kBody3 = R"HL(
    float n = max(uP1.z, 2.0);
    float t = uTime.x * 0.25 * uP1.x;
    float r = length(p);
    float a = atan2(p.y, p.x) + t;
    float seg = PI * 2.0 / n;
    float af = fmod(a, seg);
    float am = abs(af - seg * 0.5);
    float2 pk = float2(cos(am), sin(am)) * r;
    float3 prev = feedback(frag, float2(0, 0), 0.965 - uAudio.z * 0.02, 0.010 + uTime.w * 0.02);
    col = prev * lerp(uColA.rgb, uColB.rgb, 0.5 + 0.5 * sin(t * 0.7));
    float sp = hash21(floor(pk * 90.0) + floor(uTime.x * 9.0));
    col += uColC.rgb * step(0.995 - uTime.w * 0.05, sp) * (0.6 + uTime.w);
    col += uColA.rgb * exp(-r * 5.0) * (0.25 + uAudio.y * 0.5);
    col *= smoothstep(1.2, 0.25, r);
)HL";

const char* kBody4 = R"HL(
    float t = uTime.x * uP1.x;
    float r = length(p) + 1e-4;
    float a = atan2(p.y, p.x);
    r *= 1.0 - uTime.y * 0.10;
    float flow = 0.28 / r + t * 0.9;
    float walls = fbm(float2(a * 2.4, flow * 3.2));
    float lines = smoothstep(0.55, 0.95, fbm(float2(floor(a * 24.0) * 0.37, flow * 5.0)));
    float sv = specAt(frac(a / (PI * 2.0) * 3.0 + t * 0.05));
    col = lerp(uColA.rgb * 0.35, uColC.rgb, walls * 0.8);
    col += uColB.rgb * lines * (0.35 + sv * 0.8);
    col *= smoothstep(0.02, 0.30, r);
    col += uColC.rgb * exp(-r * 3.2) * (0.30 + uAudio.y * 0.7 + uTime.y * 0.5);
    float3 prev = feedback(frag, float2(0, -1.6 * uP1.x), 0.992, 0.0);
    col = lerp(col, max(col, prev * 0.80), 0.55);
)HL";

const char* kBody5 = R"HL(
    float t = uTime.x * uP1.x;
    float dens = max(uP2.x, 0.4) * 7.0;
    col = float3(0.012, 0.004, 0.008);
    float2 gp = p * dens + float2(0.0, -t * 0.55);
    float2 cell = floor(gp);
    float2 cf = frac(gp);
    for (int oy = -1; oy <= 1; oy++) {
        for (int ox = -1; ox <= 1; ox++) {
            float2 c2 = cell + float2(ox, oy);
            float h1 = hash21(c2), h2 = hash21(c2 + 17.3), h3 = hash21(c2 + 41.7);
            float2 pp = float2(h1, frac(h2 + t * (0.25 + h3 * 0.9)));
            float2 d = cf - float2(ox, oy) - pp;
            float dd = dot(d, d);
            float sz = 0.0016 + h3 * 0.0045 * (1.0 + uTime.z * 1.6);
            float g = sz / (dd + sz * 0.35);
            float3 rc = h1 < 0.4 ? uColA.rgb : (h1 < 0.75 ? uColB.rgb : uColC.rgb);
            col += rc * g * (0.30 + h2 * 0.5) * (0.7 + uTime.y * 0.8);
        }
    }
    float3 prev = feedback(frag, float2(0, -0.9), 0.988, 0.0);
    col = max(col, prev * 0.84);
)HL";

std::string makePS(const char* body) {
    return std::string(kPrelude) +
           "\nfloat4 mainPS(float4 pos : SV_Position) : SV_Target {\n"
           "    float2 frag = pos.xy;\n"
           "    float2 p = P(frag);\n"
           "    float3 col = float3(0.0, 0.0, 0.0);\n"
           + body + "\n" + kOsdTail;
}
std::string makeBlitPS() {
    return std::string(kPrelude) +
           "\nfloat4 mainPS(float4 pos : SV_Position) : SV_Target {\n"
           "    float2 frag = pos.xy;\n"
           "    return float4(uPrev.Sample(uSamp, frag / uRes.xy).rgb, 1.0);\n}";
}

// ---------------------------------------------------------------------------
// presets
// ---------------------------------------------------------------------------
struct Preset {
    const wchar_t* name;
    int effect;             // 0..5
    float p1[4];            // speed, warp, symmetry, ribbons
    float p2[4];            // density, zoomAmt, sparkle, spare
};
const Preset kPresets[] = {
    { L"BLOOD PLASMA",      0, { 1.00f, 1.0f, 0, 0 }, { 0, 0, 0, 0 } },
    { L"DEEP EMBER",        0, { 0.45f, 1.7f, 0, 0 }, { 0, 0, 0, 0 } },
    { L"SPECTRUM RINGS",    1, { 1.00f, 0, 6,  0 }, { 0, 0, 0, 0 } },
    { L"RING STORM",        1, { 1.40f, 0, 12, 0 }, { 0, 0, 0, 0 } },
    { L"WAVE RIBBONS",      2, { 1.00f, 0, 0,  3 }, { 0, 0, 0, 0 } },
    { L"VOID KALEIDOSCOPE", 3, { 0.60f, 0, 8,  0 }, { 0, 0, 0, 0 } },
    { L"EMBER TUNNEL",      4, { 1.20f, 0, 0,  0 }, { 0, 0, 0, 0 } },
    { L"PARTICLE FIELD",    5, { 1.00f, 0, 0,  0 }, { 1.2f, 0, 0, 0 } },
};
const int kPresetCount = (int)(sizeof(kPresets) / sizeof(kPresets[0]));

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
struct Gfx {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11Texture2D> rt[2];
    ComPtr<ID3D11RenderTargetView> rtv[2];
    ComPtr<ID3D11ShaderResourceView> rtSrv[2];  // feedback SRVs for uPrev
    ComPtr<ID3D11Texture2D> waveTex, specTex, osdTex;
    ComPtr<ID3D11ShaderResourceView> waveSrv, specSrv, osdSrv;
    ComPtr<ID3D11SamplerState> samp;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps[6];
    ComPtr<ID3D11PixelShader> psBlit;
    ComPtr<ID3D11Buffer> ub;
    UINT w = 0, h = 0;
    int src = 0;
    bool ok = false;
    std::string backend, error;
    void reset() {
        psBlit.Reset();
        for (int i = 0; i < 6; i++) ps[i].Reset();
        vs.Reset(); ub.Reset(); samp.Reset();
        osdSrv.Reset(); osdTex.Reset();
        specSrv.Reset(); specTex.Reset();
        waveSrv.Reset(); waveTex.Reset();
        for (int i = 0; i < 2; i++) { rtv[i].Reset(); rtSrv[i].Reset(); rt[i].Reset(); }
        swap.Reset(); ctx.Reset(); device.Reset();
        ok = false; w = h = 0; src = 0;
    }
};
Gfx g_gfx;
HWND g_hwnd = nullptr;

struct AudioState {
    std::vector<float> wave;   // kWaveN
    std::vector<float> spec;   // kSpecN
    std::vector<double> re, im;
    bool fftReady = false;
    double bassAvg = 0.0;
    double beat = 0.0;
    double lastBeatT = 0.0;
    double peakWave = 0.25, peakSpec = 0.25;
    double peakBass = 0.2, peakMid = 0.2, peakTre = 0.2;
    double bassN = 0, midN = 0, treN = 0, energy = 0;
    FFT1 fft;
};
AudioState g_a;

struct OsdState {
    UINT osdH = 0;
    std::wstring text;
    unsigned int colKey = 0;
    bool dirty = true;
    DWORD dirtyUntil = 0;
    HFONT font = nullptr;
};
OsdState g_osd;

int g_preset = 0;
bool g_fullscreen = false;
RECT g_savedWin = {};
unsigned long long g_frames = 0;
double g_fps = 0.0;
LARGE_INTEGER g_qpcFreq = {};
LARGE_INTEGER g_lastT = {};
double g_time = 0.0;
int g_rate = 48000;

const UINT kWaveN = 512, kSpecN = 256;

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
ComPtr<ID3D10Blob> compile(const std::string& src, const char* target, const char* entry, std::string* err) {
    ComPtr<ID3D10Blob> blob, errBlob;
    HRESULT hr = D3DCompile(src.c_str(), src.size(), nullptr, nullptr, nullptr,
                            entry, target, 0, 0, blob.GetAddressOf(), errBlob.GetAddressOf());
    if (FAILED(hr)) {
        if (err && errBlob) *err = std::string((char*)errBlob->GetBufferPointer(), errBlob->GetBufferSize());
        return nullptr;
    }
    return blob;
}

bool makeRT(UINT w, UINT h, ComPtr<ID3D11Texture2D>* tex, ComPtr<ID3D11RenderTargetView>* rtv,
            ComPtr<ID3D11ShaderResourceView>* srv) {
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_gfx.device->CreateTexture2D(&td, nullptr, tex->GetAddressOf()))) return false;
    if (FAILED(g_gfx.device->CreateRenderTargetView(tex->Get(), nullptr, rtv->GetAddressOf()))) return false;
    float clear[4] = { 0, 0, 0, 0 };
    g_gfx.ctx->ClearRenderTargetView(rtv->Get(), clear);
    if (srv && FAILED(g_gfx.device->CreateShaderResourceView(tex->Get(), nullptr, srv->GetAddressOf()))) return false;
    return true;
}

// ---------------------------------------------------------------------------
// audio analysis
// ---------------------------------------------------------------------------
void analyzeAudio(const float* samples, size_t n) {
    if (n == 0) {
        for (auto& v : g_a.wave) v *= 0.88f;
        for (auto& v : g_a.spec) v *= 0.90f;
        g_a.beat *= 0.90;
        g_a.bassN *= 0.9; g_a.midN *= 0.9; g_a.treN *= 0.9;
        return;
    }
    if (g_a.wave.size() != kWaveN) {
        g_a.wave.assign(kWaveN, 0.0f);
        g_a.spec.assign(kSpecN, 0.0f);
        g_a.re.assign(kWaveN, 0.0);
        g_a.im.assign(kWaveN, 0.0);
        g_a.fft.init((int)kWaveN);
        g_a.fftReady = true;
    }
    size_t per = n / kWaveN;
    if (per < 1) per = 1;
    double pk = 0.0, rms = 0.0;
    for (UINT i = 0; i < kWaveN; i++) {
        size_t b = (size_t)i * per;
        if (b >= n) b = n - 1;
        size_t e = b + per; if (e > n) e = n;
        double acc = 0;
        for (size_t j = b; j < e; j++) acc += samples[j];
        float v = (float)(acc / (double)(e - b));
        g_a.wave[i] = v;
        double a = std::fabs((double)v);
        if (a > pk) pk = a;
        rms += (double)v * v;
    }
    rms = std::sqrt(rms / kWaveN);
    g_a.energy = g_a.energy * 0.85 + rms * 0.15;
    g_a.peakWave = std::max(g_a.peakWave * 0.995, pk);
    if (g_a.peakWave < 0.05) g_a.peakWave = 0.05;

    if (g_a.fftReady) {
        static std::vector<double> hann;
        if (hann.empty()) {
            hann.resize(kWaveN);
            for (UINT i = 0; i < kWaveN; i++)
                hann[i] = 0.5 - 0.5 * std::cos(6.283185307179586 * i / kWaveN);
        }
        for (UINT i = 0; i < kWaveN; i++) {
            g_a.re[i] = g_a.wave[i] * hann[i];
            g_a.im[i] = 0.0;
        }
        g_a.fft.forward(g_a.re, g_a.im);
        int half = (int)kWaveN / 2;
        double rate = g_rate > 0 ? g_rate : 48000;
        double binHz = rate / (double)kWaveN;
        double fLo = 35.0, fHi = std::min(17000.0, binHz * (half - 1) * 0.95);
        double spk = 0.0;
        double bass = 0, mid = 0, tre = 0;
        int nb = 0, nm = 0, nt = 0;
        for (UINT b = 0; b < kSpecN; b++) {
            double f0 = fLo * std::pow(fHi / fLo, (double)b / kSpecN);
            double f1 = fLo * std::pow(fHi / fLo, (double)(b + 1) / kSpecN);
            int k0 = (int)(f0 / binHz), k1 = (int)(f1 / binHz);
            if (k1 <= k0) k1 = k0 + 1;
            if (k0 < 0) k0 = 0;
            if (k1 >= half) k1 = half - 1;
            double m = 0;
            for (int k = k0; k <= k1; k++) {
                double mm = std::sqrt(g_a.re[k] * g_a.re[k] + g_a.im[k] * g_a.im[k]) / kWaveN;
                if (mm > m) m = mm;
            }
            g_a.spec[b] = (float)m;
            if (m > spk) spk = m;
            double fc = (f0 + f1) * 0.5;
            if (fc < 150) { bass += m; nb++; }
            else if (fc < 2000) { mid += m; nm++; }
            else { tre += m; nt++; }
        }
        g_a.peakSpec = std::max(g_a.peakSpec * 0.99, spk);
        if (g_a.peakSpec < 0.02) g_a.peakSpec = 0.02;
        float inv = (float)(1.0 / g_a.peakSpec);
        for (auto& v : g_a.spec) v = std::min(v * inv * 1.15f, 1.0f);
        double bAvg = nb ? bass / nb : 0, mAvg = nm ? mid / nm : 0, tAvg = nt ? tre / nt : 0;
        g_a.peakBass = std::max(g_a.peakBass * 0.995, bAvg);
        g_a.peakMid = std::max(g_a.peakMid * 0.995, mAvg);
        g_a.peakTre = std::max(g_a.peakTre * 0.995, tAvg);
        if (g_a.peakBass < 0.02) g_a.peakBass = 0.02;
        if (g_a.peakMid < 0.02) g_a.peakMid = 0.02;
        if (g_a.peakTre < 0.02) g_a.peakTre = 0.02;
        g_a.bassN = std::min(1.0, bAvg / g_a.peakBass);
        g_a.midN = std::min(1.0, mAvg / g_a.peakMid);
        g_a.treN = std::min(1.0, tAvg / g_a.peakTre);
        g_a.bassAvg = g_a.bassAvg * 0.94 + bAvg * 0.06;
        if (bAvg > g_a.bassAvg * 1.32 && bAvg > g_a.peakBass * 0.30 && g_time - g_a.lastBeatT > 0.16) {
            g_a.beat = 1.0;
            g_a.lastBeatT = g_time;
        }
    }
}

// ---------------------------------------------------------------------------
// OSD (GDI -> DIB -> texture)
// ---------------------------------------------------------------------------
void osdText(std::wstring* out) {
    wchar_t b[256];
    swprintf(b, 256, L"%s  \xb7  %d/%d", kPresets[g_preset].name, g_preset + 1, kPresetCount);
    *out = b;
    if (!g_fullscreen)
        *out += L"      WHEEL / N / P: preset   F / RMB: fullscreen   X: close";
    else
        *out += L"      ESC / F: exit fullscreen";
}

void renderOsd(unsigned int colA, unsigned int colB) {
    (void)colB;
    if (!g_gfx.ok || g_gfx.w == 0) return;
    UINT osdH = std::max<UINT>(24, g_gfx.h / 40);
    if (osdH > 72) osdH = 72;
    std::wstring text;
    osdText(&text);
    unsigned int colKey = (colA & 0xFFFFFF) | (g_fullscreen ? 0x80000000u : 0u);
    if (!g_osd.dirty && colKey == g_osd.colKey && g_osd.text == text &&
        osdH == g_osd.osdH && g_gfx.osdSrv)
        return;  // nothing changed
    g_osd.colKey = colKey;
    g_osd.text = text;
    if (osdH != g_osd.osdH || !g_osd.font) {
        if (g_osd.font) { DeleteObject(g_osd.font); g_osd.font = nullptr; }
        g_osd.font = CreateFontW(-(int)(osdH * 0.52), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        g_osd.osdH = osdH;
    }
    // (re)create the strip texture at the current width/height
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = g_gfx.w; td.Height = osdH;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(g_gfx.device->CreateTexture2D(&td, nullptr, tex.GetAddressOf()))) return;
        g_gfx.osdTex = tex;
        g_gfx.osdSrv.Reset();
        g_gfx.device->CreateShaderResourceView(g_gfx.osdTex.Get(), nullptr, g_gfx.osdSrv.GetAddressOf());
    }
    // GDI DIB (top-down BGRA)
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = (LONG)g_gfx.w;
    bi.bmiHeader.biHeight = -(LONG)osdH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!dib || !bits) return;
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP oldBmp = (HBITMAP)SelectObject(dc, dib);
    RECT full = { 0, 0, (int)g_gfx.w, (int)osdH };
    FillRect(dc, &full, (HBRUSH)GetStockObject(BLACK_BRUSH));
    int r = GetRValue(colA), gg = GetGValue(colA), b2 = GetBValue(colA);
    COLORREF bgc = RGB(r / 9, gg / 9, b2 / 9);
    HBRUSH br = CreateSolidBrush(bgc);
    FillRect(dc, &full, br);
    DeleteObject(br);
    HFONT oldF = (HFONT)SelectObject(dc, g_osd.font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(std::min(255, r * 2), std::min(255, gg * 2), std::min(255, b2 * 2)));
    RECT tr = { (int)(osdH * 0.4), 0, (int)g_gfx.w, (int)osdH };
    DrawTextW(dc, text.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);
    SelectObject(dc, oldBmp);
    DeleteDC(dc);
    // copy pixels BEFORE destroying the DIB
    size_t rowBytes = (size_t)g_gfx.w * 4;
    std::vector<BYTE> px(rowBytes * osdH);
    memcpy(px.data(), bits, px.size());
    DeleteObject(dib);
    // upload row-by-row (texture pitch may pad)
    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(g_gfx.ctx->Map(g_gfx.osdTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        const BYTE* s = px.data();
        BYTE* d = (BYTE*)ms.pData;
        for (UINT y = 0; y < osdH; y++) {
            for (UINT x = 0; x + 3 < rowBytes; x += 4) {  // BGRA (GDI DIB) -> RGBA
            d[x] = s[x + 2]; d[x + 1] = s[x + 1]; d[x + 2] = s[x]; d[x + 3] = s[x + 3];
        }
            d += ms.RowPitch;
            s += rowBytes;
        }
        g_gfx.ctx->Unmap(g_gfx.osdTex.Get(), 0);
    }
    g_osd.dirty = false;
    g_osd.dirtyUntil = GetTickCount() + 1600;
}

}  // namespace

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------
bool init(HWND hwnd, std::string* err) {
    if (g_gfx.ok) return true;
    g_hwnd = hwnd;
    RECT rc;
    GetClientRect(hwnd, &rc);
    UINT w = std::max<UINT>(64, (UINT)(rc.right - rc.left));
    UINT h = std::max<UINT>(64, (UINT)(rc.bottom - rc.top));

    // build everything that depends on the device; any failure -> false + reason
    auto buildBlock = [&](std::string* pErr) -> bool {
        ComPtr<IDXGIDevice> dxgiDev;
        if (FAILED(g_gfx.device->QueryInterface(IID_PPV_ARGS(&dxgiDev))) || !dxgiDev) {
            *pErr = "QueryInterface(IDXGIDevice) failed"; return false;
        }
        ComPtr<IDXGIFactory2> factory;
        ComPtr<IDXGIFactory> f1;
        if (SUCCEEDED(dxgiDev->GetParent(IID_PPV_ARGS(&f1))) && f1) {
            f1.As(&factory);  // base factory -> DXGI 1.2+ interface
        }
        if (!factory) {
            // last resort: CreateDXGIFactory2 is exported by dxgi.dll but the
            // MinGW dxgi.h may not declare it — resolve it at runtime
            HMODULE hdxgi = GetModuleHandleW(L"dxgi.dll");
            if (!hdxgi) hdxgi = LoadLibraryW(L"dxgi.dll");
            if (hdxgi) {
                auto fnCreate = (HRESULT(WINAPI*)(UINT, REFIID, VOID**))
                    GetProcAddress(hdxgi, "CreateDXGIFactory2");
                if (fnCreate && FAILED(fnCreate(0, IID_PPV_ARGS(&factory))))
                    factory.Reset();
            }
        }
        if (!factory) { *pErr = "no IDXGIFactory2 available"; return false; }
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = w; sd.Height = h;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        HRESULT hr = factory->CreateSwapChainForHwnd(g_gfx.device.Get(), hwnd, &sd,
                                                     nullptr, nullptr, &g_gfx.swap);
        if (FAILED(hr) || !g_gfx.swap) { *pErr = "CreateSwapChainForHwnd failed"; return false; }
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        if (!makeRT(w, h, &g_gfx.rt[0], &g_gfx.rtv[0], &g_gfx.rtSrv[0]) ||
            !makeRT(w, h, &g_gfx.rt[1], &g_gfx.rtv[1], &g_gfx.rtSrv[1])) {
            *pErr = "render target creation failed"; return false;
        }
        {   // waveform + spectrum audio textures
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = kWaveN; td.Height = 1;
            td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_FLOAT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DYNAMIC;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(g_gfx.device->CreateTexture2D(&td, nullptr, &g_gfx.waveTex)) ||
                FAILED(g_gfx.device->CreateShaderResourceView(g_gfx.waveTex.Get(), nullptr, &g_gfx.waveSrv))) {
                *pErr = "wave texture failed"; return false;
            }
            td.Width = kSpecN;
            if (FAILED(g_gfx.device->CreateTexture2D(&td, nullptr, &g_gfx.specTex)) ||
                FAILED(g_gfx.device->CreateShaderResourceView(g_gfx.specTex.Get(), nullptr, &g_gfx.specSrv))) {
                *pErr = "spec texture failed"; return false;
            }
        }
        {   // sampler
            D3D11_SAMPLER_DESC sd2 = {};
            sd2.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd2.AddressU = sd2.AddressV = sd2.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            if (FAILED(g_gfx.device->CreateSamplerState(&sd2, &g_gfx.samp)) || !g_gfx.samp) {
                *pErr = "sampler failed"; return false;
            }
        }
        {   // frame uniform buffer
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = 192;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(g_gfx.device->CreateBuffer(&bd, nullptr, &g_gfx.ub)) || !g_gfx.ub) {
                *pErr = "constant buffer failed"; return false;
            }
        }
        {   // shaders
            std::string serr;
            ComPtr<ID3D10Blob> vs = compile(kVS, "vs_5_0", "main", &serr);
            if (!vs) { *pErr = "VS compile: " + serr; return false; }
            if (FAILED(g_gfx.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(),
                                                        nullptr, &g_gfx.vs)) || !g_gfx.vs) {
                *pErr = "CreateVertexShader failed"; return false;
            }
            std::string srcs[6] = {
                makePS(kBody0), makePS(kBody1), makePS(kBody2),
                makePS(kBody3), makePS(kBody4), makePS(kBody5),
            };
            for (int i = 0; i < 6; i++) {
                ComPtr<ID3D10Blob> ps = compile(srcs[i], "ps_5_0", "mainPS", &serr);
                if (!ps) { *pErr = "PS" + std::to_string(i) + " compile: " + serr; return false; }
                if (FAILED(g_gfx.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(),
                                                           nullptr, &g_gfx.ps[i])) || !g_gfx.ps[i]) {
                    *pErr = "CreatePixelShader " + std::to_string(i) + " failed"; return false;
                }
            }
            ComPtr<ID3D10Blob> blit = compile(makeBlitPS(), "ps_5_0", "mainPS", &serr);
            if (!blit) { *pErr = "blit compile: " + serr; return false; }
            if (FAILED(g_gfx.device->CreatePixelShader(blit->GetBufferPointer(), blit->GetBufferSize(),
                                                       nullptr, &g_gfx.psBlit)) || !g_gfx.psBlit) {
                *pErr = "CreatePixelShader blit failed"; return false;
            }
        }
        return true;
    };

    D3D_DRIVER_TYPE types[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
    std::string lastErr = "D3D11 init failed";
    for (int t = 0; t < 2; t++) {
        g_gfx.reset();
        ComPtr<ID3D11Device> dev;
        ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(nullptr, types[t], nullptr, 0, nullptr, 0,
                                       D3D11_SDK_VERSION, &dev, &fl, &ctx);
        if (FAILED(hr) || !dev) { lastErr = "D3D11CreateDevice failed (no hardware or WARP)"; continue; }
        g_gfx.device = dev;
        g_gfx.ctx = ctx;
        g_gfx.backend = t == 0 ? "d3d11-hardware" : "d3d11-warp";
        std::string berr;
        if (buildBlock(&berr)) {
            g_gfx.w = w; g_gfx.h = h;
            g_a.wave.assign(kWaveN, 0.0f);
            g_a.spec.assign(kSpecN, 0.0f);
            g_gfx.ok = true;
            g_gfx.src = 0;
            QueryPerformanceFrequency(&g_qpcFreq);
            QueryPerformanceCounter(&g_lastT);
            g_osd.dirty = true;
            return true;
        }
        lastErr = berr;
        g_gfx.reset();  // hardware path broke somewhere: fall back to WARP
    }
    g_gfx.error = lastErr;
    if (err) *err = lastErr;
    return false;
}

void shutdown() {
    if (g_osd.font) { DeleteObject(g_osd.font); g_osd.font = nullptr; }
    g_gfx.reset();
    g_hwnd = nullptr;
    g_frames = 0;
    g_fps = 0;
}

bool available() { return g_gfx.ok; }

Status status() {
    Status s;
    s.available = g_gfx.ok;
    s.backend = g_gfx.ok ? g_gfx.backend : "none";
    s.frames = g_frames;
    s.fps = g_fps;
    s.preset = g_preset;
    s.presetCount = kPresetCount;
    s.fullscreen = g_fullscreen;
    s.error = g_gfx.error;
    return s;
}

void nextPreset() { setPreset((g_preset + 1) % kPresetCount); }
void prevPreset() { setPreset((g_preset + kPresetCount - 1) % kPresetCount); }
void setPreset(int i) {
    if (i < 0 || i >= kPresetCount) return;
    g_preset = i;
    g_osd.dirty = true;
}
int presetCount() { return kPresetCount; }
const wchar_t* presetName(int i) {
    if (i < 0 || i >= kPresetCount) return L"";
    return kPresets[i].name;
}

bool isFullscreen() { return g_fullscreen; }

bool toggleFullscreen() {
    if (!g_gfx.ok || !g_hwnd) return false;
    if (!g_fullscreen) {
        GetWindowRect(g_hwnd, &g_savedWin);
        HMONITOR mon = MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        RECT m = mi.rcMonitor;
        SetWindowPos(g_hwnd, HWND_TOPMOST, m.left, m.top,
                     m.right - m.left, m.bottom - m.top, SWP_SHOWWINDOW);
        g_fullscreen = true;
        resizeBuffers((UINT)(m.right - m.left), (UINT)(m.bottom - m.top));
    } else {
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, g_savedWin.left, g_savedWin.top,
                     g_savedWin.right - g_savedWin.left, g_savedWin.bottom - g_savedWin.top,
                     SWP_SHOWWINDOW);
        g_fullscreen = false;
        resizeBuffers((UINT)(g_savedWin.right - g_savedWin.left),
                      (UINT)(g_savedWin.bottom - g_savedWin.top));
    }
    g_osd.dirty = true;
    return true;
}

void resizeBuffers(UINT w, UINT h) {
    if (!g_gfx.ok) return;
    w = std::max<UINT>(64, w);
    h = std::max<UINT>(64, h);
    if (w == g_gfx.w && h == g_gfx.h) return;
    g_gfx.w = w; g_gfx.h = h;
    for (int i = 0; i < 2; i++) { g_gfx.rtv[i].Reset(); g_gfx.rt[i].Reset(); }
    if (!makeRT(w, h, &g_gfx.rt[0], &g_gfx.rtv[0], &g_gfx.rtSrv[0]) ||
        !makeRT(w, h, &g_gfx.rt[1], &g_gfx.rtv[1], &g_gfx.rtSrv[1])) return;
    g_gfx.swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    g_gfx.osdTex.Reset();
    g_gfx.osdSrv.Reset();
    g_osd.dirty = true;
}

void renderFrame(HWND hwnd, const float* samples, size_t n, int rate,
                 unsigned int colA, unsigned int colB, unsigned int colC) {
    (void)hwnd;
    if (!g_gfx.ok) return;
    if (rate > 0) g_rate = rate;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = (double)(now.QuadPart - g_lastT.QuadPart) / (double)g_qpcFreq.QuadPart;
    g_lastT = now;
    if (dt < 0) dt = 0;
    if (dt > 0.1) dt = 0.1;
    g_time += dt;
    g_a.beat *= std::exp(-dt * 5.5);
    double inst = dt > 0.0005 ? 1.0 / dt : 0.0;
    g_fps = g_fps * 0.92 + inst * 0.08;
    g_frames++;

    analyzeAudio(samples, n);

    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(g_gfx.ctx->Map(g_gfx.waveTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        float* d = (float*)ms.pData;
        for (UINT i = 0; i < kWaveN; i++) d[i] = g_a.wave[i] / (float)g_a.peakWave;
        g_gfx.ctx->Unmap(g_gfx.waveTex.Get(), 0);
    }
    if (SUCCEEDED(g_gfx.ctx->Map(g_gfx.specTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        float* d = (float*)ms.pData;
        for (UINT i = 0; i < kSpecN; i++) d[i] = g_a.spec[i];
        g_gfx.ctx->Unmap(g_gfx.specTex.Get(), 0);
    }

    renderOsd(colA, colB);
    double osdAlpha = 0.0;
    if (g_gfx.osdSrv) osdAlpha = (GetTickCount() < g_osd.dirtyUntil) ? 1.0 : 0.30;

    struct UB {
        float time[4], audio[4], colA[4], colB[4], colC[4], res[4], p1[4], p2[4], osd[4];
    } u = {};
    const Preset& pr = kPresets[g_preset];
    u.time[0] = (float)g_time;
    u.time[1] = (float)g_a.beat;
    u.time[2] = (float)g_a.bassN;
    u.time[3] = (float)g_a.treN;
    u.audio[0] = (float)g_a.midN;
    u.audio[1] = (float)std::min(1.0, g_a.energy * 3.0);
    u.audio[2] = (float)g_a.beat;
    u.colA[0] = GetRValue(colA) / 255.0f; u.colA[1] = GetGValue(colA) / 255.0f;
    u.colA[2] = GetBValue(colA) / 255.0f; u.colA[3] = 1;
    u.colB[0] = GetRValue(colB) / 255.0f; u.colB[1] = GetGValue(colB) / 255.0f;
    u.colB[2] = GetBValue(colB) / 255.0f; u.colB[3] = 1;
    u.colC[0] = GetRValue(colC) / 255.0f; u.colC[1] = GetGValue(colC) / 255.0f;
    u.colC[2] = GetBValue(colC) / 255.0f; u.colC[3] = 1;
    u.res[0] = (float)g_gfx.w; u.res[1] = (float)g_gfx.h;
    for (int i = 0; i < 4; i++) { u.p1[i] = pr.p1[i]; u.p2[i] = pr.p2[i]; }
    u.osd[0] = (float)osdAlpha;
    u.osd[1] = g_gfx.h > 0 ? (float)((double)g_osd.osdH / g_gfx.h) : 0.05f;

    if (SUCCEEDED(g_gfx.ctx->Map(g_gfx.ub.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        memcpy(ms.pData, &u, sizeof(u));
        g_gfx.ctx->Unmap(g_gfx.ub.Get(), 0);
    }

    int dst = g_gfx.src ^ 1;
    g_gfx.ctx->OMSetRenderTargets(1, g_gfx.rtv[dst].GetAddressOf(), nullptr);
    D3D11_VIEWPORT vp = { 0, 0, (FLOAT)g_gfx.w, (FLOAT)g_gfx.h, 0.0f, 1.0f };
    g_gfx.ctx->RSSetViewports(1, &vp);
    g_gfx.ctx->CSSetSamplers(0, 1, g_gfx.samp.GetAddressOf());
    ID3D11ShaderResourceView* srs[4] = {
        g_gfx.waveSrv.Get(), g_gfx.specSrv.Get(), g_gfx.rtSrv[g_gfx.src].Get(),
        g_gfx.osdSrv ? g_gfx.osdSrv.Get() : g_gfx.waveSrv.Get(),
    };
    g_gfx.ctx->PSSetShaderResources(0, 4, srs);
    ID3D11Buffer* ubp = g_gfx.ub.Get();
    g_gfx.ctx->VSSetShader(g_gfx.vs.Get(), nullptr, 0);
    g_gfx.ctx->PSSetShader(g_gfx.ps[pr.effect].Get(), nullptr, 0);
    g_gfx.ctx->PSSetConstantBuffers(0, 1, &ubp);
    g_gfx.ctx->VSSetConstantBuffers(0, 1, &ubp);
    g_gfx.ctx->Draw(3, 0);

    // blit the finished frame into the swap chain back buffer, then present
    ComPtr<ID3D11Texture2D> backTex;
    if (SUCCEEDED(g_gfx.swap->GetBuffer(0, IID_PPV_ARGS(&backTex)))) {
        static ComPtr<ID3D11Texture2D> cachedTex[2];
        static ComPtr<ID3D11RenderTargetView> cachedRtv[2];
        int slot = -1;
        for (int i = 0; i < 2; i++)
            if (cachedTex[i] && cachedTex[i].Get() == backTex.Get()) { slot = i; break; }
        ComPtr<ID3D11RenderTargetView> backRtv;
        if (slot < 0) {
            slot = (int)(g_frames & 1);
            if (FAILED(g_gfx.device->CreateRenderTargetView(backTex.Get(), nullptr, &backRtv))) return;
            cachedTex[slot] = backTex;
            cachedRtv[slot] = backRtv;
        } else {
            backRtv = cachedRtv[slot];
        }
        g_gfx.ctx->OMSetRenderTargets(1, backRtv.GetAddressOf(), nullptr);
        g_gfx.ctx->PSSetShader(g_gfx.psBlit.Get(), nullptr, 0);
        ID3D11ShaderResourceView* srs2[4] = {
            g_gfx.waveSrv.Get(), g_gfx.specSrv.Get(), g_gfx.rtSrv[dst].Get(),
            g_gfx.osdSrv ? g_gfx.osdSrv.Get() : g_gfx.waveSrv.Get(),
        };
        g_gfx.ctx->PSSetShaderResources(0, 4, srs2);
        g_gfx.ctx->Draw(3, 0);
        g_gfx.swap->Present(1, 0);
    }
    g_gfx.src = dst;
}

}  // namespace dropviz
