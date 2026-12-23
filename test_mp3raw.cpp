// Raw minimp3 whole-file decode — isolate decoder behavior from buffer mgmt
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#include "minimp3/minimp3.h"
#include <cstdio>
#include <vector>
#include <cstring>

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "testtone.mp3";
    FILE* f = fopen(path, "rb");
    if (!f) { printf("no file\n"); return 1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> data(sz);
    fread(data.data(), 1, sz, f);
    fclose(f);
    printf("file %ld bytes\n", sz);

    long startPos = argc > 2 ? atol(argv[2]) : 0;
    mp3dec_t dec;
    mp3dec_init(&dec);
    long pos = startPos;
    long long totalSamples = 0;
    int frameCount = 0;
    int zeroCount = 0;
    std::vector<float> pcm(1152 * 2);
    while (pos + 4 < sz) {
        mp3dec_frame_info_t info;
        memset(&info, 0, sizeof(info));
        int ns = mp3dec_decode_frame(&dec, data.data() + pos, (int)(sz - pos), pcm.data(), &info);
        if (ns > 0) {
            frameCount++;
            totalSamples += ns;
            if (frameCount % 50 == 0 || frameCount <= 3)
                printf("frame %d: ns=%d fb=%d fo=%d hz=%d br=%d ch=%d pos=%ld\n",
                       frameCount, ns, info.frame_bytes, info.frame_offset, info.hz, info.bitrate_kbps, info.channels, pos);
            pos += info.frame_bytes;
        } else {
            zeroCount++;
            if (zeroCount <= 5 || zeroCount % 50 == 0)
                printf("ZERO at pos=%ld: fb=%d fo=%d\n", pos, info.frame_bytes, info.frame_offset);
            if (info.frame_bytes <= 0) { printf("stuck at %ld\n", pos); break; }
            pos += info.frame_bytes;
        }
        if (frameCount > 100000) break;
    }
    printf("DONE: frames=%d zeros=%d samples=%lld (%.3f s @44100) finalpos=%ld/%ld\n",
           frameCount, zeroCount, totalSamples, totalSamples / 44100.0, pos, sz);
    return 0;
}
