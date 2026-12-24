// Headless album-art verification: ID3 APIC parse -> GDI+ decode -> pixel
// render, plus proof the MP3 still decodes past the prepended tag.
#include "src/tags.h"
#include "src/art.h"
#include "src/decoders.h"
#include <cstdio>
#include <vector>

static int fails = 0;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", what);
    if (!ok) fails++;
}

int main() {
    setbuf(stdout, nullptr);
    const wchar_t* path = L"C:\\Users\\shrap\\mequavamp\\testart.mp3";

    // 1) MP3 still decodes past the ID3v2 tag
    {
        IDecoder* dec = createDecoderForExt(L".mp3");
        check(dec != nullptr, "decoder factory returns MP3 decoder");
        if (dec) {
            bool opened = dec->open(path, 0.0);
            check(opened, "MP3 opens past ID3v2 tag");
            if (opened) {
                std::vector<float> buf(1152 * 2);
                int n = dec->decode(buf.data(), 1152);
                check(n > 0, "MP3 decodes frames past ID3v2 tag");
                printf("  decoded %d frames, rate=%d dur=%.2f\n", n, dec->rate(), dec->duration());
            }
            dec->close();
            delete dec;
        }
    }

    // 2) APIC parse
    MediaTags t;
    bool has = readMediaTags(path, t);
    check(has, "readMediaTags returns true");
    check(t.title == L"Cover Test", "TIT2 parsed");
    check(t.artist == L"MEQUAVAMP", "TPE1 parsed");
    check(!t.art.empty(), "APIC art bytes extracted");
    printf("  art=%zu bytes mime=%s\n", t.art.size(),
           std::string(t.artMime.begin(), t.artMime.end()).c_str());
    check(t.artMime == L"image/png", "artMime = image/png");
    if (!t.art.empty()) {
        check(t.art[0] == 0x89 && t.art[1] == 'P' && t.art[2] == 'N' && t.art[3] == 'G',
              "art starts with PNG signature");
    }

    // 3) GDI+ decode + render
    if (!artGdiplusStartup()) { check(false, "GdiplusStartup"); return 1; }
    ArtImage art;
    check(art.loadFromMemory(t.art), "ArtImage loads PNG from memory");
    check(art.valid(), "ArtImage valid");
    check(art.width() == 120 && art.height() == 120, "dimensions 120x120");

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 240, 240);
    HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
    RECT fillr = { 0, 0, 240, 240 };
    FillRect(mem, &fillr, (HBRUSH)GetStockObject(BLACK_BRUSH));
    art.drawFit(mem, 0, 0, 240, 240);  // scale 120->240 (2x)

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 240;
    bi.bmiHeader.biHeight = -240; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> px(240 * 240 * 3, 0);
    int lines = GetDIBits(mem, bmp, 0, 240, px.data(), &bi, DIB_RGB_COLORS);
    check(lines == 240, "GetDIBits readback");

    int white = 0, blood = 0, black = 0;
    for (int i = 0; i < 240 * 240; i++) {
        unsigned char b = px[i * 3], g = px[i * 3 + 1], r = px[i * 3 + 2];
        if (r > 200 && g > 190 && b > 190) white++;
        else if (r > 30 && r < 70 && g < 30 && b < 35) blood++;
        else if (r < 12 && g < 12 && b < 12) black++;
    }
    printf("  pixels: white(fangs)=%d blood(bg)=%d black(unpainted)=%d\n", white, blood, black);
    check(white > 500, "white fangs rendered");
    check(blood > 5000, "blood-red background rendered");
    check(black < 240 * 240 * 0.15, "art covers the canvas (scale-to-fit)");

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    art.clear();
    artGdiplusShutdown();

    printf("\n=== %s (%d failure%s) ===\n", fails ? "FAILURES" : "ALL ART TESTS PASSED",
           fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
