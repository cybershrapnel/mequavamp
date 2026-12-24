#include "art.h"

static ULONG_PTR g_artGpToken = 0;
static bool g_artGpReady = false;

bool artGdiplusStartup() {
    if (g_artGpReady) return true;
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::Status s = Gdiplus::GdiplusStartup(&g_artGpToken, &input, nullptr);
    g_artGpReady = (s == Gdiplus::Ok);
    return g_artGpReady;
}

void artGdiplusShutdown() {
    if (g_artGpReady && g_artGpToken) {
        Gdiplus::GdiplusShutdown(g_artGpToken);
        g_artGpToken = 0;
    }
    g_artGpReady = false;
}

ArtImage::~ArtImage() { clear(); }

void ArtImage::clear() {
    if (img_) { delete img_; img_ = nullptr; }
    if (stream_) { stream_->Release(); stream_ = nullptr; } // frees the HGLOBAL
}

bool ArtImage::loadFromMemory(const std::vector<uint8_t>& data) {
    clear();
    if (data.empty() || !g_artGpReady) return false;

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (!hmem) return false;
    void* pv = GlobalLock(hmem);
    if (!pv) { GlobalFree(hmem); return false; }
    memcpy(pv, data.data(), data.size());
    GlobalUnlock(hmem);

    // fDeleteMemory=TRUE: releasing the stream frees hmem.
    if (FAILED(CreateStreamOnHGlobal(hmem, TRUE, &stream_)) || !stream_) {
        GlobalFree(hmem);
        stream_ = nullptr;
        return false;
    }
    img_ = new Gdiplus::Image(stream_);
    if (!img_ || img_->GetLastStatus() != Gdiplus::Ok) {
        clear();
        return false;
    }
    return true;
}

bool ArtImage::valid() const {
    return img_ != nullptr && img_->GetLastStatus() == Gdiplus::Ok;
}

int ArtImage::width() const { return valid() ? (int)img_->GetWidth() : 0; }
int ArtImage::height() const { return valid() ? (int)img_->GetHeight() : 0; }

void ArtImage::drawFit(HDC dc, int x, int y, int w, int h) {
    if (!valid() || w <= 0 || h <= 0) return;
    const int iw = width(), ih = height();
    if (iw <= 0 || ih <= 0) return;
    double scale = (double)w / (double)iw;
    const double sh = (double)h / (double)ih;
    if (sh < scale) scale = sh;
    const int dw = (int)(iw * scale + 0.5);
    const int dh = (int)(ih * scale + 0.5);
    const int dx = x + (w - dw) / 2;
    const int dy = y + (h - dh) / 2;

    Gdiplus::Graphics g(dc);
    if (g.GetLastStatus() != Gdiplus::Ok) return;
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.DrawImage(img_, Gdiplus::Rect(dx, dy, dw, dh));
}
