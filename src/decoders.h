// MEQUAVAMP - decoder interface (MP3 via minimp3, WAV native)
#pragma once
#include "common.h"

// Decoders emit stereo float32 interleaved. decode() returns the number of
// stereo FRAMES produced (0 = end of stream).
struct IDecoder {
    virtual ~IDecoder() {}
    virtual bool open(const std::wstring& path, double startSec) = 0;
    virtual int decode(float* outStereo, int maxFrames) = 0;
    virtual double duration() const = 0;
    virtual int rate() const = 0;
    virtual int srcChannels() const = 0;
    virtual const wchar_t* codec() const = 0;
    virtual int bitrateKbps() const { return 0; }
    // Where open(path, startSec) actually landed, in seconds from track start
    // (byte-estimate seeks land approximately; the correction is forward-only).
    virtual double landedSec() const { return 0.0; }
    virtual void close() = 0;
};

// ext is lowercase-with-dot, e.g. L".mp3". Returns nullptr for unknown types.
IDecoder* createDecoderForExt(const std::wstring& ext);
