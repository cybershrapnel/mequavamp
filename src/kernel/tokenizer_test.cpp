// MEQUAVAMP - tokenizer equivalence harness.
// usage: tokenizer_test.exe <tokenizer.json> <refs.json> [mergeVariant]
// refs.json: [{"text": ..., "ids": [...]}, ...] produced by gen_refs.py
// (HF transformers AutoTokenizer). Reports per-case match + first-divergence
// details; exit 0 only when every case matches.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "kernel/tokenizer.h"
#include "json.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static std::string readFile(const char* path) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return "";
    std::string s;
    char buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), fp)) > 0) s.append(buf, r);
    fclose(fp);
    return s;
}

static std::wstring u8towLocal(const std::string& u8) {
    if (u8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), (int)u8.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), (int)u8.size(), &w[0], n);
    return w;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("usage: tokenizer_test.exe <tokenizer.json> <refs.json> [mergeVariant]\n");
        return 2;
    }
    if (argc > 3) kernel::Tokenizer::setMergeVariant(atoi(argv[3]));

    kernel::Tokenizer tok;
    std::string err;
    std::wstring tj = u8towLocal(argv[1]);
    if (!tok.load(tj, &err)) {
        printf("LOAD FAILED: %s\n", err.c_str());
        return 2;
    }
    printf("tokenizer loaded: vocab=%zu merges=%zu eos=%d variant=%d\n",
           tok.vocabSize(), tok.mergesSize(), tok.eosId(), kernel::Tokenizer::mergeVariant());

    std::string refsSrc = readFile(argv[2]);
    if (refsSrc.empty()) { printf("cannot read refs %s\n", argv[2]); return 2; }
    mj::Ptr root;
    std::string perr;
    if (!mj::parse(refsSrc, root, perr)) { printf("refs parse failed: %s\n", perr.c_str()); return 2; }

    int total = 0, pass = 0, fail = 0;
    for (size_t i = 0;; i++) {
        mj::Ptr item = root->getItem(i);
        if (!item) break;
        total++;
        std::string text = item->getS("text");
        const mj::Ptr* idsP = item->find("ids");
        std::vector<long long> want;
        if (idsP && *idsP) {
            for (size_t k = 0;; k++) {
                mj::Ptr v = (*idsP)->getItem(k);
                if (!v) break;
                want.push_back((long long)v->num);
            }
        }
        std::vector<long long> got = tok.encode(text);
        bool same = (got == want);
        if (same) { pass++; }
        else {
            fail++;
            // first divergence
            size_t d = 0;
            while (d < want.size() && d < got.size() && want[d] == got[d]) d++;
            printf("FAIL case %zu: text=%s\n", i, text.size() > 60 ? text.substr(0, 60).c_str() : text.c_str());
            printf("   want %zu ids, got %zu ids; first diff at %zu\n", want.size(), got.size(), d);
            size_t lo = d > 3 ? d - 3 : 0;
            printf("   want[%zu..]:", lo);
            for (size_t k = lo; k < lo + 10 && k < want.size(); k++) printf(" %lld", want[k]);
            printf("\n   got[%zu..]:", lo);
            for (size_t k = lo; k < lo + 10 && k < got.size(); k++) printf(" %lld", got[k]);
            printf("\n");
        }
    }
    printf("=== %d/%d pass, %d fail ===\n", pass, total, fail);
    return fail ? 1 : 0;
}
