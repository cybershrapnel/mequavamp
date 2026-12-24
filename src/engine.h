// MEQUAVAMP - XAudio2 playback engine
// Streaming decode (producer thread) -> pool of float32 buffers -> source voice.
#pragma once
#include "common.h"
#include "decoders.h"
#include "eq.h"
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
    float volume() const { return targetVol_; }

    EqBank& eq() { return eq_; }

    // Gapless playback: pre-decode the head of the next track while the
    // current one plays; tryStartPrepared() swaps in with no voice teardown
    // gap when the stream ends.
    void prepareNext(const std::wstring& path);
    void cancelPrep();
    bool tryStartPrepared(const std::wstring& expectPath);
    bool prepBusy() const { return prepState_.load() == 1; }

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
    EqBank eq_;
    float targetVol_ = 0.7f;   // user volume setting (0..1)
    float curVol_ = 0.0f;      // level the mastering voice is actually at
    bool comInited = false;
    bool closed = false;
    double startOffset_ = 0.0; // seconds skipped by the current load (seek support)
    std::atomic<bool> pausePending_{false};  // stop the voice at the next buffer boundary
    std::atomic<bool> producerAlive_{false};
    bool producerStartSubmitted_ = false;    // gapless: buffers already submitted
    void rampMaster(float to, int ms);
    CRITICAL_SECTION latestLock;
    std::vector<float> latest; // stereo interleaved, tail of the stream
    HWND notify = nullptr;
    UINT msgEnd = 0;

    void producerLoop();
    void producerLoopBody();

    // gapless prep slot (written by prep thread, adopted by main thread)
    struct PrepSlot {
        std::wstring path;
        IDecoder* decoder = nullptr;
        std::vector<std::vector<float>> bufs;
        std::vector<int> frames;
        std::vector<bool> eos;
    };
    PrepSlot prep_;
    std::atomic<int> prepState_{0}; // 0 idle, 1 working, 2 ready, 3 failed
    std::thread prepThread_;
    void prepLoop();
    bool createVoice();
    void fillBuffer(int i, int& outFrames, bool& eos);
    void submitBuffer(int i, int frames, bool eos);
    void tearDownVoice();
};
