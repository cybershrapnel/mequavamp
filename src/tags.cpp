#include "tags.h"

// ---------- text decoding for ID3 frames ----------
static std::wstring decodeId3Text(const uint8_t* d, size_t n, int enc) {
    size_t end = n;
    if (enc == 1 || enc == 2) { // UTF-16 (LE / BE)
        for (size_t i = 0; i + 1 < n; i += 2)
            if (d[i] == 0 && d[i + 1] == 0) { end = i; break; }
    } else {
        for (size_t i = 0; i < n; i++)
            if (d[i] == 0) { end = i; break; }
    }
    if (enc == 0) { // ISO-8859-1
        std::wstring w;
        w.reserve(end);
        for (size_t i = 0; i < end; i++) w.push_back((wchar_t)(unsigned char)d[i]);
        return w;
    }
    if (enc == 3) // UTF-8
        return u8tow(std::string((const char*)d, end).c_str());

    // UTF-16: gather 16-bit units in file order, honour byte order
    std::vector<uint16_t> units;
    units.reserve(end / 2);
    for (size_t i = 0; i + 1 < end; i += 2) {
        uint16_t u;
        if (enc == 1) u = (uint16_t)(d[i] | (d[i + 1] << 8));        // LE
        else          u = (uint16_t)(d[i + 1] | (d[i] << 8));        // BE
        units.push_back(u);
    }
    size_t off = 0;
    if (units.size() >= 1 && units[0] == 0xFEFF) off = 1; // BOM
    std::wstring w;
    w.reserve(units.size() - off);
    for (size_t i = off; i < units.size(); i++) w.push_back((wchar_t)units[i]);
    return w;
}

static uint32_t synchsafe32(const uint8_t* d) {
    return ((uint32_t)(d[0] & 0x7F) << 21) | ((uint32_t)(d[1] & 0x7F) << 14) |
           ((uint32_t)(d[2] & 0x7F) << 7) | (uint32_t)(d[3] & 0x7F);
}
static uint32_t be32(const uint8_t* d) {
    return ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
}
static int leadingInt(const std::wstring& s) {
    size_t i = 0;
    while (i < s.size() && s[i] == L' ') i++;
    int v = 0; bool any = false;
    while (i < s.size() && s[i] >= L'0' && s[i] <= L'9') { v = v * 10 + (s[i] - L'0'); i++; any = true; }
    return any ? v : 0;
}
static bool validFrameId(const char* id, int len) {
    if (len <= 0) return false;
    if (id[0] < 'A' || id[0] > 'Z') return false;
    for (int i = 1; i < len; i++)
        if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9'))) return false;
    return true;
}

// Extract embedded cover art from an APIC (v2.3/2.4) or PIC (v2.2) frame
// payload. GDI+ sniffs the actual image format, so the MIME is informational.
static void extractImage(const std::vector<uint8_t>& p, int ver, MediaTags& t) {
    if (p.size() < 6) return;
    size_t i = 0;
    const int enc = p[i++];                 // text encoding
    std::string mime;
    if (ver == 2) {
        if (i + 4 > p.size()) return;
        char fmt[4] = {0};
        memcpy(fmt, &p[i], 3);              // 3-byte format code, e.g. "PNG"
        i += 3;
        mime = "image/";
        for (int k = 0; k < 3 && fmt[k]; k++)
            mime += (char)tolower((unsigned char)fmt[k]);
        i++;                                // picture type
    } else {
        size_t z = i;
        while (z < p.size() && p[z] != 0) z++;
        if (z >= p.size()) return;
        mime.assign((const char*)&p[i], z - i);
        i = z + 1;
        i++;                                // picture type
    }
    // description: null-terminated in the frame's text encoding
    if (enc == 1 || enc == 2) {             // UTF-16
        while (i + 1 < p.size()) {
            if (p[i] == 0 && p[i + 1] == 0) { i += 2; break; }
            i += 2;
        }
        if (i > p.size()) i = p.size();
    } else {
        while (i < p.size() && p[i] != 0) i++;
        if (i < p.size()) i++;
    }
    if (i < p.size() && p.size() - i > 16) { // the rest is the picture
        t.art.assign(p.begin() + (long)i, p.end());
        t.artMime = u8tow(mime.c_str());
    }
}

static bool readId3v2(HANDLE h, uint64_t fileSize, MediaTags& t) {
    if (fileSize < 10) return false;
    uint8_t head[10];
    DWORD got = 0;
    SetFilePointerEx(h, LARGE_INTEGER{0}, nullptr, FILE_BEGIN);
    if (!ReadFile(h, head, 10, &got, nullptr) || got != 10) return false;
    if (head[0] != 'I' || head[1] != 'D' || head[2] != '3') return false;
    int ver = head[3];
    if (ver < 2 || ver > 4) return false;
    uint32_t tagSize = synchsafe32(head + 6);
    if (tagSize > fileSize) tagSize = (uint32_t)(fileSize - 10);

    uint64_t pos = 10;
    uint64_t stop = 10 + tagSize;
    bool found = false;

    // extended header (v2.3 flag 0x40) - skip best-effort
    if ((ver == 3) && (head[5] & 0x40)) {
        uint8_t esz[4];
        if (ReadFile(h, esz, 4, &got, nullptr) && got == 4) {
            uint32_t sz = be32(esz);
            if (sz > 0 && sz < 65536) pos += sz; // size field excludes itself
        }
    }

    uint8_t frameHead[10];
    while (pos + 10 <= stop && pos + 10 <= fileSize) {
        setFilePos64(h, pos);
        if (!ReadFile(h, frameHead, ver == 2 ? 6 : 10, &got, nullptr) || got < (ver == 2 ? 6 : 10)) break;
        int idLen = (ver == 2) ? 3 : 4;
        char id[5] = {0};
        memcpy(id, frameHead, idLen);
        if (!validFrameId(id, idLen)) break;

        uint32_t fsz;
        if (ver == 2) fsz = ((uint32_t)frameHead[3] << 16) | ((uint32_t)frameHead[4] << 8) | frameHead[5];
        else if (ver == 4) fsz = synchsafe32(frameHead + 4);
        else fsz = be32(frameHead + 4);
        int headLen = (ver == 2) ? 6 : 10;
        if (fsz == 0 || fsz > 16 * 1024 * 1024) break;

        bool wantArt = (ver == 2 && !strcmp(id, "PIC")) ||
                       (ver != 2 && !strcmp(id, "APIC"));
        if (wantArt && fsz > 1 && t.art.empty()) {
            std::vector<uint8_t> payload(fsz);
            if (ReadFile(h, payload.data(), fsz, &got, nullptr) && got == fsz)
                extractImage(payload, ver, t);
        }

        bool isTrack = (ver == 2) ? !strcmp(id, "TRK") : !strcmp(id, "TRCK");
        bool isYear  = (ver == 2) ? !strcmp(id, "TYE") : !strcmp(id, "TYER");
        bool want = isTrack || isYear ||
            ((ver == 2) ? (!strcmp(id, "TP1") || !strcmp(id, "TI2") || !strcmp(id, "TAL"))
                        : (!strcmp(id, "TPE1") || !strcmp(id, "TIT2") || !strcmp(id, "TALB")));
        if (want && fsz > 1) {
            std::vector<uint8_t> payload(fsz);
            if (ReadFile(h, payload.data(), fsz, &got, nullptr) && got == fsz) {
                std::wstring txt = decodeId3Text(payload.data() + 1, fsz - 1, payload[0]);
                // trim
                while (!txt.empty() && (txt.back() == L'\0' || txt.back() == L' ')) txt.pop_back();
                if (!txt.empty()) {
                    found = true;
                    if (isTrack) t.track = leadingInt(txt);
                    else if (isYear) t.year = leadingInt(txt);
                    else if (ver == 2) {
                        if (!strcmp(id, "TP1")) t.artist = txt;
                        else if (!strcmp(id, "TI2")) t.title = txt;
                        else t.album = txt;
                    } else {
                        if (!strcmp(id, "TPE1")) t.artist = txt;
                        else if (!strcmp(id, "TIT2")) t.title = txt;
                        else t.album = txt;
                    }
                }
            }
        }
        pos += headLen + fsz;
    }
    return found;
}

static bool readId3v1(HANDLE h, uint64_t fileSize, MediaTags& t) {
    if (fileSize < 128) return false;
    uint8_t tag[128];
    DWORD got = 0;
    setFilePos64(h, fileSize - 128);
    if (!ReadFile(h, tag, 128, &got, nullptr) || got != 128) return false;
    if (tag[0] != 'T' || tag[1] != 'A' || tag[2] != 'G') return false;

    auto field = [&](int off, int len) {
        std::string s((const char*)tag + off, len);
        size_t z = s.find('\0');
        if (z != std::string::npos) s = s.substr(0, z);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\r')) s.pop_back();
        // latin-1 -> wide
        std::wstring w;
        w.reserve(s.size());
        for (char c : s) w.push_back((wchar_t)(unsigned char)c);
        return w;
    };
    t.title = field(3, 30);
    t.artist = field(33, 30);
    t.album = field(63, 30);
    t.year = leadingInt(field(93, 4));
    if (tag[125] != 0) t.track = tag[125];   // ID3v1.1 track byte
    return !t.title.empty() || !t.artist.empty();
}

bool readMediaTags(const std::wstring& path, MediaTags& out) {
    out = MediaTags();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint64_t fileSize = handleFileSize(h);
    bool v2 = readId3v2(h, fileSize, out);
    MediaTags v1;
    bool v1ok = readId3v1(h, fileSize, v1);
    CloseHandle(h);
    if (v1ok) { // v2 wins where present
        if (out.title.empty()) out.title = v1.title;
        if (out.artist.empty()) out.artist = v1.artist;
        if (out.album.empty()) out.album = v1.album;
    }
    out.has = v2 || v1ok;
    return out.has;
}

std::wstring displayNameFor(const std::wstring& path) {
    MediaTags t;
    if (readMediaTags(path, t) && (!t.title.empty() || !t.artist.empty())) {
        if (!t.title.empty()) {
            if (!t.artist.empty()) return t.artist + L" - " + t.title;
            return t.title;
        }
        return t.artist;
    }
    return baseNameNoExt(path);
}

// ---------------------------------------------------------------------
// ID3v2.3 writer — replaces any existing v2 tag, strips a trailing v1 tag,
// and preserves the audio bytes byte-for-byte. Written atomically (temp file
// + MoveFileEx replace) so a failure can never leave a half-written track.
// ---------------------------------------------------------------------
bool writeId3v23(const std::wstring& path, const std::wstring& title,
                 const std::wstring& artist, const std::wstring& album,
                 int track, int year,
                 const std::vector<uint8_t>* art, const std::wstring* artMime) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint64_t fileSize = handleFileSize(h);
    std::vector<uint8_t> data((size_t)fileSize);
    DWORD got = 0;
    bool readOk = (fileSize == 0) ||
                  (ReadFile(h, data.data(), (DWORD)fileSize, &got, nullptr) && got == fileSize);
    CloseHandle(h);
    if (!readOk) return false;

    // locate the audio: skip an existing ID3v2 tag (header + body + optional footer)
    uint64_t audioStart = 0;
    if (fileSize >= 10 && data[0] == 'I' && data[1] == 'D' && data[2] == '3') {
        uint8_t flags = data[5];
        uint32_t size = synchsafe32(&data[6]);
        uint64_t footprint = 10 + size + ((flags & 0x10) ? 10 : 0);
        audioStart = (footprint <= fileSize) ? footprint : fileSize;
    }
    // drop a trailing ID3v1 tag (last 128 bytes starting with "TAG")
    uint64_t audioEnd = fileSize;
    if (audioEnd >= audioStart + 128 &&
        data[(size_t)audioEnd - 128] == 'T' &&
        data[(size_t)audioEnd - 127] == 'A' &&
        data[(size_t)audioEnd - 126] == 'G')
        audioEnd -= 128;

    // build text frames: encoding 0x01 = UTF-16 with BOM (LE)
    std::vector<uint8_t> body;
    auto addText = [&](const char* id, const std::wstring& text) {
        if (text.empty()) return;
        std::vector<uint8_t> pl;
        pl.push_back(0x01);
        pl.push_back(0xFF); pl.push_back(0xFE);                 // BOM (UTF-16LE)
        const uint16_t* u = (const uint16_t*)text.c_str();      // wstring is UTF-16LE
        for (size_t i = 0; i < text.size(); i++) {
            pl.push_back((uint8_t)(u[i] & 0xFF));
            pl.push_back((uint8_t)((u[i] >> 8) & 0xFF));
        }
        body.push_back((uint8_t)id[0]); body.push_back((uint8_t)id[1]);
        body.push_back((uint8_t)id[2]); body.push_back((uint8_t)id[3]);
        uint32_t fsz = (uint32_t)pl.size();                     // v2.3 frame size: plain BE32
        body.push_back((uint8_t)(fsz >> 24)); body.push_back((uint8_t)(fsz >> 16));
        body.push_back((uint8_t)(fsz >> 8));  body.push_back((uint8_t)fsz);
        body.push_back(0x00); body.push_back(0x00);             // flags
        body.insert(body.end(), pl.begin(), pl.end());
    };
    addText("TIT2", title);
    addText("TPE1", artist);
    addText("TALB", album);
    if (track > 0) addText("TRCK", std::to_wstring(track));
    if (year  > 0) addText("TYER", std::to_wstring(year));

    // re-embed existing album art (APIC) so fixing tags never destroys cover art
    if (art && !art->empty()) {
        std::vector<uint8_t> pl;
        pl.push_back(0x00);                                  // encoding: ISO-8859-1
        std::string mime = wtou8(artMime ? *artMime : L"");
        if (mime.empty()) mime = "image/png";
        for (char c : mime) pl.push_back((uint8_t)c);
        pl.push_back(0x00);                                  // mime terminator
        pl.push_back(0x03);                                  // picture type: front cover
        pl.push_back(0x00);                                  // empty description
        pl.insert(pl.end(), art->begin(), art->end());
        body.push_back('A'); body.push_back('P'); body.push_back('I'); body.push_back('C');
        uint32_t fsz = (uint32_t)pl.size();
        body.push_back((uint8_t)(fsz >> 24)); body.push_back((uint8_t)(fsz >> 16));
        body.push_back((uint8_t)(fsz >> 8));  body.push_back((uint8_t)fsz);
        body.push_back(0x00); body.push_back(0x00);          // flags
        body.insert(body.end(), pl.begin(), pl.end());
    }

    std::vector<uint8_t> out;
    if (!body.empty()) {
        uint32_t bs = (uint32_t)body.size();                    // synchsafe tag size
        out.push_back('I'); out.push_back('D'); out.push_back('3');
        out.push_back(3); out.push_back(0); out.push_back(0);   // ver=3, rev=0, flags=0
        out.push_back((uint8_t)((bs >> 21) & 0x7F)); out.push_back((uint8_t)((bs >> 14) & 0x7F));
        out.push_back((uint8_t)((bs >> 7)  & 0x7F)); out.push_back((uint8_t)(bs & 0x7F));
        out.insert(out.end(), body.begin(), body.end());
    }
    out.insert(out.end(), data.begin() + (size_t)audioStart, data.begin() + (size_t)audioEnd);

    std::wstring tmp = path + L".mqtmp";
    HANDLE hw = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hw == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(hw, out.data(), (DWORD)out.size(), &wrote, nullptr);
    FlushFileBuffers(hw);
    CloseHandle(hw);
    if (!ok || wrote != out.size()) { DeleteFileW(tmp.c_str()); return false; }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}
