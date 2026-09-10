// ЫвакОС - прямой проход Llama.
//
// Порядок действий один в один повторяет эталон tools/ykm_ref.py, с которым
// эта реализация сверялась по логитам. Если что-то поедет, сравнивать надо
// именно с ним, а не догадываться.
#include "llama.hpp"
#include "mathf.hpp"
#include "../mem/pmm.hpp"

namespace yvak::ai {

namespace {

// x = x / sqrt(mean(x^2) + eps) * w
void rmsnorm(float* out, const float* x, const Tensor& w, u32 n, float eps) {
    float ss = 0.0f;
    for (u32 i = 0; i < n; ++i) ss += x[i] * x[i];
    ss = ss / static_cast<float>(n) + eps;
    const float inv = 1.0f / sqrtf_(ss);
    const auto* g = reinterpret_cast<const float*>(w.data);   // нормы всегда f32
    for (u32 i = 0; i < n; ++i) out[i] = x[i] * inv * g[i];
}

void softmax(float* v, u32 n) {
    float mx = v[0];
    for (u32 i = 1; i < n; ++i) if (v[i] > mx) mx = v[i];
    float sum = 0.0f;
    for (u32 i = 0; i < n; ++i) { v[i] = expf_(v[i] - mx); sum += v[i]; }
    const float inv = 1.0f / sum;
    for (u32 i = 0; i < n; ++i) v[i] *= inv;
}

} // namespace

void* Llama::allocRaw(u64 bytes) {
    if (m_nChunks >= MAX_CHUNKS) return nullptr;
    const u64 pages = (bytes + pmm::PAGE - 1) / pmm::PAGE;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) return nullptr;
    m_chunks[m_nChunks++] = { phys, pages };
    m_memBytes += pages * pmm::PAGE;
    return pmm::phys2virt(phys);
}

float* Llama::alloc(u64 floats) {
    auto* p = static_cast<float*>(allocRaw(floats * sizeof(float)));
    if (!p) return nullptr;
    for (u64 i = 0; i < floats; ++i) p[i] = 0.0f;
    return p;
}

void Llama::unload() {
    for (int i = 0; i < m_nChunks; ++i)
        for (u64 pg = 0; pg < m_chunks[i].pages; ++pg)
            pmm::free(m_chunks[i].phys + pg * pmm::PAGE);
    m_nChunks = 0;
    m_memBytes = 0;
    m_ready = false;
    m_layers = nullptr;
    m_invFreq = m_kCache = m_vCache = nullptr;
    m_x = m_xb = m_xb2 = m_q = m_att = m_hb = m_hb2 = m_logits = nullptr;
}

bool Llama::load(const u8* blob, u64 size, u32 ctx, Progress progress) {
    m_ready = false;
    m_error = "";

    if (progress) progress(2, "заголовок модели");
    if (!m_model.open(blob, size)) { m_error = m_model.error(); return false; }
    const Header& h = m_model.hdr();

    if (!m_tok.init(m_model.tokBlob(), m_model.tokSize(), progress)) { m_error = m_tok.error(); return false; }

    if (ctx == 0 || ctx > h.ctxMax) ctx = h.ctxMax;
    m_ctx = ctx;
    m_kvDim = h.nKvHeads * h.dHead;
    m_group = h.nHeads / h.nKvHeads;

    // ---- веса ----
    m_embd = m_model.find("token_embd.weight");
    m_outNorm = m_model.find("output_norm.weight");
    m_outHead = m_model.find("output.weight");
    if (!m_embd || !m_outNorm || !m_outHead) { m_error = "в модели нет базовых тензоров"; return false; }

    if (progress) progress(45, "поиск тензоров");
    m_layers = static_cast<Layer*>(allocRaw(static_cast<u64>(h.nLayers) * sizeof(Layer)));
    if (!m_layers) { m_error = "нет памяти под описания слоёв"; return false; }

    for (u32 l = 0; l < h.nLayers; ++l) {
        if (progress) progress(45 + static_cast<int>(l) * 25 / static_cast<int>(h.nLayers), "поиск тензоров");
        Layer& L = m_layers[l];
        L.attnNorm = m_model.findLayer(l, "attn_norm");
        L.wq       = m_model.findLayer(l, "attn_q");
        L.wk       = m_model.findLayer(l, "attn_k");
        L.wv       = m_model.findLayer(l, "attn_v");
        L.wo       = m_model.findLayer(l, "attn_output");
        L.ffnNorm  = m_model.findLayer(l, "ffn_norm");
        L.wGate    = m_model.findLayer(l, "ffn_gate");
        L.wUp      = m_model.findLayer(l, "ffn_up");
        L.wDown    = m_model.findLayer(l, "ffn_down");
        if (!L.attnNorm || !L.wq || !L.wk || !L.wv || !L.wo ||
            !L.ffnNorm || !L.wGate || !L.wUp || !L.wDown) {
            m_error = "в модели не хватает тензоров слоя";
            return false;
        }
    }

    // ---- частоты RoPE ----
    const u32 half = h.dHead / 2;
    m_invFreq = alloc(half);
    if (!m_invFreq) { m_error = "нет памяти под частоты RoPE"; return false; }
    Tensor rf = m_model.find("rope_freqs.weight");
    for (u32 i = 0; i < half; ++i) {
        double f = 1.0 / powd(static_cast<double>(h.ropeBase),
                              static_cast<double>(2 * i) / static_cast<double>(h.dHead));
        // Llama 3.x дополнительно делит частоты на коэффициенты растяжения
        // контекста. Без этого модель отвечает мимо уже на первых токенах.
        if (rf && rf.rowLen >= half) {
            const auto* d = reinterpret_cast<const float*>(rf.data);
            if (d[i] != 0.0f) f /= static_cast<double>(d[i]);
        }
        m_invFreq[i] = static_cast<float>(f);
    }

    // ---- кэш и буферы ----
    if (progress) progress(72, "кэш контекста");
    m_kCache = alloc(static_cast<u64>(h.nLayers) * m_ctx * m_kvDim);
    m_vCache = alloc(static_cast<u64>(h.nLayers) * m_ctx * m_kvDim);
    m_x      = alloc(h.dModel);
    m_xb     = alloc(h.dModel);
    m_xb2    = alloc(h.dModel);
    m_q      = alloc(static_cast<u64>(h.nHeads) * h.dHead);
    m_att    = alloc(static_cast<u64>(h.nHeads) * m_ctx);
    m_hb     = alloc(h.dFfn);
    m_hb2    = alloc(h.dFfn);
    m_logits = alloc(h.nVocab);
    if (!m_kCache || !m_vCache || !m_x || !m_xb || !m_xb2 || !m_q ||
        !m_att || !m_hb || !m_hb2 || !m_logits) {
        m_error = "не хватило памяти под кэш контекста";
        return false;
    }

    if (progress) progress(100, "готово");
    m_ready = true;
    return true;
}

u64 Llama::kvSnapshotBytes(u32 pos) const {
    if (!m_ready || pos == 0) return 0;
    return static_cast<u64>(m_model.hdr().nLayers) * pos * m_kvDim * sizeof(float) * 2;
}

bool Llama::kvSave(void* dst, u32 pos) const {
    if (!m_ready || pos == 0 || pos > m_ctx || !dst) return false;
    const u32 nl = m_model.hdr().nLayers;
    const u64 rowFloats = static_cast<u64>(pos) * m_kvDim;
    auto* out = static_cast<float*>(dst);
    for (u32 l = 0; l < nl; ++l) {
        __builtin_memcpy(out, m_kCache + static_cast<u64>(l) * m_ctx * m_kvDim,
                         rowFloats * sizeof(float));
        out += rowFloats;
        __builtin_memcpy(out, m_vCache + static_cast<u64>(l) * m_ctx * m_kvDim,
                         rowFloats * sizeof(float));
        out += rowFloats;
    }
    return true;
}

bool Llama::kvRestore(const void* src, u32 pos) {
    if (!m_ready || pos == 0 || pos > m_ctx || !src) return false;
    const u32 nl = m_model.hdr().nLayers;
    const u64 rowFloats = static_cast<u64>(pos) * m_kvDim;
    const auto* in = static_cast<const float*>(src);
    for (u32 l = 0; l < nl; ++l) {
        __builtin_memcpy(m_kCache + static_cast<u64>(l) * m_ctx * m_kvDim, in,
                         rowFloats * sizeof(float));
        in += rowFloats;
        __builtin_memcpy(m_vCache + static_cast<u64>(l) * m_ctx * m_kvDim, in,
                         rowFloats * sizeof(float));
        in += rowFloats;
    }
    return true;
}

const float* Llama::forward(u32 token, u32 pos) {
    if (!m_ready || pos >= m_ctx) return nullptr;
    const Header& h = m_model.hdr();
    const u32 dm = h.dModel;
    const u32 dh = h.dHead;
    const u32 half = dh / 2;
    const float attScale = 1.0f / sqrtf_(static_cast<float>(dh));

    if (token >= h.nVocab) return nullptr;
    dequantRow(m_embd, token, m_x);

    for (u32 l = 0; l < h.nLayers; ++l) {
        const Layer& L = m_layers[l];

        // ---- внимание ----
        rmsnorm(m_xb, m_x, L.attnNorm, dm, h.rmsEps);

        float* kDst = m_kCache + (static_cast<u64>(l) * m_ctx + pos) * m_kvDim;
        float* vDst = m_vCache + (static_cast<u64>(l) * m_ctx + pos) * m_kvDim;
        matvec(L.wq, m_xb, m_q);
        matvec(L.wk, m_xb, kDst);
        matvec(L.wv, m_xb, vDst);

        // RoPE: поворот пар (2i, 2i+1) внутри каждой головы на угол pos*freq.
        for (u32 i = 0; i < half; ++i) {
            float s, c;
            sincosf_(static_cast<float>(pos) * m_invFreq[i], s, c);
            for (u32 head = 0; head < h.nHeads; ++head) {
                float* p = m_q + head * dh + i * 2;
                const float a = p[0], b = p[1];
                p[0] = a * c - b * s;
                p[1] = a * s + b * c;
            }
            for (u32 head = 0; head < h.nKvHeads; ++head) {
                float* p = kDst + head * dh + i * 2;
                const float a = p[0], b = p[1];
                p[0] = a * c - b * s;
                p[1] = a * s + b * c;
            }
        }

        for (u32 head = 0; head < h.nHeads; ++head) {
            const u32 kv = head / m_group;                 // общая пара ключ-значение (GQA)
            const float* qh = m_q + head * dh;
            float* att = m_att + head * m_ctx;

            for (u32 t = 0; t <= pos; ++t) {
                const float* k = m_kCache + (static_cast<u64>(l) * m_ctx + t) * m_kvDim + kv * dh;
                float s = 0.0f;
                for (u32 i = 0; i < dh; ++i) s += qh[i] * k[i];
                att[t] = s * attScale;
            }
            softmax(att, pos + 1);

            float* out = m_xb + head * dh;
            for (u32 i = 0; i < dh; ++i) out[i] = 0.0f;
            for (u32 t = 0; t <= pos; ++t) {
                const float* v = m_vCache + (static_cast<u64>(l) * m_ctx + t) * m_kvDim + kv * dh;
                const float w = att[t];
                for (u32 i = 0; i < dh; ++i) out[i] += w * v[i];
            }
        }

        matvec(L.wo, m_xb, m_xb2);
        for (u32 i = 0; i < dm; ++i) m_x[i] += m_xb2[i];

        // ---- полносвязный блок (SwiGLU) ----
        rmsnorm(m_xb, m_x, L.ffnNorm, dm, h.rmsEps);
        matvec(L.wGate, m_xb, m_hb);
        matvec(L.wUp, m_xb, m_hb2);
        for (u32 i = 0; i < h.dFfn; ++i) {
            const float g = m_hb[i];
            m_hb[i] = (g / (1.0f + expf_(-g))) * m_hb2[i];    // SiLU(g) * up
        }
        matvec(L.wDown, m_hb, m_xb2);
        for (u32 i = 0; i < dm; ++i) m_x[i] += m_xb2[i];
    }

    rmsnorm(m_xb, m_x, m_outNorm, dm, h.rmsEps);
    matvec(m_outHead, m_xb, m_logits);
    return m_logits;
}

u32 Llama::sample(const float* logits, float temp, u32& seed) const {
    if (!logits) return 0;
    const u32 n = m_model.hdr().nVocab;

    if (temp <= 0.0f) {
        u32 best = 0;
        float bv = logits[0];
        for (u32 i = 1; i < n; ++i) if (logits[i] > bv) { bv = logits[i]; best = i; }
        return best;
    }

    // Мягкий выбор: softmax по температуре и розыгрыш по накопленной сумме.
    float mx = logits[0];
    for (u32 i = 1; i < n; ++i) if (logits[i] > mx) mx = logits[i];
    float sum = 0.0f;
    for (u32 i = 0; i < n; ++i) sum += expf_((logits[i] - mx) / temp);

    seed = seed * 1664525u + 1013904223u;                    // линейный конгруэнтный
    float r = static_cast<float>(seed >> 8) / 16777216.0f * sum;
    float acc = 0.0f;
    for (u32 i = 0; i < n; ++i) {
        acc += expf_((logits[i] - mx) / temp);
        if (acc >= r) return i;
    }
    return n - 1;
}

} // namespace yvak::ai
