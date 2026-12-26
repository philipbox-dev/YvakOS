// ЫвакОС - токенизатор BPE уровня байтов (Llama 3).

#pragma once
#include "../types.h"
#include "progress.hpp"

namespace yvak::ai {
class Tokenizer {
public:

    bool init(const u8* blob, u64 size, Progress progress = nullptr);
    bool ready() const { return m_ready; }
    const char* error() const { return m_error; }

    u32 count() const { return m_nTokens; }

    u32 findToken(const char* text) const;
    static constexpr u32 NOT_FOUND = 0xFFFFFFFFu;

    u32 encode(const char* text, u32* out, u32 cap) const;

    u32 decode(u32 token, char* out, u32 cap) const;

private:
    struct Merge { u32 left, right, result; };

    bool lookupMerge(u32 left, u32 right, u32& rank, u32& result) const;
    u32  bpe(u32* part, u32 n) const;

    const u8*  m_strings = nullptr;
    const u32* m_offsets = nullptr;
    const Merge* m_merges = nullptr;
    u32 m_nTokens = 0;
    u32 m_nMerges = 0;

    u32* m_hash = nullptr;
    u32  m_hashMask = 0;

    u32 m_byteTok[256] = {};
    u16 m_uni2byte[512] = {};

    bool m_ready = false;
    const char* m_error = "";
};
}
