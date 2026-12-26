// ЫвакОС - сообщения чата на диске. Формат только байты, без файлов и окон, поэтому
// проверяется тестом. Файл читается с флешки, которую могли испортить, так что каждая
// запись сверяется до того, как попасть в ленту: длины и смещения текста из файла
// дальше используются как есть, и одна битая запись уронила бы ядро.
#pragma once
#include "client.hpp"

namespace yvak::tg {
constexpr u32 STORE_MAGIC = 0x4D475459;    // YTGM
constexpr u32 STORE_VERSION = 1;

struct StoreHeader {
    u32 magic, version, msgSize, count;
};
struct StoreRecord {
    u32 textBytes, pad;
};

namespace store_detail {
inline u32 cLen(const char* s) { u32 n = 0; while (s[n]) ++n; return n; }
inline u32 align8(u32 v) { return (v + 7) & ~7u; }

// За нулём текста лежат адреса ссылок, поэтому длина блока больше длины строки.
inline u32 textBytes(const Msg& m) {
    if (!m.text) return 0;
    u32 end = cLen(m.text) + 1;
    for (int i = 0; i < m.nspans; ++i) {
        int url = m.spans[i].url;
        if (url <= 0) continue;
        u32 tail = (u32)url + cLen(m.text + url) + 1;
        if (tail > end) end = tail;
    }
    return end;
}

template <int N>
inline void terminate(char (&s)[N]) { s[N - 1] = 0; }

inline bool validText(const Msg& m, const char* text, u32 bytes) {
    if (m.nspans > MAX_SPANS || m.nreactions > MAX_REACTIONS) return false;
    if (bytes && text[bytes - 1]) return false;
    u32 len = 0;
    if (bytes) while (len < bytes && text[len]) ++len;
    for (int i = 0; i < m.nspans; ++i) {
        const TextSpan& s = m.spans[i];
        if (s.from < 0 || s.to < s.from || (u32)s.to > len) return false;
        if (s.url < 0 || (s.url > 0 && (u32)s.url >= bytes)) return false;
    }
    return bytes || !m.nspans;
}
}

inline u32 storeSize(Msg* const* list, int n, int localFrom) {
    using namespace store_detail;
    u32 total = sizeof(StoreHeader);
    for (int i = 0; i < n; ++i) {
        if (list[i]->id >= localFrom) continue;
        total += sizeof(StoreRecord) + sizeof(Msg) + align8(textBytes(*list[i]));
    }
    return total;
}

// out вмещает storeSize. Заглушки ещё не отправленных сообщений не сохраняем: их id
// выдуман здесь, а после запуска он совпал бы с настоящим.
inline void storeWrite(Msg* const* list, int n, int localFrom, u8* out) {
    using namespace store_detail;
    StoreHeader* h = reinterpret_cast<StoreHeader*>(out);
    h->magic = STORE_MAGIC;
    h->version = STORE_VERSION;
    h->msgSize = sizeof(Msg);
    h->count = 0;
    u32 at = sizeof(StoreHeader);
    for (int i = 0; i < n; ++i) {
        const Msg& m = *list[i];
        if (m.id >= localFrom) continue;
        u32 bytes = textBytes(m);
        StoreRecord* r = reinterpret_cast<StoreRecord*>(out + at);
        r->textBytes = bytes;
        r->pad = 0;
        at += sizeof(StoreRecord);
        u8* copy = out + at;
        const u8* src = reinterpret_cast<const u8*>(&m);
        for (u32 k = 0; k < sizeof(Msg); ++k) copy[k] = src[k];
        reinterpret_cast<Msg*>(copy)->text = nullptr;
        at += sizeof(Msg);
        for (u32 k = 0; k < align8(bytes); ++k) out[at + k] = k < bytes ? (u8)m.text[k] : 0;
        at += align8(bytes);
        ++h->count;
    }
}

// emit(const Msg&, const char* text, u32 textBytes) вызывается на каждую целую запись
// этого чата. Возвращает, сколько записей принято. Память должна быть выровнена на 8.
template <typename Emit>
inline int storeRead(const u8* d, u32 len, PeerKey chat, int localFrom, Emit emit) {
    using namespace store_detail;
    if (len < sizeof(StoreHeader)) return 0;
    const StoreHeader* h = reinterpret_cast<const StoreHeader*>(d);
    if (h->magic != STORE_MAGIC || h->version != STORE_VERSION || h->msgSize != sizeof(Msg)) return 0;
    u32 at = sizeof(StoreHeader);
    int accepted = 0;
    for (u32 i = 0; i < h->count; ++i) {
        if (len - at < sizeof(StoreRecord) + sizeof(Msg)) break;
        const StoreRecord* r = reinterpret_cast<const StoreRecord*>(d + at);
        at += sizeof(StoreRecord);
        const Msg* raw = reinterpret_cast<const Msg*>(d + at);
        at += sizeof(Msg);
        if (r->textBytes > len - at || align8(r->textBytes) > len - at) break;
        const char* text = reinterpret_cast<const char*>(d + at);
        at += align8(r->textBytes);
        if (!(raw->chat == chat) || raw->id <= 0 || raw->id >= localFrom) continue;
        if (!validText(*raw, text, r->textBytes)) continue;
        emit(*raw, text, r->textBytes);
        ++accepted;
    }
    return accepted;
}

// Строки внутри Msg тоже пришли из файла: без завершающего нуля их нельзя показывать.
inline void storeSeal(Msg& m) {
    using namespace store_detail;
    terminate(m.fromName);
    terminate(m.fileName);
    terminate(m.mime);
    terminate(m.title);
    terminate(m.performer);
    terminate(m.fwdName);
    terminate(m.postAuthor);
    for (ReactionCount& r : m.reactions) terminate(r.emoji);
}
}
