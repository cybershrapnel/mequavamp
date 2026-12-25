// test_dl: downloader harness (console). g++ -std=gnu++17 test_dl.cpp src/dl.cpp -o test_dl.exe -lwinhttp
#include "src/dl.h"
#include "src/common.h"
#include <cstdio>
#include <cwchar>

static long long fsize(const std::wstring& p) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz; long long r = -1;
    if (GetFileSizeEx(f, &sz)) r = sz.QuadPart;
    CloseHandle(f);
    return r;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    int fails = 0;
    const std::wstring tmp =
        L"C:\\Users\\shrap\\AppData\\Local\\hermes\\profiles\\nvidiaapi\\cache\\scratch\\dltest";
    CreateDirectoryW(tmp.c_str(), nullptr);

    // 1. ModelScope enumeration
    std::vector<dl::FileItem> items;
    bool ok = dl::enumerateModelScope(L"ACE-Step/Ace-Step1.5", items);
    printf("1. enumerate MS: %d, %zu files\n", ok, items.size());
    if (!ok || items.empty()) fails++;
    int turbo = 0;
    for (auto& it : items)
        if (it.path.rfind(L"acestep-v15-turbo\\", 0) == 0) turbo++;
    printf("   turbo-prefixed files: %d\n", turbo);
    if (turbo < 3) fails++;
    for (size_t i = 0; i < items.size() && i < 4; i++)
        wprintf(L"   %s  %lld\n", items[i].path.c_str(), items[i].size);

    // 2. small file download
    std::wstring cfg = tmp + L"\\config.json";
    DeleteFileW(cfg.c_str());
    std::wstring err;
    ok = dl::getFile(dl::msUrl(L"ACE-Step/Ace-Step1.5", L"acestep-v15-turbo/config.json"),
                     cfg, nullptr, nullptr, &err);
    long long sz = fsize(cfg);
    printf("2. download config: %d size=%lld err=%s\n", ok, sz, wtou8(err).c_str());
    if (!ok || sz < 100) fails++;

    // 3. resume: truncate to half, re-download (expect 206 append)
    if (sz > 200) {
        HANDLE f = CreateFileW(cfg.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        SetEndOfFile(f ? f : nullptr);
        SetFilePointer(f, sz / 2, nullptr, FILE_BEGIN);
        SetEndOfFile(f);
        CloseHandle(f);
        long long half = fsize(cfg);
        err.clear();
        ok = dl::getFile(dl::msUrl(L"ACE-Step/Ace-Step1.5", L"acestep-v15-turbo/config.json"),
                         cfg, nullptr, nullptr, &err);
        long long sz2 = fsize(cfg);
        printf("3. resume: half=%lld -> %d size=%lld err=%s\n", half, ok, sz2, wtou8(err).c_str());
        if (!ok || sz2 != sz) fails++;
    }

    // 4. HF enumeration (may be gated — informational)
    std::vector<dl::FileItem> items2;
    ok = dl::enumerateHF(L"ACE-Step/Ace-Step1.5", items2);
    printf("4. enumerate HF: %d, %zu files\n", ok, items2.size());

    // 5. component presence against the real J: models dir
    printf("5. present turbo: %d, present vae: %d, present nope: %d\n",
           dl::componentPresent(L"J:\\AceStep\\models", L"acestep-v15-turbo"),
           dl::componentPresent(L"J:\\AceStep\\models", L"vae"),
           dl::componentPresent(L"J:\\AceStep\\models", L"nope"));

    // 6. one real component download end-to-end (vae — small), using the
    //    production fastSet() manifest exactly like the Studio wizard will
    err.clear();
    std::wstring mdir = tmp + L"\\models";
    const dl::Component* vaeC = nullptr;
    for (auto& c : dl::fastSet()) if (c.name == L"vae") vaeC = &c;
    if (!vaeC) { printf("6. vae component missing from fastSet!\n"); fails++; }
    ok = vaeC && dl::downloadComponent(mdir, vaeC->name, vaeC->repo, vaeC->subdir, vaeC->files,
                               [&](const dl::CompProgress& cp) {
                                   static long long last = -1;
                                   if (cp.bytesTotal > 0 &&
                                       (cp.bytesDone * 20 / cp.bytesTotal) != last) {
                                       last = cp.bytesDone * 20 / cp.bytesTotal;
                                       printf("   vae %lld%% file %d/%d %s\n",
                                              cp.bytesDone * 100 / cp.bytesTotal,
                                              cp.fileIdx, cp.fileCount,
                                              wtou8(cp.currentFile).c_str());
                                   }
                               },
                               nullptr, &err);
    printf("6. download vae component: %d err=%s\n", ok, wtou8(err).c_str());
    printf("   vae files: %s\n",
           dl::componentPresent(mdir, L"vae") ? "present" : "MISSING");
    if (!ok) fails++;

    printf("=== test_dl: %s (%d fails) ===\n", fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
