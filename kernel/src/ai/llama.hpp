// ЫвакОС - инференс языковой модели семейства Llama прямо в ядре.
//
// Модель приезжает модулем загрузчика (файл .ykm, около гигабайта) и никуда не
// копируется: веса читаются прямо из физической памяти через HHDM. В куче ядра
// всего 16 МиБ, поэтому кэш ключей/значений и рабочие буферы берутся напрямую
// из PMM.
//
// Считается всё во float на SSE, так что этот модуль - единственный в ядре,
// который собирается с -msse2 (см. Makefile) и требует fpu::init().
#pragma once
#include "ykm.hpp"
#include "tokenizer.hpp"

namespace yvak::ai {

class Llama {
public:
    // blob/size - модуль с файлом .ykm; ctx - сколько токенов помещается в
    // контекст (на него линейно расходуется память под кэш).
    bool load(const u8* blob, u64 size, u32 ctx, Progress progress = nullptr);

    // Отдать всю память обратно PMM. Веса при этом никуда не деваются - они
    // лежат в модуле загрузчика; освобождается кэш контекста и буферы, а это
    // десятки мегабайт.
    void unload();

    bool ready() const { return m_ready; }
    const char* error() const { return m_error; }

    const Header& hdr() const { return m_model.hdr(); }
    const Tokenizer& tok() const { return m_tok; }
    u32 ctxSize() const { return m_ctx; }

    // Прогнать один токен на позиции pos. Возвращает логиты (nVocab штук),
    // буфер живёт до следующего вызова. nullptr - если модель не загружена.
    const float* forward(u32 token, u32 pos);

    // Выбрать следующий токен. temp <= 0 - жадно (самый вероятный).
    u32 sample(const float* logits, float temp, u32& seed) const;

    // Сколько памяти заняли кэш и буферы.
    u64 memoryBytes() const { return m_memBytes; }

    // ---- снимок кэша контекста ----
    // Кэш ключей и значений и есть вся память модели о разговоре. Чтобы
    // переключение между чатами не теряло контекст, снимок откладывается в
    // сторону и возвращается обратно при выборе чата. Копируются только
    // занятые позиции, а не весь кэш - разговор на 150 токенов из 512 весит
    // втрое меньше.
    u64  kvSnapshotBytes(u32 pos) const;
    bool kvSave(void* dst, u32 pos) const;
    bool kvRestore(const void* src, u32 pos);

private:
    float* alloc(u64 floats);          // выделить из PMM, посчитать в m_memBytes
    void*  allocRaw(u64 bytes);

    // Что выделено из PMM - чтобы уметь вернуть. Блоков немного: кэш ключей,
    // кэш значений, описания слоёв и десяток буферов.
    struct Chunk { u64 phys; u64 pages; };
    static constexpr int MAX_CHUNKS = 24;
    Chunk m_chunks[MAX_CHUNKS] = {};
    int m_nChunks = 0;

    Model m_model;
    Tokenizer m_tok;

    u32 m_ctx = 0;
    u32 m_kvDim = 0;      // nKvHeads * dHead
    u32 m_group = 1;      // nHeads / nKvHeads (запросов на одну пару ключ-значение)

    // Веса по слоям (указатели внутрь модуля, копий нет).
    struct Layer {
        Tensor attnNorm, wq, wk, wv, wo;
        Tensor ffnNorm, wGate, wUp, wDown;
    };
    Layer* m_layers = nullptr;
    Tensor m_embd, m_outNorm, m_outHead;

    float* m_invFreq = nullptr;   // dHead/2 частот RoPE
    float* m_kCache = nullptr;    // [layer][pos][kvDim]
    float* m_vCache = nullptr;

    float* m_x = nullptr;         // dModel - основной остаточный поток
    float* m_xb = nullptr;        // dModel
    float* m_xb2 = nullptr;       // dModel
    float* m_q = nullptr;         // nHeads * dHead
    float* m_att = nullptr;       // nHeads * ctx
    float* m_hb = nullptr;        // dFfn
    float* m_hb2 = nullptr;       // dFfn
    float* m_logits = nullptr;    // nVocab

    u64 m_memBytes = 0;
    bool m_ready = false;
    const char* m_error = "";
};

} // namespace yvak::ai
