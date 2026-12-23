#include "engine.h"
#include <xaudio2.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// =====================================================================
class AudioEngine::VoiceCB : public IXAudio2VoiceCallback {
    AudioEngine* eng;
    LONG refs;
public:
    explicit VoiceCB(AudioEngine* e) : eng(e), refs(1) {}
    virtual ~VoiceCB() {}

    // IXAudio2VoiceCallback (XAudio2 2.9 surface; all void-returning)
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {
        if (eng->notify) PostMessageW(eng->notify, eng->msgEnd, 0, 0);
    }
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void* pBufferContext) override {
        eng->noteBufferEnd((int)(intptr_t)pBufferContext);
    }
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {
        if (eng->notify) PostMessageW(eng->notify, WM_APP + 2, 0, 0);
    }

    // IXAudio2VoiceCallback does not derive from IUnknown in this header;
    // the voice only holds a raw pointer. Keep benign refcount stubs
    // (non-virtual) in case anything ever AddRef/Release()s us.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE AddRef() { return InterlockedIncrement(&refs); }
    HRESULT STDMETHODCALLTYPE Release() {
        InterlockedDecrement(&refs);
        return S_OK; // never frees; engine owns lifetime
    }
};
// =====================================================================

bool AudioEngine::init(HWND h, UINT msg) {
    notify = h;
    msgEnd = msg;
    InitializeCriticalSection(&latestLock);

    // CreateMasteringVoice activates COM internally (endpoint enumerator);
    // XAudio2Create itself does not need COM, the voice creation does.
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    comInited = (comHr == S_OK || comHr == S_FALSE);

    HRESULT hr = XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr) || !xa) {
        if (getenv("MEQ_DEBUG")) fprintf(stderr, "XAudio2Create failed: 0x%08X\n", (unsigned)hr);
        xa = nullptr; return false;
    }
    hr = xa->CreateMasteringVoice(&master);
    if (FAILED(hr) || !master) {
        if (getenv("MEQ_DEBUG")) fprintf(stderr, "CreateMasteringVoice failed: 0x%08X\n", (unsigned)hr);
        if (xa) { xa->Release(); xa = nullptr; }
        return false;
    }
    master->SetVolume(volume_);
    cb = new VoiceCB(this);

    bufs.resize(NUM_BUFFERS);
    bufFrames.assign(NUM_BUFFERS, 0);
    events.assign(NUM_BUFFERS, nullptr);
    for (int i = 0; i < NUM_BUFFERS; i++)
        events[i] = CreateEventW(nullptr, FALSE /*auto-reset: wait consumes*/, FALSE, nullptr);
    return true;
}

AudioEngine::~AudioEngine() { shutdown(); }

void AudioEngine::shutdown() {
    if (closed) return;
    closed = true;
    stopPlayback();
    if (master) { master->DestroyVoice(); master = nullptr; }
    if (xa) { xa->Release(); xa = nullptr; }
    if (cb) { delete cb; cb = nullptr; }
    for (auto& e : events) if (e) { CloseHandle(e); e = nullptr; }
    events.clear();
    DeleteCriticalSection(&latestLock);
    if (comInited) { CoUninitialize(); comInited = false; }
}

void AudioEngine::tearDownVoice() {
    abortFlag = true;
    if (producer.joinable()) {
        for (auto e : events) if (e) SetEvent(e);
        producer.join();
    }
    if (voice) {
        voice->Stop(0);
        voice->FlushSourceBuffers();
        Sleep(30); // let in-flight OnBufferEnd callbacks drain
        voice->DestroyVoice();
        voice = nullptr;
    }
}

void AudioEngine::fillBuffer(int i, int& outFrames, bool& eos) {
    eos = false;
    outFrames = 0;
    if (!decoder) return;
    float* dst = bufs[i].data();
    int cap = frameCapacity;
    int got = 0;
    while (got < cap) {
        int n = decoder->decode(dst + (size_t)got * 2, cap - got);
        if (n <= 0) { eos = true; break; }
        got += n;
    }
    outFrames = got;
    if (got > 0) {
        submittedFrames += got;
        EnterCriticalSection(&latestLock);
        latest.insert(latest.end(), dst, dst + (size_t)got * 2);
        size_t maxKeep = (size_t)4096 * 2;
        if (latest.size() > maxKeep)
            latest.erase(latest.begin(), latest.begin() + (latest.size() - maxKeep));
        LeaveCriticalSection(&latestLock);
    }
}

void AudioEngine::submitBuffer(int i, int frames, bool eos) {
    bufFrames[i] = frames;
    XAUDIO2_BUFFER b;
    std::memset(&b, 0, sizeof(b));
    b.AudioBytes = (UINT32)((size_t)frames * 2 * sizeof(float));
    b.pAudioData = (const BYTE*)bufs[i].data();
    b.pContext = (void*)(intptr_t)i;
    if (eos) b.Flags = XAUDIO2_END_OF_STREAM;
    if (voice && FAILED(voice->SubmitSourceBuffer(&b))) abortFlag = true;
}

void AudioEngine::producerLoop() {
    // XAudio2 calls (SubmitSourceBuffer) are thread-safe, but initialize COM
    // on this thread anyway so engine-internal COM usage can never surprise us.
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    producerLoopBody();
    if (comHr == S_OK || comHr == S_FALSE) CoUninitialize();
}

void AudioEngine::producerLoopBody() {
    // initial burst: fill the whole pool without waiting
    for (int i = 0; i < NUM_BUFFERS; i++) {
        if (abortFlag) return;
        int frames = 0;
        bool eos = false;
        fillBuffer(i, frames, eos);
        if (frames <= 0) {
            if (notify) PostMessageW(notify, msgEnd, 0, 0);
            return;
        }
        submitBuffer(i, frames, eos);
        if (eos) return;
    }
    // steady state: wait for each buffer's OnBufferEnd, refill, resubmit
    int idx = 0;
    long long fastReturns = 0, waits = 0;
    while (!abortFlag) {
        DWORD wBegin = GetTickCount();
        WaitForSingleObject(events[idx], INFINITE);
        waits++;
        if (GetTickCount() - wBegin < 50) fastReturns++;
        if (abortFlag) {
            if (getenv("MEQ_DEBUG"))
                fprintf(stderr, "producer exit: waits=%lld fastReturns=%lld\n", waits, fastReturns);
            return;
        }
        int frames = 0;
        bool eos = false;
        fillBuffer(idx, frames, eos);
        if (frames <= 0) {
            if (notify) PostMessageW(notify, msgEnd, 0, 0);
            return;
        }
        submitBuffer(idx, frames, eos);
        if (eos) {
            if (getenv("MEQ_DEBUG"))
                fprintf(stderr, "producer EOS exit: waits=%lld fastReturns=%lld\n", waits, fastReturns);
            return;
        }
        idx = (idx + 1) % NUM_BUFFERS;
    }
}

bool AudioEngine::loadAndPlay(const std::wstring& path, double startSec) {
    if (!xa) return false;
    tearDownVoice();
    if (decoder) { decoder->close(); delete decoder; decoder = nullptr; }
    curPath.clear();

    IDecoder* d = createDecoderForExt(extOf(path));
    if (!d) return false;
    if (!d->open(path, startSec)) { d->close(); delete d; return false; }

    // validation frame: makes sure the file actually decodes before we
    // commit to it (also primes the decoder state)
    float sink[1152 * 2];
    if (d->decode(sink, 1152) <= 0) { d->close(); delete d; return false; }

    decoder = d;
    curPath = path;
    startOffset_ = d->landedSec();
    rate_ = decoder->rate();
    if (rate_ < 8000) rate_ = 44100;
    frameCapacity = (int)(rate_ * BUFFER_SEC) + 1;
    for (auto& b : bufs) b.assign((size_t)frameCapacity * 2, 0.0f);
    bufFrames.assign(NUM_BUFFERS, 0);

    // float32 stereo extensible wave format
    struct WaveExtensible {
        WAVEFORMATEX Format;
        WORD wValidBitsPerSample;
        DWORD dwChannelMask;
        GUID SubFormat;
    } we;
    std::memset(&we, 0, sizeof(we));
    we.Format.wFormatTag = 0xFFFE; // WAVE_FORMAT_EXTENSIBLE
    we.Format.nChannels = 2;
    we.Format.nSamplesPerSec = (UINT32)rate_;
    we.Format.wBitsPerSample = 32;
    we.Format.nBlockAlign = 8;
    we.Format.nAvgBytesPerSec = (UINT32)rate_ * 8;
    we.Format.cbSize = 22;
    we.wValidBitsPerSample = 32;
    we.dwChannelMask = 0x3; // front left | front right
    we.SubFormat = GUID{0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

    IXAudio2SourceVoice* v = nullptr;
    HRESULT hr = xa->CreateSourceVoice(&v, (const WAVEFORMATEX*)&we, 0, 1.0f, cb, nullptr, nullptr);
    if (FAILED(hr) || !v) {
        if (v) v->DestroyVoice();
        decoder->close();
        delete decoder;
        decoder = nullptr;
        rate_ = 44100;
        return false;
    }
    voice = v;
    voice->Start(0); // source voices do not auto-start; buffers queue until started

    for (auto e : events) if (e) ResetEvent(e);
    renderedFrames = 0;
    submittedFrames = 0;
    abortFlag = false;
    paused = false;
    {
        EnterCriticalSection(&latestLock);
        latest.clear();
        LeaveCriticalSection(&latestLock);
    }
    producer = std::thread([this] { producerLoop(); });
    return true;
}

void AudioEngine::setPaused(bool p) {
    paused = p;
    // XAudio2 has no SetPause. Stop() retains the buffer queue and Start()
    // resumes rendering exactly where it stopped (verified empirically).
    // The producer thread self-gates: rendering halts -> no OnBufferEnd ->
    // it stays blocked on its buffer event until resume.
    if (!voice) return;
    if (p) voice->Stop(0);
    else   voice->Start(0);
}

void AudioEngine::stopPlayback() {
    tearDownVoice();
    if (decoder) { decoder->close(); delete decoder; decoder = nullptr; }
    curPath.clear();
    startOffset_ = 0.0;
    rate_ = 44100;
    renderedFrames = 0;
    submittedFrames = 0;
    {
        EnterCriticalSection(&latestLock);
        latest.clear();
        LeaveCriticalSection(&latestLock);
    }
}

double AudioEngine::position() const {
    long long rf = renderedFrames.load();
    double p = startOffset_ + (double)rf / (double)rate_;
    double d = duration();
    if (d > 0 && p > d) p = d;
    return p;
}

void AudioEngine::setVolume(float v) {
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    volume_ = v;
    if (master) master->SetVolume(v);
}

void AudioEngine::noteBufferEnd(int idx) {
    if (idx >= 0 && idx < NUM_BUFFERS) {
        renderedFrames += bufFrames[idx];
        if (events[idx]) SetEvent(events[idx]);
    }
}

void AudioEngine::grabSamples(std::vector<float>& out) {
    EnterCriticalSection(&latestLock);
    size_t frames = latest.size() / 2;
    size_t take = frames < 2048 ? frames : 2048;
    out.assign(take, 0.0f);
    if (take) {
        const float* s = latest.data() + (latest.size() - take * 2);
        for (size_t i = 0; i < take; i++)
            out[i] = 0.5f * (s[i * 2] + s[i * 2 + 1]);
    }
    LeaveCriticalSection(&latestLock);
}
