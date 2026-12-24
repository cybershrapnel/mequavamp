// MEQUAVAMP - embedded cover-art holder (GDI+ decode, scale-to-fit draw)
#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <vector>
#include <cstdint>

class ArtImage {
public:
    ArtImage() = default;
    ~ArtImage();
    ArtImage(const ArtImage&) = delete;
    ArtImage& operator=(const ArtImage&) = delete;

    bool loadFromMemory(const std::vector<uint8_t>& data);
    void clear();
    bool valid() const;
    int width() const;
    int height() const;
    void drawFit(HDC dc, int x, int y, int w, int h); // scale-to-fit, centered

private:
    Gdiplus::Image* img_ = nullptr;
    IStream* stream_ = nullptr; // kept alive for the image's lifetime
};

bool artGdiplusStartup();
void artGdiplusShutdown();
