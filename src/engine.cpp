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
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT hr) override {
        logLine(L"voice error 0x" + std::to_wstring((unsigned long)(uint32_t)hr));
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
        logLine(L"XAudio2Create failed 0x" + std::to_wstring((unsigned long)(uint32_t)hr));
        xa = nullptr;
        return false;
    }
    hr = xa->CreateMasteringVoice(&master);
    if (FAILED(hr) || !master) {
        logLine(L"CreateMasteringVoice failed 0x" + std::to_wstring((unsigned long)(uint32_t)hr));
        if (xa) { xa->Release(); xa = nullptr; }
        return false;
    }
    // Start silent; the first loadAndPlay fades in (no pops).
    master->SetVolume(0.0f);
    curVol_ = 0.0f;
    cb = new VoiceCB(this);

    bufs.resize(NUM_BUFFERS);
    bufFrames.assign(NUM_BUFFERS, 0);
    events.assign(NUM_BUFFERS, nullptr);
    for (int i = 0; i < NUM_BUFFERS; i++)
        events[i] = CreateEventW(nullptr, FALSE /*auto-reset: wait consumes*/, FALSE, nullptr);
    logLine(L"audio engine initialized");
    return true;
}

AudioEngine::~AudioEngine() { shutdown(); }

void AudioEngine::shutdown() {
    if (closed) return;
    closed = true;
    stopPlayback();
    cancelPrep();
    if (master) { master->DestroyVoice(); master = nullptr; }
    if (xa) { xa->Release(); xa = nullptr; }
    if (cb) { delete cb; cb = nullptr; }
    for (auto& e : events) if (e) { CloseHandle(e); e = nullptr; }
    events.clear();
    DeleteCriticalSection(&latestLock);
    if (comInited) { CoUninitialize(); comInited = false; }
    logLine(L"audio engine shutdown");
}

void AudioEngine::rampMaster(float to, int ms) {
    if (!master) { curVol_ = to; return; }
    const int steps = 6;
    const float from = curVol_;
    for (int i = 1; i <= steps; i++) {
        float v = from + (to - from) * (float)i / (float)steps;
        master->SetVolume(v);
        curVol_ = v;
        Sleep(ms / steps);
    }
    master->SetVolume(to);
    curVol_ = to;
}

void AudioEngine::tearDownVoice() {
    pausePending_ = false;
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
        eq_.process(dst, got); // visualizer + speakers see the EQ'd signal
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
    producerAlive_ = true;
    long long fastReturns = 0, waits = 0;

    if (!producerStartSubmitted_) {
        // initial burst: fill the whole pool without waiting
        for (int i = 0; i < NUM_BUFFERS; i++) {
            if (abortFlag) { producerAlive_ = false; return; }
            int frames = 0;
            bool eos = false;
            fillBuffer(i, frames, eos);
            if (frames <= 0) {
                if (notify) PostMessageW(notify, msgEnd, 0, 0);
                producerAlive_ = false;
                return;
            }
            submitBuffer(i, frames, eos);
            if (eos) { producerAlive_ = false; return; }
            if (pausePending_.exchange(false) && voice) voice->Stop(0);
        }
    }
    producerStartSubmitted_ = false;

    // steady state: wait for each buffer's OnBufferEnd, refill, resubmit
    int idx = 0;
    while (!abortFlag) {
        DWORD wBegin = GetTickCount();
        WaitForSingleObject(events[idx], INFINITE);
        waits++;
        if (GetTickCount() - wBegin < 50) fastReturns++;
        if (abortFlag) break;
        if (pausePending_.exchange(false) && voice) {
            // Clean boundary: this buffer just finished rendering, so stopping
            // here (instead of mid-buffer) lets Start() resume with no rewind.
            voice->Stop(0);
        }
        int frames = 0;
        bool eos = false;
        fillBuffer(idx, frames, eos);
        if (frames <= 0) {
            if (notify) PostMessageW(notify, msgEnd, 0, 0);
            break;
        }
        submitBuffer(idx, frames, eos);
        if (eos) break;
        idx = (idx + 1) % NUM_BUFFERS;
    }
    producerAlive_ = false;
    if (getenv("MEQ_DEBUG"))
        fprintf(stderr, "producer exit: waits=%lld fastReturns=%lld\n", waits, fastReturns);
}

// float32 stereo extensible source voice at the current rate_
bool AudioEngine::createVoice() {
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
        logLine(L"CreateSourceVoice failed 0x" + std::to_wstring((unsigned long)(uint32_t)hr));
        if (v) v->DestroyVoice();
        return false;
    }
    voice = v;
    voice->Start(0); // source voices do not auto-start; buffers queue until started
    return true;
}

bool AudioEngine::loadAndPlay(const std::wstring& path, double startSec) {
    if (!xa) return false;
    if (hasTrack()) rampMaster(0.0f, 24); // fade out the old track (no pops)
    tearDownVoice();
    if (decoder) { decoder->close(); delete decoder; decoder = nullptr; }
    curPath.clear();

    IDecoder* d = createDecoderForExt(extOf(path));
    if (!d) { logLine(L"no decoder for " + path); return false; }
    if (!d->open(path, startSec)) {
        logLine(L"open failed: " + path);
        d->close(); delete d;
        rampMaster(targetVol_, 24); // keep the master consistent on failure
        return false;
    }

    // validation frame: makes sure the file actually decodes before we
    // commit to it (also primes the decoder state)
    float sink[1152 * 2];
    if (d->decode(sink, 1152) <= 0) {
        logLine(L"decode failed: " + path);
        d->close(); delete d;
        rampMaster(targetVol_, 24);
        return false;
    }

    decoder = d;
    curPath = path;
    startOffset_ = d->landedSec();
    rate_ = decoder->rate();
    if (rate_ < 8000) rate_ = 44100;
    frameCapacity = (int)(rate_ * BUFFER_SEC) + 1;
    eq_.setRate(rate_);
    for (auto& b : bufs) b.assign((size_t)frameCapacity * 2, 0.0f);
    bufFrames.assign(NUM_BUFFERS, 0);

    if (!createVoice()) {
        decoder->close();
        delete decoder;
        decoder = nullptr;
        rate_ = 44100;
        return false;
    }

    for (auto e : events) if (e) ResetEvent(e);
    renderedFrames = 0;
    submittedFrames = 0;
    abortFlag = false;
    pausePending_ = false;
    paused = false;
    {
        EnterCriticalSection(&latestLock);
        latest.clear();
        LeaveCriticalSection(&latestLock);
    }
    logLine(L"playing " + path + L" @ " + std::to_wstring((double)startOffset_));
    producer = std::thread([this] { producerLoop(); });
    rampMaster(targetVol_, 24); // fade in (no pops)
    return true;
}

void AudioEngine::setPaused(bool p) {
    paused = p;
    // XAudio2 has no SetPause. Stop() retains the buffer queue and Start()
    // resumes rendering exactly where it stopped. To avoid a mid-buffer
    // stop (which makes Start rewind the partial buffer), the producer stops
    // the voice at the next buffer boundary instead.
    if (!voice) return;
    if (p) {
        rampMaster(0.0f, 20); // silence first so the stop is click-free
        if (producerAlive_) pausePending_ = true;
        else voice->Stop(0);  // producer already done (EOS): stop directly
    } else {
        voice->Start(0);
        rampMaster(targetVol_, 20);
    }
}

void AudioEngine::stopPlayback() {
    if (hasTrack()) rampMaster(0.0f, 20);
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
    targetVol_ = v;
    // Apply immediately while audible; while paused/stopped the fade-in
    // path picks it up on resume.
    if (master && hasTrack() && !paused.load()) {
        master->SetVolume(v);
        curVol_ = v;
    }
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

// =====================================================================
//  Gapless preparation
// =====================================================================
void AudioEngine::prepareNext(const std::wstring& path) {
    cancelPrep();
    if (path.empty()) return;
    prep_.path = path;
    prepState_ = 1;
    logLine(L"prepping next: " + path);
    prepThread_ = std::thread([this] { prepLoop(); });
}

void AudioEngine::prepLoop() {
    IDecoder* d = createDecoderForExt(extOf(prep_.path));
    if (!d) { prepState_ = 3; return; }
    if (!d->open(prep_.path, 0.0)) {
        logLine(L"prep open failed: " + prep_.path);
        d->close(); delete d;
        prepState_ = 3;
        return;
    }
    const int rate = d->rate();
    const int cap = (int)(rate * BUFFER_SEC) + 1;
    std::vector<float> tmp((size_t)cap * 2);
    for (int i = 0; i < NUM_BUFFERS; i++) {
        int got = 0;
        bool eos = false;
        while (got < cap) {
            int n = d->decode(tmp.data() + (size_t)got * 2, cap - got);
            if (n <= 0) { eos = true; break; }
            got += n;
        }
        if (got <= 0) {
            if (i == 0) { d->close(); delete d; prepState_ = 3; return; }
            break;
        }
        prep_.bufs.emplace_back(tmp.begin(), tmp.begin() + (size_t)got * 2);
        prep_.frames.push_back(got);
        prep_.eos.push_back(eos);
        if (eos) break;
    }
    prep_.decoder = d; // ownership transfers to the slot
    prepState_ = 2;
}

void AudioEngine::cancelPrep() {
    if (prepThread_.joinable()) prepThread_.join();
    if (prep_.decoder) { prep_.decoder->close(); delete prep_.decoder; prep_.decoder = nullptr; }
    prep_.bufs.clear();
    prep_.frames.clear();
    prep_.eos.clear();
    prep_.path.clear();
    prepState_ = 0;
}

bool AudioEngine::tryStartPrepared(const std::wstring& expectPath) {
    if (prepState_ != 2 || prep_.path != expectPath) return false;
    if (prepThread_.joinable()) prepThread_.join(); // ready => finished

    // Tear down the finished track's voice/producer (audio already ended:
    // no fade needed, and the mastering voice keeps running => no gap).
    abortFlag = true;
    if (producer.joinable()) {
        for (auto e : events) if (e) SetEvent(e);
        producer.join();
    }
    abortFlag = false;
    if (voice) {
        voice->Stop(0);
        voice->FlushSourceBuffers();
        voice->DestroyVoice();
        voice = nullptr;
    }
    if (decoder) { decoder->close(); delete decoder; decoder = nullptr; }

    // Adopt the prepared buffers/decoder.
    std::wstring path = prep_.path;
    std::vector<bool> eosFlags = prep_.eos;
    decoder = prep_.decoder;
    prep_.decoder = nullptr;
    bufs = std::move(prep_.bufs);
    bufFrames = std::move(prep_.frames);
    prep_.bufs.clear();
    prep_.frames.clear();
    prep_.eos.clear();
    prep_.path.clear();
    prepState_ = 0;

    curPath = path;
    startOffset_ = 0.0;
    rate_ = decoder->rate();
    if (rate_ < 8000) rate_ = 44100;
    frameCapacity = (int)(rate_ * BUFFER_SEC) + 1;
    eq_.setRate(rate_);
    renderedFrames = 0;
    submittedFrames = 0;
    paused = false;
    pausePending_ = false;
    {
        EnterCriticalSection(&latestLock);
        latest.clear();
        LeaveCriticalSection(&latestLock);
    }
    for (auto e : events) if (e) ResetEvent(e);

    if (!createVoice()) {
        decoder->close();
        delete decoder;
        decoder = nullptr;
        rate_ = 44100;
        return false;
    }

    bool lastEos = false;
    for (size_t i = 0; i < bufs.size() && (int)i < NUM_BUFFERS; i++) {
        lastEos = (i < eosFlags.size()) && eosFlags[i];
        submitBuffer((int)i, bufFrames[i], lastEos);
    }
    logLine(L"gapless start " + path);

    if (!lastEos) {
        producerStartSubmitted_ = true; // buffers already queued; continue decoding
        producer = std::thread([this] { producerLoop(); });
    }
    // If the prepared track was shorter than the pool, everything is already
    // queued (with EOS) and OnStreamEnd will fire on its own.
    return true;
}
