// MEQUAVAMP - Qwen3 BPE tokenizer implementation. See tokenizer.h.
#include "kernel/tokenizer.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <climits>

namespace kernel {
namespace {

int g_mergeVariant = 0;

// ---------------------------------------------------------------------------
// UTF-8
// ---------------------------------------------------------------------------
uint32_t decUtf8(const std::string& s, size_t& i) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { i += 1; return c; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        uint32_t cp = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
        i += 2; return cp;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        uint32_t cp = ((c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6)
                    | ((unsigned char)s[i + 2] & 0x3F);
        i += 3; return cp;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        uint32_t cp = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12)
                    | (((unsigned char)s[i + 2] & 0x3F) << 6)
                    | ((unsigned char)s[i + 3] & 0x3F);
        i += 4; return cp;
    }
    i += 1; return 0xFFFD;  // invalid byte: replacement char
}

void encUtf8(std::string& dst, uint32_t cp) {
    if (cp < 0x80) dst += (char)cp;
    else if (cp < 0x800) {
        dst += (char)(0xC0 | (cp >> 6));
        dst += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        dst += (char)(0xE0 | (cp >> 12));
        dst += (char)(0x80 | ((cp >> 6) & 0x3F));
        dst += (char)(0x80 | (cp & 0x3F));
    } else {
        dst += (char)(0xF0 | (cp >> 18));
        dst += (char)(0x80 | ((cp >> 12) & 0x3F));
        dst += (char)(0x80 | ((cp >> 6) & 0x3F));
        dst += (char)(0x80 | (cp & 0x3F));
    }
}

// ---------------------------------------------------------------------------
// Unicode classes — broad practical ranges (see tokenizer.h coverage note)
// ---------------------------------------------------------------------------
bool isLetter(uint32_t cp) {
    if (cp < 0x80) return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
    if (cp == 0xAA || cp == 0xB5 || cp == 0xBA) return true;
    if (cp >= 0xC0 && cp <= 0xFF && cp != 0xD7 && cp != 0xF7) return true;
    if (cp >= 0x100 && cp <= 0x2AF) return true;    // Latin Extended
    if (cp >= 0x370 && cp <= 0x3FF) return true;    // Greek + Coptic
    if (cp >= 0x1F00 && cp <= 0x1FFF) return true;  // Greek extended
    if (cp >= 0x2071 && cp <= 0x2071) return true;  // superscript letter n
    if (cp >= 0x207F && cp <= 0x207F) return true;
    if (cp >= 0x2090 && cp <= 0x209C) return true;  // subscript letters
    if (cp >= 0x2B0 && cp <= 0x2FF) return true;    // modifier letters (0x2B0-0x2FF)
    if (cp >= 0x400 && cp <= 0x52F) return true;    // Cyrillic
    if (cp >= 0x531 && cp <= 0x58F) return true;    // Armenian
    if (cp >= 0x590 && cp <= 0x5FF) return true;    // Hebrew (incl. marks range)
    if (cp >= 0x620 && cp <= 0x64A) return true;    // Arabic letters
    if (cp >= 0x671 && cp <= 0x6D3) return true;
    if (cp >= 0x710 && cp <= 0x74A) return true;
    if (cp >= 0x904 && cp <= 0x939) return true;    // Devanagari letters
    if (cp >= 0x980 && cp <= 0x9FE) return true;    // Bengali etc (rough)
    if (cp >= 0xE01 && cp <= 0xE2E) return true;    // Thai letters (rough)
    if (cp >= 0x10A0 && cp <= 0x10CD) return true;  // Georgian
    if (cp >= 0x1200 && cp <= 0x137F) return true;  // Ethiopic
    if (cp >= 0x1E00 && cp <= 0x1EFF) return true;  // Latin Extended Additional
    if (cp >= 0x3041 && cp <= 0x3096) return true;  // Hiragana
    if (cp >= 0x30A1 && cp <= 0x30FA) return true;  // Katakana
    if (cp >= 0x3105 && cp <= 0x312F) return true;  // Bopomofo
    if (cp >= 0x3131 && cp <= 0x318E) return true;  // Hangul Jamo
    if (cp >= 0x31F0 && cp <= 0x31FF) return true;  // Katakana ext
    if (cp >= 0x3400 && cp <= 0x4DBF) return true;  // CJK ext A
    if (cp >= 0x4E00 && cp <= 0x9FFF) return true;  // CJK unified
    if (cp >= 0xA000 && cp <= 0xA48C) return true;  // Yi
    if (cp >= 0xAC00 && cp <= 0xD7A3) return true;  // Hangul syllables
    if (cp >= 0xF900 && cp <= 0xFAFF) return true;  // CJK compat
    if (cp >= 0xFB00 && cp <= 0xFB06) return true;  // ligatures
    if (cp >= 0xFF21 && cp <= 0xFF3A) return true;  // fullwidth
    if (cp >= 0xFF41 && cp <= 0xFF5A) return true;
    if (cp >= 0xFFA0 && cp <= 0xFFDC) return true;  // halfwidth kana/hangul
    return false;
}

bool isNumber(uint32_t cp) {
    if (cp >= 0x30 && cp <= 0x39) return true;               // ASCII digits
    if (cp == 0xB2 || cp == 0xB3 || cp == 0xB9) return true; // superscripts
    if (cp >= 0xBC && cp <= 0xBE) return true;               // fractions
    if (cp >= 0x660 && cp <= 0x669) return true;             // arabic-indic
    if (cp >= 0x6F0 && cp <= 0x6F9) return true;
    if (cp >= 0x966 && cp <= 0x96F) return true;             // devanagari digits
    if (cp >= 0x9E6 && cp <= 0x9EF) return true;
    if (cp >= 0xFF10 && cp <= 0xFF19) return true;           // fullwidth
    if (cp >= 0x2160 && cp <= 0x2182) return true;           // roman numerals
    if (cp >= 0x2150 && cp <= 0x215F) return true;           // vulgar fractions
    if (cp == 0x3007) return true;                           // ideographic 〇
    // superscript digits (0x2071 is the LETTER i — excluded on purpose)
    if (cp == 0x2070 || cp == 0x2072 || cp == 0x2073) return true;
    if (cp >= 0x2074 && cp <= 0x2079) return true;
    return false;
}

bool isSpace(uint32_t cp) {
    if (cp >= 0x09 && cp <= 0x0D) return true;  // \t \n \v \f \r
    if (cp == 0x20) return true;
    if (cp == 0x85 || cp == 0xA0) return true;
    if (cp == 0x1680) return true;
    if (cp >= 0x2000 && cp <= 0x200A) return true;
    if (cp == 0x2028 || cp == 0x2029) return true;
    if (cp == 0x202F || cp == 0x205F || cp == 0x3000) return true;
    return false;
}

// ---------------------------------------------------------------------------
// ByteLevel alphabet (GPT-2 table, deterministic)
// ---------------------------------------------------------------------------
void buildAlphabet(uint32_t out[256]) {
    std::vector<int> bs;
    for (int b = 0x21; b <= 0x7E; b++) bs.push_back(b);   // ! ~
    for (int b = 0xA1; b <= 0xAC; b++) bs.push_back(b);   // ¡ ¬
    for (int b = 0xAE; b <= 0xFF; b++) bs.push_back(b);   // ® ÿ
    std::vector<int> cs = bs;
    int n = 0;
    for (int b = 0; b < 256; b++) {
        if (std::find(bs.begin(), bs.end(), b) == bs.end()) {
            bs.push_back(b);
            cs.push_back(256 + n);
            n++;
        }
    }
    for (size_t k = 0; k < bs.size(); k++) out[bs[k]] = (uint32_t)cs[k];
}

// ---------------------------------------------------------------------------
// JSON scanning (vocab / merges extraction — no DOM for an 11 MB file)
// ---------------------------------------------------------------------------
bool scanJsonString(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    i++;
    out.clear();
    while (i < s.size()) {
        char c = s[i];
        if (c == '"') { i++; return true; }
        if (c == '\\') {
            i++;
            if (i >= s.size()) return false;
            char e = s[i++];
            switch (e) {
            case '"':  out += '"';  break;
            case '\\': out += '\\'; break;
            case '/':  out += '/';  break;
            case 'b':  out += '\b'; break;
            case 'f':  out += '\f'; break;
            case 'n':  out += '\n'; break;
            case 'r':  out += '\r'; break;
            case 't':  out += '\t'; break;
            case 'u': {
                if (i + 4 > s.size()) return false;
                unsigned long cp = std::stoul(s.substr(i, 4), nullptr, 16);
                i += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size()
                    && s[i] == '\\' && s[i + 1] == 'u') {
                    unsigned long lo = std::stoul(s.substr(i + 2, 4), nullptr, 16);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i += 6;
                    }
                }
                encUtf8(out, (uint32_t)cp);
                break;
            }
            default: return false;
            }
        } else {
            out += c;  // raw UTF-8 bytes pass through
            i++;
        }
    }
    return false;
}

bool isWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool extractVocab(const std::string& s, std::unordered_map<std::string, int>& vocab) {
    size_t p = s.find("\"vocab\"");
    if (p == std::string::npos) return false;
    p = s.find('{', p);
    if (p == std::string::npos) return false;
    p++;
    while (p < s.size()) {
        while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
        if (p >= s.size() || s[p] == '}') return !vocab.empty();
        std::string key;
        if (!scanJsonString(s, p, key)) return false;
        while (p < s.size() && isWs(s[p])) p++;
        if (p >= s.size() || s[p] != ':') return false;
        p++;
        while (p < s.size() && isWs(s[p])) p++;
        int id = 0;
        bool any = false;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') { id = id * 10 + (s[p] - '0'); p++; any = true; }
        if (!any) return false;
        vocab[key] = id;
    }
    return false;
}

// added_tokens: [{"id": N, "content": "...", ...flat scalars...}, ...]
bool extractAdded(const std::string& s, std::unordered_map<std::string, int>& added) {
    size_t p = s.find("\"added_tokens\"");
    if (p == std::string::npos) return false;
    p = s.find('[', p);
    if (p == std::string::npos) return false;
    p++;
    while (p < s.size()) {
        while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
        if (p >= s.size() || s[p] == ']') return true;
        if (s[p] != '{') return false;
        p++;
        long long id = -1;
        std::string content;
        bool haveId = false, haveContent = false;
        while (p < s.size()) {
            while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
            if (p >= s.size()) return false;
            if (s[p] == '}') { p++; break; }
            std::string key;
            if (!scanJsonString(s, p, key)) return false;
            while (p < s.size() && isWs(s[p])) p++;
            if (p >= s.size() || s[p] != ':') return false;
            p++;
            while (p < s.size() && isWs(s[p])) p++;
            if (p < s.size() && s[p] == '"') {
                std::string val;
                if (!scanJsonString(s, p, val)) return false;
                if (key == "content") { content = val; haveContent = true; }
            } else if (p < s.size() && (s[p] == '-' || (s[p] >= '0' && s[p] <= '9'))) {
                long long v = 0;
                bool neg = false;
                if (s[p] == '-') { neg = true; p++; }
                while (p < s.size() && s[p] >= '0' && s[p] <= '9') { v = v * 10 + (s[p] - '0'); p++; }
                if (neg) v = -v;
                if (key == "id") { id = v; haveId = true; }
            } else {
                // booleans / null — flat scalars: skip to , or }
                while (p < s.size() && s[p] != ',' && s[p] != '}') p++;
            }
        }
        if (haveId && haveContent) added[content] = (int)id;
    }
    return true;
}

bool extractMerges(const std::string& s, std::unordered_map<std::string, int>& ranks) {
    size_t p = s.find("\"merges\"");
    if (p == std::string::npos) return false;
    p = s.find('[', p);
    if (p == std::string::npos) return false;
    p++;
    int rank = 0;
    while (p < s.size()) {
        while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
        if (p >= s.size() || s[p] == ']') return true;
        if (p < s.size() && s[p] == '[') {
            // pair-array format: ["symA", "symB"]
            p++;
            while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
            std::string a, b;
            if (!scanJsonString(s, p, a)) return false;
            while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
            if (!scanJsonString(s, p, b)) return false;
            while (p < s.size() && (isWs(s[p]) || s[p] == ',')) p++;
            if (p >= s.size() || s[p] != ']') return false;
            p++;
            ranks[a + " " + b] = rank++;
        } else if (p < s.size() && s[p] == '"') {
            // legacy format: "symA symB"
            std::string m;
            if (!scanJsonString(s, p, m)) return false;
            ranks[m] = rank++;
        } else {
            return false;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Split regex (Isolated behavior): the Qwen3/GPT-2-style pattern
//   (?i:'s|'t|'re|'ve|'m|'ll|'d) | [^\r\n\p{L}\p{N}]?\p{L}+ | \p{N}
//   | ?[^\s\p{L}\p{N}]+[\r\n]* | \s*[\r\n]+ | \s+(?!\S) | \s+
// Tries the alternatives in order at position i; on match sets j (end).
// ---------------------------------------------------------------------------
bool nextPiece(const std::string& t, size_t i, size_t& j) {
    size_t n = t.size();
    if (i >= n) return false;
    size_t i2 = i;
    uint32_t cp0 = decUtf8(t, i2);

    // A1: (?i:'s|'t|'re|'ve|'m|'ll|'d) — alternation order as in the file
    if (t[i] == '\'') {
        static const char* contr[] = { "s", "t", "re", "ve", "m", "ll", "d", nullptr };
        for (int c = 0; contr[c]; c++) {
            size_t len = strlen(contr[c]);
            if (i + 1 + len <= n) {
                bool ok = true;
                for (size_t k = 0; k < len; k++) {
                    char a = (char)tolower((unsigned char)t[i + 1 + k]);
                    if (a != contr[c][k]) { ok = false; break; }
                }
                if (ok) { j = i + 1 + len; return true; }
            }
        }
    }

    // A2: [^\r\n\p{L}\p{N}]?\p{L}+
    {
        size_t k = i;
        size_t k2 = k;
        uint32_t cpk = decUtf8(t, k2);
        bool prefix = (k2 > k) && cpk != '\r' && cpk != '\n'
                      && !isLetter(cpk) && !isNumber(cpk);
        if (prefix) k = k2;
        size_t L = k;
        bool any = false;
        while (L < n) {
            size_t L2 = L;
            uint32_t cpl = decUtf8(t, L2);
            if (isLetter(cpl)) { L = L2; any = true; }
            else break;
        }
        if (any) { j = L; return true; }
    }

    // A3: \p{N}
    if (isNumber(cp0)) { j = i2; return true; }

    // A4: ` ?[^\s\p{L}\p{N}]+[\r\n]*`  (the leading char is a literal space)
    {
        size_t k = i;
        if (t[k] == ' ') k++;
        size_t S = k;
        while (S < n) {
            size_t S2 = S;
            uint32_t cps = decUtf8(t, S2);
            if (isSpace(cps) || isLetter(cps) || isNumber(cps)) break;
            S = S2;
        }
        if (S > k) {
            size_t E = S;
            while (E < n && (t[E] == '\r' || t[E] == '\n')) E++;
            j = E;
            return true;
        }
    }

    // A5: \s*[\r\n]+ — whitespace run containing at least one \r\n; the
    // match ends after the last \r\n of the run (greedy \s* backtracking).
    {
        size_t k = i;
        while (k < n) {
            size_t k2 = k;
            uint32_t cps = decUtf8(t, k2);
            if (isSpace(cps)) k = k2; else break;
        }
        size_t lastNl = SIZE_MAX;
        for (size_t p = i; p < k; p++)
            if (t[p] == '\r' || t[p] == '\n') lastNl = p + 1;
        if (lastNl != SIZE_MAX) { j = lastNl; return true; }
    }

    // A6: \s+(?!\S) — greedy \s+ over the whitespace run, backtracked one
    // codepoint at a time until the following char is whitespace or EOF
    // ("  x" -> matches just the first space: giving one back makes the
    //  lookahead see whitespace; "  " at EOF -> matches both).
    {
        size_t runEnd = i;
        while (runEnd < n) {
            size_t k2 = runEnd;
            uint32_t cps = decUtf8(t, k2);
            if (isSpace(cps)) runEnd = k2; else break;
        }
        if (runEnd > i) {
            std::vector<size_t> bounds;  // codepoint ends within the run + runEnd
            {
                size_t p = i;
                while (p < runEnd) { size_t p2 = p; decUtf8(t, p2); bounds.push_back(p2); p = p2; }
                bounds.push_back(runEnd);
            }
            for (auto it = bounds.rbegin(); it != bounds.rend(); ++it) {
                size_t cand = *it;
                if (cand == n) { j = cand; return true; }
                size_t c2 = cand;
                uint32_t cpc = decUtf8(t, c2);
                if (isSpace(cpc)) { j = cand; return true; }
            }
        }
    }

    // A7: \s+ — any remaining whitespace run
    {
        size_t k = i;
        while (k < n) {
            size_t k2 = k;
            uint32_t cps = decUtf8(t, k2);
            if (isSpace(cps)) k = k2; else break;
        }
        if (k > i) { j = k; return true; }
    }

    return false;  // unmatched -> isolated single-char piece (caller handles)
}

}  // namespace

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------
void Tokenizer::setMergeVariant(int v) { g_mergeVariant = v; }
int  Tokenizer::mergeVariant() { return g_mergeVariant; }

bool Tokenizer::load(const std::wstring& path, std::string* err) {
    FILE* fp = _wfopen(path.c_str(), L"rb");
    if (!fp) { if (err) *err = "cannot open tokenizer.json"; return false; }
    std::string s;
    {
        char buf[65536];
        size_t r;
        while ((r = fread(buf, 1, sizeof(buf), fp)) > 0) s.append(buf, r);
    }
    fclose(fp);
    if (s.empty()) { if (err) *err = "empty tokenizer.json"; return false; }
    if (!extractVocab(s, vocab_)) { if (err) *err = "vocab scan failed"; return false; }
    if (!extractMerges(s, mergeRanks_)) { if (err) *err = "merges scan failed"; return false; }
    std::unordered_map<std::string, int> added;
    extractAdded(s, added);  // eos may live here instead of model.vocab
    // sorted longest-first for pre-BPE special-token matching in encode()
    addedSorted_.clear();
    for (const auto& kv : added) addedSorted_.emplace_back(kv.first, kv.second);
    std::sort(addedSorted_.begin(), addedSorted_.end(),
              [](const std::pair<std::string, int>& a, const std::pair<std::string, int>& b) {
                  return a.first.size() > b.first.size();
              });
    auto it = vocab_.find("<|endoftext|>");
    if (it != vocab_.end()) eosId_ = it->second;
    else {
        auto ia = added.find("<|endoftext|>");
        if (ia == added.end()) { if (err) *err = "<|endoftext|> not found"; return false; }
        eosId_ = ia->second;
    }
    buildAlphabet(alphabet_);
    loaded_ = true;
    return true;
}

void Tokenizer::bpePiece(const std::string& piece, std::vector<long long>& ids) const {
    // ByteLevel: each UTF-8 byte -> alphabet codepoint symbol
    std::vector<std::string> syms;
    syms.reserve(piece.size());
    for (unsigned char b : piece) {
        std::string one;
        encUtf8(one, alphabet_[b]);
        syms.push_back(one);
    }
    // BPE merges
    for (;;) {
        int bestRank = INT_MAX;
        size_t bestIdx = SIZE_MAX;
        for (size_t k = 0; k + 1 < syms.size(); k++) {
            auto it = mergeRanks_.find(syms[k] + " " + syms[k + 1]);
            if (it != mergeRanks_.end() && it->second < bestRank) {
                bestRank = it->second;
                bestIdx = k;
            }
        }
        if (bestIdx == SIZE_MAX) break;
        if (g_mergeVariant == 1) {
            std::string a = syms[bestIdx], b = syms[bestIdx + 1];
            std::vector<std::string> ns;
            ns.reserve(syms.size());
            for (size_t k = 0; k < syms.size();) {
                if (k + 1 < syms.size() && syms[k] == a && syms[k + 1] == b) {
                    ns.push_back(a + b);
                    k += 2;
                } else {
                    ns.push_back(syms[k]);
                    k++;
                }
            }
            syms.swap(ns);
        } else {
            syms[bestIdx] = syms[bestIdx] + syms[bestIdx + 1];
            syms.erase(syms.begin() + (long)bestIdx + 1);
        }
    }
    for (auto& sym : syms) {
        auto it = vocab_.find(sym);
        if (it != vocab_.end()) ids.push_back(it->second);
        // missing symbol: cannot happen with a complete merge set; skip
    }
}

std::vector<long long> Tokenizer::encode(const std::string& text) const {
    std::vector<long long> ids;
    if (!loaded_) return ids;
    // NFC: pass-through (documented limitation)
    const size_t n = text.size();

    // Pass 1 — HF splits the input at ADDED-TOKEN boundaries BEFORE the
    // pre-tokenizer (the fast tokenizer's added-token split). Without this a
    // pre-tokenizer piece like ".<|" (a non-letter/non-digit run) swallows
    // the "<|" of "<|endoftext|>" before a per-position matcher ever sees
    // the "<" at a piece start — fragmenting the special token. Real bug:
    // lyrics ending in '.' tokenized to 39 ids instead of HF's 34, which
    // changed the condition-encoder output length (119 vs 114) and garbled
    // every generation whose lyrics ended with punctuation.
    // Leftmost-first, non-overlapping; longest-first among alternatives
    // (equivalent to HF's regex alternation here — none of the 26 added
    // tokens is a prefix of another).
    struct Span { size_t start; size_t len; int id; };
    std::vector<Span> spans;
    {
        size_t i = 0;
        while (i < n) {
            bool matched = false;
            for (const auto& kv : addedSorted_) {
                if (kv.first.size() <= n - i &&
                    text.compare(i, kv.first.size(), kv.first) == 0) {
                    spans.push_back({i, kv.first.size(), kv.second});
                    i += kv.first.size();
                    matched = true;
                    break;
                }
            }
            if (!matched) i++;
        }
    }

    // Pass 2 — normal segments go through pre-tokenize + BPE exactly as
    // before; added segments emit their single id.
    auto runBpe = [&](const std::string& seg) {
        size_t i = 0;
        while (i < seg.size()) {
            size_t j;
            if (nextPiece(seg, i, j)) {
                bpePiece(seg.substr(i, j - i), ids);
                i = j;
            } else {
                // isolated: one codepoint as its own piece
                size_t i2 = i;
                decUtf8(seg, i2);
                bpePiece(seg.substr(i, i2 - i), ids);
                i = i2;
            }
        }
    };
    size_t pos = 0;
    for (const auto& sp : spans) {
        if (sp.start > pos) runBpe(text.substr(pos, sp.start - pos));
        ids.push_back(sp.id);
        pos = sp.start + sp.len;
    }
    if (pos < n) runBpe(text.substr(pos));

    ids.push_back(eosId_);
    return ids;
}

}  // namespace kernel
