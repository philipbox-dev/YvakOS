// ЫвакОС - инференс языковой модели семейства Llama прямо в ядре.

#pragma once
#include "ykm.hpp"
#include "tokenizer.hpp"

namespace yvak::ai {
class Llama {
public:

    bool load(const u8* blob, u64 size, u32 ctx, Progress progress = nullptr);

    void unload();

    bool ready() const { return m_ready; }
    const char* error() const { return m_error; }

    const Header& hdr() const { return m_model.hdr(); }
    const Tokenizer& tok() const { return m_tok; }
    u32 ctxSize() const { return m_ctx; }

    const float* forward(u32 token, u32 pos);

    u32 sample(const float* logits, float temp, u32& seed) const;

    u64 memoryBytes() const { return m_memBytes; }

    u64  kvSnapshotBytes(u32 pos) const;
    bool kvSave(void* dst, u32 pos) const;
    bool kvRestore(const void* src, u32 pos);

private:
    float* alloc(u64 floats);
    void*  allocRaw(u64 bytes);

    struct Chunk { u64 phys; u64 pages; };
    static constexpr int MAX_CHUNKS = 24;
    Chunk m_chunks[MAX_CHUNKS] = {};
    int m_nChunks = 0;

    Model m_model;
    Tokenizer m_tok;

    u32 m_ctx = 0;
    u32 m_kvDim = 0;
    u32 m_group = 1;

    struct Layer {
        Tensor attnNorm, wq, wk, wv, wo;
        Tensor ffnNorm, wGate, wUp, wDown;
    };
    Layer* m_layers = nullptr;
    Tensor m_embd, m_outNorm, m_outHead;

    float* m_invFreq = nullptr;
    float* m_kCache = nullptr;
    float* m_vCache = nullptr;

    float* m_x = nullptr;
    float* m_xb = nullptr;
    float* m_xb2 = nullptr;
    float* m_q = nullptr;
    float* m_att = nullptr;
    float* m_hb = nullptr;
    float* m_hb2 = nullptr;
    float* m_logits = nullptr;

    u64 m_memBytes = 0;
    bool m_ready = false;
    const char* m_error = "";
};
}
