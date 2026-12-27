// MEQUAVAMP - Qwen3 BPE tokenizer (C++ port of the HF tokenizers pipeline)
// Faithful reimplementation for the internal C++ AceStep engine. Pipeline
// (verified against J:\AceStep\models\Qwen3-Embedding-0.6B\tokenizer.json):
//   normalizer NFC  -> Split(regex, Isolated) -> ByteLevel(add_prefix_space=
//   false, trim_offsets=false) -> BPE (byte-level vocab, no suffixes)
//   -> post ByteLevel + TemplateProcessing single = [$A, <|endoftext|>]
// i.e. encode(text) = BPE ids of the regex pieces + the <|endoftext|> id.
//
// Coverage: verified against HF tokenizers on a corpus spanning Latin-1,
// CJK, kana, hangul, Cyrillic, Greek, Arabic, Hebrew, Thai, emoji, digits,
// punctuation runs and whitespace. NFC is pass-through: text with raw
// combining marks may diverge (precomposed text — the normal case — is
// identical). Unicode classes use broad practical ranges (see tokenizer.cpp).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <string>
#include <vector>
#include <cstdint>
#include <unordered_map>

namespace kernel {

class Tokenizer {
public:
    // Load vocab + merges + eos from a tokenizers-format tokenizer.json
    // (scanned directly — the file is ~11 MB and we need no DOM).
    bool load(const std::wstring& tokenizerJsonPath, std::string* err);
    bool loaded() const { return loaded_; }

    // UTF-8 text in -> token ids out (with the trailing <|endoftext|>).
    std::vector<long long> encode(const std::string& textUtf8) const;

    int    eosId() const { return eosId_; }
    size_t vocabSize() const { return vocab_.size(); }
    size_t mergesSize() const { return mergeRanks_.size(); }

    // BPE merge strategy for equivalence testing:
    //   0 = merge the single leftmost best-ranked pair, rescan (default)
    //   1 = merge ALL occurrences of the best-ranked pair, rescan
    static void setMergeVariant(int v);
    static int  mergeVariant();

private:
    std::unordered_map<std::string, int> vocab_;
    std::unordered_map<std::string, int> mergeRanks_;
    // added_tokens (special tokens like <|endoftext|>), longest-content-first:
    // HF matches these BEFORE BPE, so encode() must too.
    std::vector<std::pair<std::string, int>> addedSorted_;
    uint32_t alphabet_[256] = {};
    int  eosId_ = -1;
    bool loaded_ = false;

    void bpePiece(const std::string& piece, std::vector<long long>& ids) const;
};

}  // namespace kernel
