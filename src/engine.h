// MEQUAVAMP - XAudio2 playback engine
// Streaming decode (producer thread) -> pool of float32 buffers -> source voice.
#pragma once
#include "common.h"
#include "decoders.h"
#include <xaudio2.h>
#include <thread>
#include <atomic>

class AudioEngine {
public:
    static const int NUM_BUFFERS = 8;
    static constexpr double BUFFER_SEC = 0.25;

    bool init(HWND notifyHwnd, UINT streamEndMsg);
    ~AudioEngine(); // idempotent safety net; WinMain also calls shutdown()
    void shutdown();
    bool ready() const { return xa != nullptr; }
    bool comInitedFlag() const { return comInited; }
    IXAudio2SourceVoice* debugVoice() { return voice; } // for the pause-semantics test harness

    // Loads a file and starts playback at startSec. Replaces any current track.
    bool loadAndPlay(const std::wstring& path, double startSec = 0.0);
    void setPaused(bool p);
    void stopPlayback();

    bool hasTrack() const { return decoder != nullptr; }
    bool isPaused() const { return paused.load(); }
    bool isPlaying() const { return hasTrack() && !paused.load(); }
    double position() const;                       // rendered seconds (accurate)
    double duration() const { return decoder ? decoder->duration() : 0.0; }
    int rate() const { return rate_; }
    int sourceChannels() const { return decoder ? decoder->srcChannels() : 0; }
    const wchar_t* codec() const { return decoder ? decoder->codec() : L""; }
    int bitrateKbps() const { return decoder ? decoder->bitrateKbps() : 0; }
    const std::wstring& currentPath() const { return curPath; }

    void setVolume(float v01);
    float volume() const { return volume_; }

    // Latest ~2048 frames mixed to mono, for the visualizer.
    void grabSamples(std::vector<float>& monoOut);

    void noteBufferEnd(int idx); // called from the voice callback (audio thread)

private:
    class VoiceCB;

    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    VoiceCB* cb = nullptr;

    IDecoder* decoder = nullptr;
    std::wstring curPath;
    int rate_ = 44100;
    int frameCapacity = 0; // stereo frames per buffer
    std::vector<std::vector<float>> bufs;
    std::vector<HANDLE> events;   // one manual-reset event per buffer
    std::vector<int> bufFrames;   // frames per buffer (for rendered count)
    std::atomic<long long> renderedFrames{0};
    std::atomic<long long> submittedFrames{0};
    std::atomic<bool> abortFlag{false};
    std::atomic<bool> paused{false};
    std::thread producer;
    float volume_ = 0.7f;
    bool comInited = false;
    bool closed = false;
    double startOffset_ = 0.0; // seconds skipped by the current load (seek support)
    CRITICAL_SECTION latestLock;
    std::vector<float> latest; // stereo interleaved, tail of the stream
    HWND notify = nullptr;
    UINT msgEnd = 0;

    void producerLoop();
    void producerLoopBody();
    void fillBuffer(int i, int& outFrames, bool& eos);
    void submitBuffer(int i, int frames, bool eos);
    void tearDownVoice();
};
