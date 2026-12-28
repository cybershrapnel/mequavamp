// MEQUAVAMP - model downloader implementation (WinHTTP)
#include "dl.h"          // windows.h first — winhttp.h needs the base types
#include <winhttp.h>
#include "json.h"
#include "common.h"
#include <vector>
#include <utility>
#include <cstdio>
#include <cstring>

namespace dl {
namespace {

bool cancelled(HANDLE cancel) {
    return cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0;
}

long long fileSizeOf(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz;
    long long r = -1;
    if (GetFileSizeEx(f, &sz)) r = sz.QuadPart;
    CloseHandle(f);
    return r;
}

// Generic GET returning the body (for JSON API calls).
bool httpGetText(const std::wstring& url, std::string& out, std::wstring* err) {
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {}, query[256] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    uc.lpszExtraInfo = query; uc.dwExtraInfoLength = 256;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { if (err) *err = L"bad url"; return false; }
    std::wstring obj = query[0] ? (std::wstring(path) + query) : std::wstring(path);
    HINTERNET session = WinHttpOpen(L"MEQUAVAMP/2.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { if (err) *err = L"WinHttpOpen failed"; return false; }
    WinHttpSetTimeouts(session, 15000, 30000, 60000, 60000);
    bool ok = false;
    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    if (connect) {
        HINTERNET request = WinHttpOpenRequest(connect, L"GET", obj.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (request) {
            if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr)) {
                DWORD status = 0; DWORD size = sizeof(status);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    char buf[8192];
                    DWORD got = 0;
                    while (WinHttpReadData(request, buf, sizeof(buf), &got) && got > 0)
                        out.append(buf, got);
                    ok = true;
                } else if (err) {
                    *err = L"HTTP " + std::to_wstring(status);
                }
            } else if (err) {
                *err = L"request failed (" + std::to_wstring(GetLastError()) + L")";
            }
            WinHttpCloseHandle(request);
        }
        WinHttpCloseHandle(connect);
    } else if (err) {
        *err = L"connect failed";
    }
    WinHttpCloseHandle(session);
    return ok;
}

bool isJunk(const std::wstring& name) {
    if (name == L".gitattributes" || name == L".gitignore" || name == L"README.md") return true;
    if (name.size() > 3 && name.substr(name.size() - 3) == L".md") return true;
    return false;
}

std::wstring toSlash(std::wstring s) {
    for (auto& c : s) if (c == L'\\') c = L'/';
    return s;
}

}  // namespace

std::wstring msUrl(const std::wstring& repo, const std::wstring& path) {
    return L"https://modelscope.cn/models/" + repo + L"/resolve/master/" + toSlash(path);
}
std::wstring hfUrl(const std::wstring& repo, const std::wstring& path) {
    return L"https://huggingface.co/" + repo + L"/resolve/main/" + toSlash(path);
}

bool enumerateModelScope(const std::wstring& repo, std::vector<FileItem>& out) {
    std::string body;
    std::wstring err;
    if (!httpGetText(L"https://modelscope.cn/api/v1/models/" + repo +
                     L"/repo/files?Recursive=true", body, &err))
        return false;
    mj::Ptr v; std::string perr;
    if (!mj::parse(body, v, perr) || !v || !v->isObj()) return false;
    const mj::Ptr* data = v->find("Data");
    if (!data || !(*data)->isObj()) return false;
    const mj::Ptr* files = (*data)->find("Files");
    if (!files || !(*files)->isArr()) return false;
    for (size_t i = 0; i < (*files)->arr.size(); i++) {
        mj::Ptr f = (*files)->getItem(i);
        if (!f || !f->isObj()) continue;
        if (f->getS("Type") != "blob") continue;
        std::wstring p = u8tow(f->getS("Path").c_str());
        for (auto& c : p) if (c == L'/') c = L'\\';
        out.push_back({ p, (long long)f->getN("Size") });
    }
    return !out.empty();
}

bool enumerateHF(const std::wstring& repo, std::vector<FileItem>& out) {
    std::string body;
    std::wstring err;
    if (!httpGetText(L"https://huggingface.co/api/models/" + repo +
                     L"/tree/main?recursive=true", body, &err))
        return false;
    mj::Ptr v; std::string perr;
    if (!mj::parse(body, v, perr) || !v || !v->isArr()) return false;
    for (size_t i = 0; i < v->arr.size(); i++) {
        mj::Ptr f = v->getItem(i);
        if (!f || !f->isObj()) continue;
        if (f->getS("type") != "file") continue;
        std::wstring p = u8tow(f->getS("path").c_str());
        for (auto& c : p) if (c == L'/') c = L'\\';
        out.push_back({ p, (long long)f->getN("size") });
    }
    return !out.empty();
}

bool getFile(const std::wstring& url, const std::wstring& localPath,
             std::function<void(long long, long long)> progress,
             HANDLE cancel, std::wstring* err) {
    long long existing = 0;
    if (GetFileAttributesW(localPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        long long sz = fileSizeOf(localPath);
        if (sz > 0) existing = sz;
    }
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { if (err) *err = L"bad url"; return false; }

    HINTERNET session = WinHttpOpen(L"MEQUAVAMP/2.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { if (err) *err = L"WinHttpOpen failed"; return false; }
    WinHttpSetTimeouts(session, 15000, 30000, 120000, 120000);
    bool ok = false;
    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET request = connect
        ? WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
        : nullptr;
    if (request) {
        if (existing > 0) {
            std::wstring hdr = L"Range: bytes=" + std::to_wstring(existing) + L"-\r\n";
            WinHttpAddRequestHeaders(request, hdr.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
        }
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0; DWORD size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            if (status != 200 && status != 206) {
                if (err) *err = L"HTTP " + std::to_wstring(status);
            } else {
                long long writeAt = (status == 206) ? existing : 0;
                long long total = 0;
                wchar_t clen[64] = {};
                DWORD cs = sizeof(clen);
                if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH,
                                        WINHTTP_HEADER_NAME_BY_INDEX, clen, &cs,
                                        WINHTTP_NO_HEADER_INDEX))
                    total = _wtoi64(clen) + writeAt;
                // Content-Range (206) carries the TRUE total; some CDNs drop the
                // Range header on redirect, so prefer it when present.
                wchar_t crange[128] = {};
                DWORD crs = sizeof(crange);
                if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_RANGE,
                                        WINHTTP_HEADER_NAME_BY_INDEX, crange, &crs,
                                        WINHTTP_NO_HEADER_INDEX)) {
                    std::wstring cr = crange;
                    size_t slash = cr.rfind(L'/');
                    if (slash != std::wstring::npos && slash + 1 < cr.size()) {
                        long long t2 = _wtoi64(cr.c_str() + slash + 1);
                        if (t2 > 0) total = t2;
                    }
                }
                HANDLE f = CreateFileW(localPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                       writeAt > 0 ? OPEN_EXISTING : CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                if (f == INVALID_HANDLE_VALUE) {
                    if (err) *err = L"create failed (" + std::to_wstring(GetLastError()) + L")";
                } else {
                    if (writeAt > 0) SetFilePointer(f, writeAt, nullptr, FILE_BEGIN);
                    std::vector<char> buf(65536);
                    long long done = writeAt;
                    while (!cancelled(cancel)) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(request, &avail)) break;  // end or error
                        if (avail == 0) break;
                        DWORD want = avail < (DWORD)buf.size() ? avail : (DWORD)buf.size();
                        DWORD got = 0;
                        if (!WinHttpReadData(request, buf.data(), want, &got) || got == 0) break;
                        DWORD wrote = 0;
                        if (!WriteFile(f, buf.data(), got, &wrote, nullptr) || wrote != got) break;
                        done += got;
                        if (progress) progress(done, total);
                    }
                    CloseHandle(f);
                    if (cancelled(cancel)) {
                        if (err) *err = L"cancelled";  // partial kept for resume
                    } else if (total > 0 && done < total) {
                        if (err) *err = L"incomplete " + std::to_wstring(done) + L"/" +
                                          std::to_wstring(total);
                    } else {
                        ok = true;
                    }
                    // A resume that did not complete means the server/CDN ignored
                    // the Range header: drop the partial and retry from scratch.
                    if (!ok && err && err->find(L"incomplete") == 0 && existing > 0) {
                        DeleteFileW(localPath.c_str());
                        WinHttpCloseHandle(request);
                        request = nullptr;
                        err->clear();
                        bool retry = getFile(url, localPath, progress, cancel, err);
                        WinHttpCloseHandle(connect);
                        WinHttpCloseHandle(session);
                        return retry;
                    }
                }
            }
        } else if (err) {
            *err = L"send/recv failed (" + std::to_wstring(GetLastError()) + L")";
        }
        WinHttpCloseHandle(request);
    } else if (err) {
        *err = L"open request failed";
    }
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok;
}

bool downloadComponent(const std::wstring& modelsDir, const std::wstring& component,
                       const std::wstring& repo, const std::wstring& repoSubdir,
                       const std::vector<std::wstring>& fallbackFiles,
                       ProgressFn progress, HANDLE cancel, std::wstring* err) {
    // Flat layout: an EMPTY component name puts the files directly under
    // modelsDir (the ONNX internal-engine set must land at the onnx-community
    // root — the kernel reads dit/, encoders/, vae/ straight from there, not
    // from a component-named subfolder).
    std::wstring dir = component.empty() ? modelsDir : (modelsDir + L"\\" + component);
    CreateDirectoryW(modelsDir.c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);

    // 1) file list: the manifest is AUTHORITATIVE (exactly the files the
    //    worker loads — the repos carry extra diffusers-format files and
    //    pointer entries that 404). Enumeration only enriches sizes, or
    //    supplies the list when no manifest was given.
    std::vector<std::pair<std::wstring, long long>> files;  // relpath, expected size (-1 unknown)
    if (!fallbackFiles.empty())
        for (auto& f : fallbackFiles) files.push_back({ f, -1 });
    std::vector<FileItem> items;
    bool haveEnum = enumerateModelScope(repo, items);
    if (!haveEnum) haveEnum = enumerateHF(repo, items);
    std::wstring prefix = repoSubdir.empty() ? std::wstring() : repoSubdir + L"\\";
    if (!files.empty()) {
        if (haveEnum) {
            for (auto& fe : files) {
                std::wstring full = prefix + fe.first;
                for (auto& it : items)
                    if (!_wcsicmp(it.path.c_str(), full.c_str())) { fe.second = it.size; break; }
            }
        }
    } else if (haveEnum) {
        for (auto& it : items) {
            std::wstring pth = it.path;
            if (!prefix.empty()) {
                if (pth.size() <= prefix.size() ||
                    !_wcsnicmp(pth.c_str(), prefix.c_str(), (int)prefix.size()))
                    continue;
                pth = pth.substr(prefix.size());
            }
            if (isJunk(pth.substr(pth.find_last_of(L'\\') + 1))) continue;
            files.push_back({ pth, it.size });
        }
    }
    if (files.empty()) { if (err) *err = L"no files found for " + component; return false; }

    // 2) prefix sums for progress (expected sizes; unknown -> actual when present)
    std::vector<long long> acc(files.size() + 1, 0);
    long long bytesTotal = 0;
    for (size_t i = 0; i < files.size(); i++) {
        long long sz = files[i].second;
        if (sz < 0) {
            long long have = fileSizeOf(dir + L"\\" + files[i].first);
            sz = have > 0 ? have : 0;
        }
        bytesTotal += sz;
        acc[i + 1] = acc[i] + sz;
    }

    // 3) download each missing file (MS first, HF fallback, 416 -> fresh retry)
    for (size_t i = 0; i < files.size(); i++) {
        if (cancelled(cancel)) { if (err) *err = L"cancelled"; return false; }
        const std::wstring& rel = files[i].first;
        std::wstring target = dir + L"\\" + rel;
        size_t slash = rel.find_last_of(L'\\');
        if (slash != std::wstring::npos)
            CreateDirectoryW((dir + L"\\" + rel.substr(0, slash)).c_str(), nullptr);

        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
            long long have = fileSizeOf(target);
            if ((files[i].second > 0 && have == files[i].second) ||
                (files[i].second < 0 && have > 0))
                continue;  // already complete
        }
        auto report = [&](long long d, long long) {
            if (progress) {
                CompProgress cp;
                cp.fileIdx = (int)i + 1;
                cp.fileCount = (int)files.size();
                cp.bytesDone = acc[i] + d;
                cp.bytesTotal = bytesTotal;
                cp.currentFile = rel;
                progress(cp);
            }
        };
        report(0, 0);
        std::wstring repoPath = repoSubdir.empty() ? rel : repoSubdir + L"\\" + rel;
        std::wstring e1, e2;
        bool got = getFile(msUrl(repo, repoPath), target, report, cancel, &e1);
        if (!got && !cancelled(cancel)) {
            got = getFile(hfUrl(repo, repoPath), target, report, cancel, &e2);
        }
        if (!got && !cancelled(cancel) && e1.find(L"416") != std::wstring::npos) {
            DeleteFileW(target.c_str());  // stale/partial larger than server file
            got = getFile(msUrl(repo, repoPath), target, report, cancel, &e1);
        }
        if (!got) {
            if (err) *err = component + L"\\" + rel + L": " + (e1.empty() ? e2 : e1);
            return false;
        }
    }

    // 4) final verification
    for (auto& fe : files) {
        if (fe.second > 0) {
            long long have = fileSizeOf(dir + L"\\" + fe.first);
            if (have != fe.second) {
                if (err) *err = component + L"\\" + fe.first + L": size mismatch";
                return false;
            }
        }
    }
    return true;
}

bool componentPresent(const std::wstring& modelsDir, const std::wstring& component) {
    std::wstring pat = modelsDir + L"\\" + component + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return true;  // the wildcard matched at least one entry
}

const std::vector<Component>& fastSet() {
    static const std::vector<Component> s = {
        { L"acestep-v15-turbo", L"ACE-Step/Ace-Step1.5", L"acestep-v15-turbo",
          { L"config.json", L"configuration_acestep_v15.py", L"model.safetensors",
            L"modeling_acestep_v15_turbo.py", L"silence_latent.pt" } },
        { L"acestep-5Hz-lm-1.7B", L"ACE-Step/Ace-Step1.5", L"acestep-5Hz-lm-1.7B",
          { L"added_tokens.json", L"chat_template.jinja", L"config.json", L"merges.txt",
            L"model.safetensors", L"special_tokens_map.json", L"tokenizer.json",
            L"tokenizer_config.json", L"vocab.json" } },
        { L"vae", L"ACE-Step/Ace-Step1.5", L"vae",
          { L"config.json", L"diffusion_pytorch_model.safetensors" } },
        { L"Qwen3-Embedding-0.6B", L"ACE-Step/Ace-Step1.5", L"Qwen3-Embedding-0.6B",
          { L"added_tokens.json", L"chat_template.jinja", L"config.json", L"merges.txt",
            L"model.safetensors", L"special_tokens_map.json", L"tokenizer.json",
            L"tokenizer_config.json", L"vocab.json" } },
    };
    return s;
}

const std::vector<Component>& qualityExtra() {
    static const std::vector<Component> s = {
        { L"acestep-v15-xl-turbo", L"ACE-Step/Ace-Step1.5", L"acestep-v15-xl-turbo",
          { L"config.json", L"configuration_acestep_v15.py",
            L"model-00001-of-00004.safetensors", L"model-00002-of-00004.safetensors",
            L"model-00003-of-00004.safetensors", L"model-00004-of-00004.safetensors",
            L"model.safetensors.index.json", L"modeling_acestep_v15_xl_turbo.py",
            L"silence_latent.pt" } },
    };
    return s;
}

const std::vector<Component>& optionalLMs() {
    static const std::vector<Component> s = {
        { L"acestep-5Hz-lm-0.6B", L"ACE-Step/acestep-5Hz-lm-0.6B", L"",
          { L"added_tokens.json", L"chat_template.jinja", L"config.json", L"merges.txt",
            L"model.safetensors", L"special_tokens_map.json", L"tokenizer.json",
            L"tokenizer_config.json", L"vocab.json" } },
        { L"acestep-5Hz-lm-4B", L"ACE-Step/acestep-5Hz-lm-4B", L"",
          { L"added_tokens.json", L"chat_template.jinja", L"config.json", L"merges.txt",
            L"model-00001-of-00002.safetensors", L"model-00002-of-00002.safetensors",
            L"model.safetensors.index.json", L"special_tokens_map.json",
            L"tokenizer.json", L"tokenizer_config.json", L"vocab.json" } },
    };
    return s;
}

const std::vector<Component>& onnxSet() {
    static const std::vector<Component> s = {
        { L"onnx-internal-engine", L"julianvolodia/ace-step-1.5-onnx", L"",
          { L"dit/fp32/dit_step.onnx", L"dit/fp32/dit_step.data",
            L"lm/lm5hz_v2_wonly8.onnx",
            L"lm/lm5hz_v2_wonly8_part00.data",
            L"lm/lm5hz_v2_wonly8_part01.data",
            L"lm/lm5hz_v2_wonly8_part02.data",
            L"lm/hints_5hz_to_25hz.onnx",
            L"encoders/qwen3_embedding.onnx", L"encoders/qwen3_embedding.data",
            L"encoders/condition_encoder_int8.onnx",
            L"encoders/condition_encoder_int8.onnx.data",
            L"vae/vae_decoder.onnx",
            L"tokenizer/tokenizer.json", L"tokenizer/tokenizer_config.json",
            L"lm/tokenizer/tokenizer.json", L"lm/tokenizer/tokenizer_config.json",
            L"lm/tokenizer/chat_template.jinja" } },
    };
    return s;
}

}  // namespace dl
