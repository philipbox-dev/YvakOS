// ЫвакОС - реализация токенизатора BPE.
#include "tokenizer.hpp"
#include "../mem/pmm.hpp"

namespace yvak::ai {

namespace {

constexpr u32 EMPTY = 0xFFFFFFFFu;

// Смешивание для хеша пары номеров токенов.
inline u32 mix(u32 l, u32 r) {
    u64 k = (static_cast<u64>(l) << 32) | r;
    k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33; k *= 0xC4CEB9FE1A85EC53ull;
    k ^= k >> 33;
    return static_cast<u32>(k);
}

// Байт печатный в смысле BPE уровня байтов? Такие байты отображаются сами в
// себя, остальные уезжают в область 256+ (см. byte_encoder в ykm_ref.py).
inline bool selfMapped(u32 b) {
    return (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || (b >= 174 && b <= 255);
}

// Записать кодовую точку в UTF-8. Больше двух байт здесь не бывает: максимум 288.
inline u32 putUtf8(u32 cp, u8* out) {
    if (cp < 0x80) { out[0] = static_cast<u8>(cp); return 1; }
    out[0] = static_cast<u8>(0xC0 | (cp >> 6));
    out[1] = static_cast<u8>(0x80 | (cp & 0x3F));
    return 2;
}

// Буква ли это с точки зрения нарезки. Настоящая Llama-3 использует \p{L} с
// таблицами Юникода; здесь то же упрощение, что и в эталоне на хосте: любой
// байт со старшим битом считается буквой, чего достаточно для кириллицы.
inline bool isLetter(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80;
}
inline bool isDigit(u8 c) { return c >= '0' && c <= '9'; }
inline bool isSpace(u8 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

} // namespace

bool Tokenizer::init(const u8* blob, u64 size, Progress progress) {
    m_ready = false; m_error = "";
    if (!blob || size < 16) { m_error = "блоб токенизатора пуст"; return false; }

    const auto* head = reinterpret_cast<const u32*>(blob);
    m_nTokens = head[0];
    m_nMerges = head[1];
    const u32 strBytes = head[2];

    u64 need = 16 + static_cast<u64>(m_nTokens + 1) * 4 + strBytes +
               static_cast<u64>(m_nMerges) * 12;
    if (need > size) { m_error = "блоб токенизатора обрезан"; return false; }

    m_offsets = reinterpret_cast<const u32*>(blob + 16);
    m_strings = blob + 16 + (m_nTokens + 1) * 4;
    m_merges = reinterpret_cast<const Merge*>(m_strings + strBytes);

    // ---- хеш-таблица слияний ----
    // Заполнение держим ниже половины: линейное пробирование при большей
    // загрузке начинает собирать длинные кластеры.
    u32 bits = 1;
    while ((1u << bits) < m_nMerges * 2) ++bits;
    const u32 slots = 1u << bits;
    m_hashMask = slots - 1;

    const u64 bytes = static_cast<u64>(slots) * 4;
    const u64 pages = (bytes + pmm::PAGE - 1) / pmm::PAGE;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) { m_error = "нет памяти под таблицу слияний"; return false; }
    m_hash = reinterpret_cast<u32*>(pmm::phys2virt(phys));
    for (u32 i = 0; i < slots; ++i) m_hash[i] = EMPTY;

    if (progress) progress(10, "таблица слияний");
    for (u32 i = 0; i < m_nMerges; ++i) {
        u32 h = mix(m_merges[i].left, m_merges[i].right) & m_hashMask;
        while (m_hash[h] != EMPTY) h = (h + 1) & m_hashMask;
        m_hash[h] = i;                          // индекс он же ранг слияния
    }

    // ---- таблицы байтов ----
    if (progress) progress(25, "таблица байтов");
    for (u32 i = 0; i < 512; ++i) m_uni2byte[i] = 0xFFFF;
    u32 extra = 0;
    for (u32 b = 0; b < 256; ++b) {
        if (progress && (b & 31) == 0) progress(25 + static_cast<int>(b) * 15 / 256, "таблица байтов");
        u32 cp = selfMapped(b) ? b : (256 + extra++);
        if (cp < 512) m_uni2byte[cp] = static_cast<u16>(b);

        u8 want[4];
        u32 wantLen = putUtf8(cp, want);
        m_byteTok[b] = EMPTY;
        // Односимвольные токены лежат в самом начале словаря, но полагаться на
        // это нельзя, поэтому ищем честным перебором - один раз при старте.
        for (u32 t = 0; t < m_nTokens; ++t) {
            u32 len = m_offsets[t + 1] - m_offsets[t];
            if (len != wantLen) continue;
            const u8* s = m_strings + m_offsets[t];
            bool same = true;
            for (u32 k = 0; k < len; ++k) if (s[k] != want[k]) { same = false; break; }
            if (same) { m_byteTok[b] = t; break; }
        }
        if (m_byteTok[b] == EMPTY) { m_error = "в словаре нет побайтовых токенов"; return false; }
    }

    if (progress) progress(40, "токенизатор готов");
    m_ready = true;
    return true;
}

u32 Tokenizer::findToken(const char* text) const {
    if (!m_strings || !text) return NOT_FOUND;
    u32 want = 0;
    while (text[want]) ++want;
    for (u32 t = 0; t < m_nTokens; ++t) {
        if (m_offsets[t + 1] - m_offsets[t] != want) continue;
        const u8* s = m_strings + m_offsets[t];
        u32 k = 0;
        while (k < want && s[k] == static_cast<u8>(text[k])) ++k;
        if (k == want) return t;
    }
    return NOT_FOUND;
}

bool Tokenizer::lookupMerge(u32 left, u32 right, u32& rank, u32& result) const {
    u32 h = mix(left, right) & m_hashMask;
    for (;;) {
        u32 idx = m_hash[h];
        if (idx == EMPTY) return false;
        const Merge& m = m_merges[idx];
        if (m.left == left && m.right == right) { rank = idx; result = m.result; return true; }
        h = (h + 1) & m_hashMask;
    }
}

u32 Tokenizer::bpe(u32* part, u32 n) const {
    while (n > 1) {
        u32 bestRank = EMPTY, bestAt = EMPTY, bestRes = 0;
        for (u32 k = 0; k + 1 < n; ++k) {
            u32 rank, res;
            if (!lookupMerge(part[k], part[k + 1], rank, res)) continue;
            if (bestRank == EMPTY || rank < bestRank) { bestRank = rank; bestAt = k; bestRes = res; }
        }
        if (bestAt == EMPTY) break;
        part[bestAt] = bestRes;
        for (u32 k = bestAt + 1; k + 1 < n; ++k) part[k] = part[k + 1];
        --n;
    }
    return n;
}

u32 Tokenizer::encode(const char* text, u32* out, u32 cap) const {
    if (!m_ready || !text || cap == 0) return 0;
    const auto* s = reinterpret_cast<const u8*>(text);

    u32 written = 0;
    u32 i = 0;
    while (s[i] && written < cap) {
        // Ведущий пробел прилипает к следующему слову - как в оригинале.
        u32 start = i;
        if (s[i] == ' ' && s[i + 1] && s[i + 1] != ' ') ++i;

        u32 from = i;
        if (isLetter(s[i])) {
            while (s[i] && isLetter(s[i])) ++i;
        } else if (isDigit(s[i])) {
            while (s[i] && isDigit(s[i]) && i - from < 3) ++i;
        } else if (isSpace(s[i])) {
            while (s[i] && isSpace(s[i])) ++i;
        } else {
            while (s[i] && !isSpace(s[i]) && !isLetter(s[i]) && !isDigit(s[i])) ++i;
        }
        if (i == from) ++i;                       // на всякий случай, чтобы не зациклиться

        // Кусок в номера побайтовых токенов, затем слияния.
        constexpr u32 PIECE_CAP = 256;
        u32 part[PIECE_CAP];
        u32 n = 0;
        for (u32 k = start; k < i && n < PIECE_CAP; ++k) part[n++] = m_byteTok[s[k]];
        n = bpe(part, n);

        for (u32 k = 0; k < n && written < cap; ++k) out[written++] = part[k];
    }
    return written;
}

u32 Tokenizer::decode(u32 token, char* out, u32 cap) const {
    if (!m_ready || token >= m_nTokens || cap == 0) return 0;
    const u8* s = m_strings + m_offsets[token];
    const u32 len = m_offsets[token + 1] - m_offsets[token];

    u32 written = 0;
    u32 k = 0;
    while (k < len && written < cap) {
        // Строка токена это UTF-8 от кодовых точек отображения байтов;
        // разворачиваем обратно в исходные байты.
        u32 cp;
        if (s[k] < 0x80) { cp = s[k]; k += 1; }
        else if (k + 1 < len) { cp = ((s[k] & 0x1Fu) << 6) | (s[k + 1] & 0x3Fu); k += 2; }
        else break;
        if (cp >= 512) continue;
        u16 b = m_uni2byte[cp];
        if (b == 0xFFFF) continue;
        out[written++] = static_cast<char>(b);
    }
    return written;
}

} // namespace yvak::ai
