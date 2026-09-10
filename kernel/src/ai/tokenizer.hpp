// ЫвакОС - токенизатор BPE уровня байтов (Llama 3).
//
// Работать с ним просто, потому что тяжёлое сделано на хосте: слияния в файле
// .ykm лежат уже не строками "Ġth e", а тройками номеров (левый, правый,
// результат), где порядок записи и есть ранг слияния.
//
// Отсюда следует приятное: словарь целиком в ядре искать не надо. Разбор текста
// всегда начинается с одиночных байтов, а дальше идут только слияния. Значит из
// всего словаря на 128260 строк нужна ровно таблица "байт -> номер токена" на
// 256 записей, а обратно (для показа текста) - таблица кодовых точек.
#pragma once
#include "../types.h"
#include "progress.hpp"

namespace yvak::ai {

class Tokenizer {
public:
    // blob - кусок файла .ykm с токенизатором. Память под хеш-таблицу слияний
    // берётся из PMM (несколько мегабайт), поэтому init может не удаться.
    bool init(const u8* blob, u64 size, Progress progress = nullptr);
    bool ready() const { return m_ready; }
    const char* error() const { return m_error; }

    u32 count() const { return m_nTokens; }

    // Найти токен по точному тексту. Нужно только для служебных токенов разметки
    // диалога (<|start_header_id|> и компания): их нельзя разбирать обычным BPE,
    // иначе они распадутся на куски. Поиск линейный, но зовут его четыре раза
    // при загрузке.
    u32 findToken(const char* text) const;
    static constexpr u32 NOT_FOUND = 0xFFFFFFFFu;

    // Текст -> номера токенов. Возвращает сколько записано (не больше cap).
    u32 encode(const char* text, u32* out, u32 cap) const;

    // Номер токена -> его байты (UTF-8). Возвращает длину, пишет не больше cap.
    u32 decode(u32 token, char* out, u32 cap) const;

private:
    struct Merge { u32 left, right, result; };

    bool lookupMerge(u32 left, u32 right, u32& rank, u32& result) const;
    u32  bpe(u32* part, u32 n) const;      // слить на месте, вернуть новую длину

    const u8*  m_strings = nullptr;
    const u32* m_offsets = nullptr;
    const Merge* m_merges = nullptr;
    u32 m_nTokens = 0;
    u32 m_nMerges = 0;

    u32* m_hash = nullptr;        // индексы в m_merges, 0xFFFFFFFF - пусто
    u32  m_hashMask = 0;

    u32 m_byteTok[256] = {};      // байт -> номер односимвольного токена
    u16 m_uni2byte[512] = {};     // кодовая точка -> байт (для показа текста)

    bool m_ready = false;
    const char* m_error = "";
};

} // namespace yvak::ai
