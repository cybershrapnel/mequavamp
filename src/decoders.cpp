#include "decoders.h"
#include <cstring>
#include <cmath>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#include "minimp3.h"

// ---------- shared little-endian helpers ----------
namespace {
inline uint16_t rd16(const uint8_t* d) { return (uint16_t)(d[0] | (d[1] << 8)); }
inline uint32_t rd32(const uint8_t* d) {
    return (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
}
inline uint32_t be32x(const uint8_t* d) {
    return ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
}
inline float readF32(const uint8_t* s) { float v; std::memcpy(&v, s, 4); return v; }
inline float pcmSample(const uint8_t* s, int bits) {
    switch (bits) {
    case 8:  return ((int)s[0] - 128) / 128.0f;
    case 16: return (float)(int16_t)rd16(s) / 32768.0f;
    case 24: {
        int32_t v = (int32_t)((uint32_t)s[0] | ((uint32_t)s[1] << 8) | ((uint32_t)s[2] << 16));
        if (v & 0x800000) v |= (int32_t)0xFF000000;
        return v / 8388608.0f;
    }
    case 32: return (float)(int32_t)rd32(s) / 2147483648.0f;
    default: return 0.0f;
    }
}

struct Mp3HdrInfo {
    int hz = 0, kbps = 0, spf = 0;
    int version = 0; // 1 = MPEG1, 2 = MPEG2, 3 = MPEG2.5
    int channels = 2;
};

// Light header validation for scanning; minimp3 does the deep validation when
// it actually decodes (and self-heals past false positives by skipping).
bool parseMp3Header(const uint8_t* h, Mp3HdrInfo& o) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
    int vb = (h[1] >> 3) & 3; // 0=2.5, 1=reserved, 2=MPEG2, 3=MPEG1
    if (vb == 1) return false;
    int lb = (h[1] >> 1) & 3; // 0=reserved, 1=Layer3, 2=Layer2, 3=Layer1
    if (lb == 0) return false;
    int layer = 4 - lb;
    int bi = (h[2] >> 4) & 0xF;
    int si = (h[2] >> 2) & 3;
    if (bi == 0 || bi == 15 || si == 3) return false;

    static const int t1l1[14] = {32,64,96,128,160,192,224,256,288,320,352,384,416,448};
    static const int t1l2[14] = {32,48,56,64,80,96,112,128,160,192,224,256,320,384};
    static const int t1l3[14] = {32,40,48,56,64,80,96,112,128,160,192,224,256,320};
    static const int t2l1[14] = {32,48,56,64,80,96,112,128,144,160,176,192,224,256};
    static const int t23[14]  = {8,16,24,32,40,48,56,64,80,96,112,128,144,160};

    o.version = (vb == 3) ? 1 : (vb == 2 ? 2 : 3);
    o.kbps = (o.version == 1)
        ? (layer == 1 ? t1l1[bi - 1] : layer == 2 ? t1l2[bi - 1] : t1l3[bi - 1])
        : (layer == 1 ? t2l1[bi - 1] : t23[bi - 1]);
    static const int sr1[3]  = {44100, 48000, 32000};
    static const int sr2[3]  = {22050, 24000, 16000};
    static const int sr25[3] = {11025, 12000, 8000};
    o.hz = (o.version == 1) ? sr1[si] : (o.version == 2 ? sr2[si] : sr25[si]);
    o.spf = (layer == 1) ? 384 : (layer == 2) ? 1152 : (o.version == 1 ? 1152 : 576);
    o.channels = (((h[3] >> 6) & 3) == 3) ? 1 : 2;
    return o.hz > 0 && o.kbps > 0;
}
} // namespace

// =====================================================================
//  MP3
// =====================================================================
class Mp3Decoder : public IDecoder {
public:
    Mp3Decoder() { std::memset(&dec, 0, sizeof(dec)); }
    ~Mp3Decoder() override { close(); }

    bool open(const std::wstring& path, double startSec) override;
    int decode(float* outStereo, int maxFrames) override;
    double duration() const override { return dur; }
    int rate() const override { return rateHz; }
    int srcChannels() const override { return channels; }
    const wchar_t* codec() const override { return L"MP3"; }
    int bitrateKbps() const override { return bitrate; }
    double landedSec() const override { return landed; }
    void close() override;

private:
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t fileSize = 0;
    uint64_t filePos = 0;      // file offset of buf[0]
    std::vector<uint8_t> buf;  // rolling compressed data
    size_t readPos = 0;        // consumed prefix of buf
    mp3dec_t dec;
    double dur = 0;
    int rateHz = 44100;
    int bitrate = 0;
    int channels = 2;
    int lastCh = 2;
    uint64_t firstFramePos = 0;
    std::vector<float> carry;   // stereo frames left over from a split frame
    size_t carryFrames = 0;
    double landed = 0.0;        // seconds: where open() actually positioned us

    size_t bufAvail() const { return buf.size() - readPos; }
    bool refill();
    int decodeFrameTo(float* sink); // one frame -> sink (>= 1152*2 floats); 0 = EOF
    bool probeAt(uint64_t from, uint64_t& framePosOut, Mp3HdrInfo& infoOut);
    bool parseXing(uint64_t framePos);
    bool seekTo(double startSec);
};

void Mp3Decoder::close() {
    if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); file = INVALID_HANDLE_VALUE; }
    buf.clear();
    readPos = 0;
    filePos = 0;
    dur = 0;
    carry.clear();
    carryFrames = 0;
}

bool Mp3Decoder::refill() {
    if (readPos > 0) {
        buf.erase(buf.begin(), buf.begin() + (long)readPos);
        filePos += readPos;
        readPos = 0;
    }
    // Position-independent: always append immediately after the buffered
    // range. (After a seek the OS file pointer may already be at EOF even
    // though the buffer still holds decodable bytes.)
    uint64_t bufferedEnd = filePos + (uint64_t)buf.size();
    if (bufferedEnd >= fileSize) return false; // everything is already buffered
    uint64_t toRead = std::min<uint64_t>(256 * 1024, fileSize - bufferedEnd);
    if (!setFilePos64(file, bufferedEnd)) return false;
    std::vector<uint8_t> tmp((size_t)toRead);
    DWORD got = 0;
    if (!ReadFile(file, tmp.data(), (DWORD)toRead, &got, nullptr) || got == 0) return false;
    buf.insert(buf.end(), tmp.begin(), tmp.begin() + (size_t)got);
    return true;
}

// Decode exactly one frame into sink. Returns samples per channel, 0 at EOF.
int Mp3Decoder::decodeFrameTo(float* sink) {
    for (int guard = 0; guard < 1000000; guard++) {
        if (bufAvail() < 8) {
            refill(); // best-effort top-up
            if (bufAvail() < 4) return 0; // nothing decodable left
        }
        mp3dec_frame_info_t info;
        std::memset(&info, 0, sizeof(info));
        int ns = mp3dec_decode_frame(&dec, buf.data() + readPos, (int)bufAvail(), sink, &info);
        if (ns > 0) {
            size_t fb = (size_t)info.frame_bytes;
            if (fb == 0 || fb > bufAvail()) readPos += 4; // safety, shouldn't happen
            else readPos += fb;
            lastCh = info.channels;
            return ns;
        }
        // ns == 0: garbage/corrupt frame, or an incomplete frame at the buffer end
        size_t fb = (size_t)info.frame_bytes;
        if (fb > 0) {
            readPos += (fb <= bufAvail()) ? fb : bufAvail();
            continue; // EOF handling happens at the top of the loop
        }
        // fb == 0: buffer likely ends mid-frame; pull more data and retry
        if (refill()) continue;
        // No more data available: treat as corrupt, skip past the header and resync
        if (bufAvail() >= 4) { readPos += 4; continue; }
        return 0;
    }
    return 0;
}
// Probe forward from 'from' until a decodable frame header is found.
// minimp3 itself skips leading garbage (ID3v1, junk, partial frames).
bool Mp3Decoder::probeAt(uint64_t from, uint64_t& framePosOut, Mp3HdrInfo& infoOut) {
    const uint64_t SCAN_LIMIT = 8ull * 1024 * 1024;
    uint64_t scanned = 0;
    while (from < fileSize && scanned < SCAN_LIMIT) {
        if (!setFilePos64(file, from)) return false;
        uint8_t tmp[65536];
        DWORD want = (DWORD)std::min<uint64_t>(sizeof(tmp), fileSize - from);
        DWORD got = 0;
        if (!ReadFile(file, tmp, want, &got, nullptr) || got == 0) return false;
        mp3dec_t probe;
        mp3dec_init(&probe);
        mp3dec_frame_info_t pi;
        std::memset(&pi, 0, sizeof(pi));
        int ns = mp3dec_decode_frame(&probe, tmp, got, nullptr, &pi);
        if (ns > 0) {
            framePosOut = from + (uint64_t)pi.frame_offset;
            infoOut.hz = pi.hz;
            infoOut.kbps = pi.bitrate_kbps;
            infoOut.channels = pi.channels;
            return true;
        }
        uint64_t adv = (pi.frame_bytes > 0) ? (uint64_t)pi.frame_bytes : got;
        from += adv;
        scanned += adv;
    }
    return false;
}

// Xing/Info header -> exact frame count -> exact duration.
bool Mp3Decoder::parseXing(uint64_t framePos) {
    uint8_t h[4];
    DWORD got = 0;
    if (!setFilePos64(file, framePos)) return false;
    if (!ReadFile(file, h, 4, &got, nullptr) || got != 4) return false;
    Mp3HdrInfo hi;
    if (!parseMp3Header(h, hi)) return false;

    int side = (hi.version == 1) ? (hi.channels == 1 ? 17 : 32)
                                 : (hi.channels == 1 ? 9 : 17);
    uint8_t tagBuf[8];
    if (!setFilePos64(file, framePos + 4 + side)) return false;
    if (!ReadFile(file, tagBuf, 8, &got, nullptr) || got != 8) return false;
    bool xing = !memcmp(tagBuf, "Xing", 4) || !memcmp(tagBuf, "Info", 4) ||
                !memcmp(tagBuf, "ZIng", 4) || !memcmp(tagBuf, "Vieng", 4);
    if (!xing) return false;
    uint32_t flags = be32x(tagBuf + 4);
    if (!(flags & 1)) return false; // no frame count present
    uint8_t fr[4];
    if (!ReadFile(file, fr, 4, &got, nullptr) || got != 4) return false;
    uint32_t frames = be32x(fr);
    if (frames == 0 || frames > 10000000) return false;
    dur = (double)frames * (double)hi.spf / (double)hi.hz;
    return dur > 0;
}

bool Mp3Decoder::seekTo(double startSec) {
    if (dur <= 0) return false;
    double frac = startSec / dur;
    if (frac < 0) frac = 0;
    if (frac > 0.999) frac = 0.999;
    uint64_t target = firstFramePos + (uint64_t)(frac * (double)(fileSize - firstFramePos));
    if (target >= fileSize) target = (fileSize > 4) ? fileSize - 4 : 0;

    Mp3HdrInfo hi;
    uint64_t foundPos = 0;
    if (!probeAt(target, foundPos, hi)) return false;

    // decode-and-discard until we reach the requested position
    if (!setFilePos64(file, foundPos)) return false;
    filePos = foundPos;
    buf.clear();
    readPos = 0;
    carry.clear();
    carryFrames = 0;
    mp3dec_init(&dec);
    if (!refill()) return false;

    // The byte estimate already landed us ~startSec into the file; the
    // discard loop only covers the correction between the estimate and the
    // exact frame position (near zero for CBR, bounded for VBR).
    std::vector<float> sink(1152 * 2);
    double denom = (double)(fileSize - firstFramePos);
    double estAtFound = denom > 0 ? (double)(foundPos - firstFramePos) / denom * dur : 0.0;
    double needSamples = startSec * (double)rateHz;
    double haveSamples = estAtFound * (double)rateHz;
    const int FRAME_CAP = 50000; // safety: never discard more than ~10 minutes
    int discarded = 0;
    while (haveSamples < needSamples && discarded < FRAME_CAP) {
        int ns = decodeFrameTo(sink.data());
        if (ns <= 0) break;
        haveSamples += ns;
        discarded++;
    }
    landed = haveSamples / (double)rateHz;
    return true;
}

bool Mp3Decoder::open(const std::wstring& path, double startSec) {
    close();
    file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    fileSize = handleFileSize(file);
    if (fileSize == 0) { close(); return false; }

    uint64_t pos = 0;
    uint8_t head[10];
    DWORD got = 0;
    if (ReadFile(file, head, 10, &got, nullptr) && got == 10 &&
        head[0] == 'I' && head[1] == 'D' && head[2] == '3') {
        uint32_t sz = ((uint32_t)(head[6] & 0x7F) << 21) | ((uint32_t)(head[7] & 0x7F) << 14) |
                      ((uint32_t)(head[8] & 0x7F) << 7) | (uint32_t)(head[9] & 0x7F);
        pos = 10 + sz;
        if (pos > fileSize) pos = fileSize;
    }

    Mp3HdrInfo info;
    if (!probeAt(pos, firstFramePos, info)) { close(); return false; }
    rateHz = info.hz;
    bitrate = info.kbps;
    channels = info.channels;
    dur = 0;
    if (!parseXing(firstFramePos))
        dur = (double)(fileSize - firstFramePos) * 8.0 / ((double)bitrate * 1000.0);

    if (startSec > 0.05 && seekTo(startSec))
        return true; // seekTo already positioned buf/readPos/filePos/dec consistently

    // normal start (or seek fallback): position at the first frame
    landed = 0.0;
    if (!setFilePos64(file, firstFramePos)) { close(); return false; }
    filePos = firstFramePos;
    mp3dec_init(&dec);
    buf.clear();
    readPos = 0;
    carry.clear();
    carryFrames = 0;
    if (!refill()) { close(); return false; }
    return true;
}

int Mp3Decoder::decode(float* outStereo, int maxFrames) {
    if (maxFrames <= 0) return 0;
    int produced = 0;

    // drain any frames carried over from a previous split
    if (carryFrames > 0) {
        size_t copy = std::min(carryFrames, (size_t)maxFrames);
        std::memcpy(outStereo, carry.data(), copy * 2 * sizeof(float));
        carry.erase(carry.begin(), carry.begin() + (long)(copy * 2));
        carryFrames -= copy;
        produced += (int)copy;
        if (produced >= maxFrames) return produced;
    }

    std::vector<float> sink(1152 * 2);
    std::vector<float> stereo(1152 * 2);
    while (produced < maxFrames) {
        int ns = decodeFrameTo(sink.data());
        if (ns <= 0) break;
        if (lastCh == 2) {
            std::memcpy(stereo.data(), sink.data(), (size_t)ns * 2 * sizeof(float));
        } else {
            for (int i = 0; i < ns; i++) {
                stereo[(size_t)i * 2] = sink[i];
                stereo[(size_t)i * 2 + 1] = sink[i];
            }
        }
        int room = maxFrames - produced;
        int copy = std::min(ns, room);
        std::memcpy(outStereo + (size_t)produced * 2, stereo.data(), (size_t)copy * 2 * sizeof(float));
        if (copy < ns) { // split frame: keep the remainder for the next call
            carry.assign(stereo.begin() + copy * 2, stereo.end());
            carryFrames = (size_t)(ns - copy);
        }
        produced += copy;
    }
    return produced;
}

// =====================================================================
//  WAV
// =====================================================================
class WavDecoder : public IDecoder {
public:
    ~WavDecoder() override { close(); }

    bool open(const std::wstring& path, double startSec) override;
    int decode(float* outStereo, int maxFrames) override;
    double duration() const override { return dur; }
    int rate() const override { return rateHz; }
    int srcChannels() const override { return ch; }
    const wchar_t* codec() const override { return L"WAV"; }
    double landedSec() const override { return landed; }
    void close() override {
        if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); file = INVALID_HANDLE_VALUE; }
    }

private:
    HANDLE file = INVALID_HANDLE_VALUE;
    uint64_t dataOff = 0, dataSize = 0, pos = 0;
    int rateHz = 44100, ch = 2, bits = 16, fmtTag = 1;
    double dur = 0;
    double landed = 0.0;
    uint64_t blockBytes = 4;
};

bool WavDecoder::open(const std::wstring& path, double startSec) {
    close();
    file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    uint64_t fileSize = handleFileSize(file);

    uint8_t riff[12];
    DWORD got = 0;
    if (!ReadFile(file, riff, 12, &got, nullptr) || got != 12) { close(); return false; }
    if (memcmp(riff, "RIFF", 4) || memcmp(riff + 8, "WAVE", 4)) { close(); return false; }

    uint64_t cur = 12;
    bool haveFmt = false, haveData = false;
    while (cur + 8 <= fileSize) {
        uint8_t chdr[8];
        if (!setFilePos64(file, cur)) break;
        if (!ReadFile(file, chdr, 8, &got, nullptr) || got != 8) break;
        uint32_t csize = rd32(chdr + 4);
        bool isFmt = !memcmp(chdr, "fmt ", 4);
        bool isData = !memcmp(chdr, "data", 4);
        if (isFmt) {
            if (csize >= 16 && csize <= 65536) {
                std::vector<uint8_t> f(csize);
                if (setFilePos64(file, cur + 8) &&
                    ReadFile(file, f.data(), csize, &got, nullptr) && got == csize) {
                    fmtTag = rd16(&f[0]);
                    ch = rd16(&f[2]);
                    rateHz = (int)rd32(&f[4]);
                    bits = rd16(&f[14]);
                    if (fmtTag == 0xFFFE && csize >= 40) { // extensible: check subformat
                        uint32_t d0 = rd32(&f[24]);
                        uint16_t d1 = rd16(&f[28]);
                        if (d0 == 1 && d1 == 0) fmtTag = 1;      // PCM
                        else if (d0 == 3 && d1 == 0) fmtTag = 3; // IEEE float
                    }
                    haveFmt = true;
                }
            }
        } else if (isData) {
            dataOff = cur + 8;
            dataSize = csize;
            if (dataSize == 0 || dataSize > fileSize - dataOff)
                dataSize = fileSize - dataOff;
            haveData = true;
            break;
        }
        cur += 8 + csize + (csize & 1);
    }

    if (!haveFmt || !haveData) { close(); return false; }
    if (ch < 1 || ch > 8) { close(); return false; } // >2 downmixed to stereo
    if (rateHz < 4000 || rateHz > 384000) { close(); return false; }
    if (fmtTag == 3) { if (bits != 32) { close(); return false; } }
    else if (fmtTag == 1) {
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) { close(); return false; }
    } else { close(); return false; }

    blockBytes = (uint64_t)ch * (uint64_t)(bits / 8);
    if (blockBytes == 0) { close(); return false; }
    dur = (double)dataSize / ((double)rateHz * (double)blockBytes);

    pos = 0;
    if (startSec > 0) {
        pos = (uint64_t)(startSec * (double)rateHz) * blockBytes;
        if (pos > dataSize) pos = dataSize;
        pos -= pos % blockBytes;
    }
    if (!setFilePos64(file, dataOff + pos)) { close(); return false; }
    landed = (double)pos / ((double)rateHz * (double)blockBytes);
    return true;
}

int WavDecoder::decode(float* outStereo, int maxFrames) {
    if (pos >= dataSize) return 0;
    uint64_t canFrames = (dataSize - pos) / blockBytes;
    if (canFrames == 0) return 0;
    int n = (int)std::min<uint64_t>((uint64_t)maxFrames, canFrames);
    std::vector<uint8_t> raw((size_t)n * blockBytes);
    DWORD got = 0;
    if (!ReadFile(file, raw.data(), (DWORD)raw.size(), &got, nullptr) || got == 0) return 0;
    n = (int)(got / blockBytes);
    if (n == 0) return 0;

    const int step = bits / 8;
    for (int i = 0; i < n; i++) {
        const uint8_t* s = raw.data() + (size_t)i * blockBytes;
        float l, r;
        if (ch == 1) {
            l = (fmtTag == 3) ? readF32(s) : pcmSample(s, bits);
            r = l;
        } else if (ch == 2) {
            l = (fmtTag == 3) ? readF32(s) : pcmSample(s, bits);
            r = (fmtTag == 3) ? readF32(s + 4) : pcmSample(s + step, bits);
        } else {
            // multichannel: average all channels to a mono-compatible stereo
            // pair (better than refusing the file outright)
            float sum = 0;
            for (int c = 0; c < ch; c++)
                sum += (fmtTag == 3) ? readF32(s + c * 4) : pcmSample(s + c * step, bits);
            l = r = sum / (float)ch;
        }
        outStereo[(size_t)i * 2] = l;
        outStereo[(size_t)i * 2 + 1] = r;
    }
    pos += (uint64_t)n * blockBytes;
    return n;
}

// =====================================================================
IDecoder* createDecoderForExt(const std::wstring& ext) {
    if (ext == L".mp3") return new Mp3Decoder();
    if (ext == L".wav" || ext == L".wave") return new WavDecoder();
    return nullptr;
}
