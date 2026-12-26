// MEQUAVAMP - model downloader (WinHTTP, resume + progress + cancel)
// Self-sufficiency: first run asks for a model folder, then downloads the
// ACE-Step components. Sources: ModelScope (no auth) primary, HuggingFace
// fallback, hardcoded manifest as last resort. Repo mapping mirrors the
// ACE-Step repo's own acestep/api/model_download.py.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <string>
#include <vector>
#include <functional>
#include <windows.h>

namespace dl {

struct FileItem { std::wstring path; long long size; };

struct CompProgress {
    int fileIdx = 0;           // 1-based current file
    int fileCount = 0;
    long long bytesDone = 0;   // across all files
    long long bytesTotal = 0;
    std::wstring currentFile;
};
using ProgressFn = std::function<void(const CompProgress&)>;

std::wstring msUrl(const std::wstring& repo, const std::wstring& path);
std::wstring hfUrl(const std::wstring& repo, const std::wstring& path);

// Enumerate a repo's blob files. ModelScope API needs no auth; the HF tree
// API can fail on gated repos — both return false on failure.
bool enumerateModelScope(const std::wstring& repo, std::vector<FileItem>& out);
bool enumerateHF(const std::wstring& repo, std::vector<FileItem>& out);

// Single file with byte-range resume. progress(done, total) per chunk.
// cancel: event signaled -> abort (partial file kept for resume).
bool getFile(const std::wstring& url, const std::wstring& localPath,
             std::function<void(long long, long long)> progress,
             HANDLE cancel, std::wstring* err);

// One component. repoSubdir: component folder inside the repo ("" = root).
// Enumeration order: ModelScope -> HF -> fallbackFiles. Existing files with
// matching size are skipped (resume-safe across runs).
bool downloadComponent(const std::wstring& modelsDir, const std::wstring& component,
                       const std::wstring& repo, const std::wstring& repoSubdir,
                       const std::vector<std::wstring>& fallbackFiles,
                       ProgressFn progress, HANDLE cancel, std::wstring* err);

bool componentPresent(const std::wstring& modelsDir, const std::wstring& component);

struct Component {
    std::wstring name;             // directory name under the models folder
    std::wstring repo;             // HF/MS repo id
    std::wstring subdir;           // folder inside the repo ("" = repo root)
    std::vector<std::wstring> files;  // fallback file list (repo-relative to subdir)
};

// The fast (2B) generation set: DiT + LM + VAE + text encoder.
const std::vector<Component>& fastSet();
// Extra for the quality (4B) tier: the XL DiT (~19GB).
const std::vector<Component>& qualityExtra();
// Optional alternate LM sizes.
const std::vector<Component>& optionalLMs();

// The internal C++ engine set (~14 GB): the community ONNX exports of the
// whole ACE-Step pipeline (fp32 DiT step, wonly8 LM step, hints graph,
// Qwen3-Embedding + int8 condition encoder, VAE decoder, tokenizers).
// Repo is HF-only (not on ModelScope) — enumeration falls back to the
// manifest with sizes from Content-Range.
const std::vector<Component>& onnxSet();

}  // namespace dl
