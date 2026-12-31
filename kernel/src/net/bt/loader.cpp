// ЫвакОС - Bluetooth: загрузка прошивки в адаптеры Intel (см. loader.hpp).
// Порядок команд взят из iwmbtfw FreeBSD (лицензия BSD).
#include "loader.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 INTEL = 0x8087;
constexpr u16 READ_VERSION = 0xFC05, SECURE_SEND = 0xFC09, INTEL_RESET = 0xFC01, WRITE_DDC = 0xFC8B, SET_MASK = 0xFC52, FW_PARAMS = 0xFC0E;
constexpr u8 CSS = 0, DATA = 1, SIGN = 2, KEY = 3;
constexpr int RSA_LEN = 644, ECDSA_LEN = 320, CHUNK = 252;
constexpr u64 REPLY_MS = 3000, LOAD_MS = 10000, START_MS = 6000;

// Адаптеры с загрузчиком. Более старые (7260, 8260) прошиты иначе и пока не поддержаны.
constexpr u16 MODELS[] = { 0x0025, 0x0026, 0x0029, 0x0AAA, 0x0032, 0x0033 };

struct Part { u8 type; int len, skip; };
constexpr Part RSA[] = { { CSS, 0x80, 0 }, { KEY, 0x80, 0 }, { KEY, 0x80, 4 }, { SIGN, 0x80, 0 }, { SIGN, 0x80, 0 } };
constexpr Part ECDSA[] = { { CSS, 0x80, 0 }, { KEY, 0x60, 0 }, { SIGN, 0x60, 0 } };

void number(Text& t, u32 v) {
    char b[11]; int k = 10; b[k] = 0;
    do b[--k] = (char)('0' + v % 10); while (v /= 10);
    t.s(b + k);
}
u32 pack(u32 top) { return ((top & 0x0F000000) >> 16) | ((top & 0xF) << 12) | ((top & 0xFF0) >> 4); }
}

void Loader::begin(u16 vid, u16 pid, const Io& io, u64 now) {
    *this = Loader();
    io_ = io;
    bool intel = false;
    for (u16 m : MODELS) intel |= vid == INTEL && pid == m;
    if (!intel) return;
    copyText(text_, "Проверяю прошивку адаптера", sizeof(text_));
    step_ = VERSION;
    const u8 all = 0xFF;
    send(READ_VERSION, &all, 1, now);
}

void Loader::send(u16 op, const u8* p, int n, u64 now) {
    u8 c[258];
    wr16(c, op); c[2] = (u8)n;
    if (n) memcpy(c + 3, p, (usize)n);
    wait_ = op; since_ = now;
    if (!io_.command(c, n + 3)) fail("команда не ушла в адаптер");
}
void Loader::fail(const char* why) {
    Text t; t.s("Прошивка адаптера не загрузилась: ").s(why);
    copyText(text_, t.b, sizeof(text_));
    io_.log(text_);
    step_ = FAILED;
}
void Loader::finish() { text_[0] = 0; step_ = DONE; }

// Ответ бывает двух видов: старый, девять байт полей подряд, и новый из записей "тип, длина, данные".
void Loader::version(const u8* p, int n, u64 now) {
    Text name;
    if (n < 2 || p[0]) { fail("адаптер не назвал версию"); return; }
    if (n == 10 && p[1] == 0x37) {
        const int variant = p[2], state = p[4];
        if (state == 0x23) { io_.log("прошивка уже в адаптере"); finish(); return; }
        if (state != 0x06) { fail("неизвестное состояние адаптера"); return; }
        if (variant < 0x11 || variant > 0x14) { fail("такой адаптер Intel пока не поддерживается"); return; }
        name.s("ibt-"); number(name, (u32)variant); name.s("-"); number(name, p[3]); name.s("-"); number(name, p[5]);
        ecdsa_ = false; body_ = RSA_LEN;
    } else {
        u32 cnvi = 0, cnvr = 0, bt = 0; u8 image = 0, sbe = 0;
        for (int i = 1; i + 2 <= n && i + 2 + p[i + 1] <= n; i += 2 + p[i + 1]) {
            const u8 *d = p + i + 2; const int len = p[i + 1];
            switch (p[i]) {
                case 0x10: if (len == 4) cnvi = rd32(d); break;
                case 0x11: if (len == 4) cnvr = rd32(d); break;
                case 0x12: if (len == 4) bt = rd32(d); break;
                case 0x1C: if (len == 1) image = d[0]; break;
                case 0x2F: if (len == 1) sbe = d[0]; break;
                default: break;
            }
        }
        if (((bt >> 8) & 0xFF) != 0x37) { fail("такой адаптер Intel пока не поддерживается"); return; }
        if (image == 0x03) { io_.log("прошивка уже в адаптере"); finish(); return; }
        if (image != 0x01) { fail("неизвестное состояние адаптера"); return; }
        name.s("ibt-").hex(pack(cnvi), 4).s("-").hex(pack(cnvr), 4);
        ecdsa_ = sbe == 1;
        // В новых файлах лежат оба заголовка подряд, каким бы из них адаптер ни проверял подпись.
        const bool both = ((bt >> 16) & 0x3F) >= 0x17;
        body_ = both ? RSA_LEN + ECDSA_LEN : RSA_LEN;
        if (!both && ecdsa_) { fail("незнакомая подпись прошивки"); return; }
    }
    copyText(name_, name.b, sizeof(name_));
    name.s(".sfi");
    fw_ = io_.find(name.b);
    if (!fw_.n) { Text t; t.s("в системе нет ").s(name.b); fail(t.b); return; }
    load(now);
}

void Loader::load(u64 now) {
    if (fw_.n < body_ + 16 || rd32(fw_.d + (ecdsa_ ? RSA_LEN : 0) + 8) != (ecdsa_ ? 0x20000u : 0x10000u)) { fail("файл прошивки не подходит"); return; }
    Text t; t.s("загружаю ").s(name_); io_.log(t.b);
    copyText(text_, "Загружаю прошивку в адаптер", sizeof(text_));
    step_ = HEADER; part_ = 0;
    at_ = ecdsa_ ? RSA_LEN : 0;
    next(now);
}

void Loader::fragment(u8 type, int n, u64 now) {
    u8 c[4 + CHUNK];
    wr16(c, SECURE_SEND); c[2] = (u8)(n + 1); c[3] = type;
    memcpy(c + 4, fw_.d + at_, (usize)n);
    at_ += n;
    wait_ = SECURE_SEND; since_ = now;
    if (!io_.bulk(c, n + 4)) fail("кусок прошивки не ушёл");
}

void Loader::next(u64 now) {
    if (step_ == HEADER) {
        const Part* p = ecdsa_ ? ECDSA : RSA;
        const int count = ecdsa_ ? (int)(sizeof(ECDSA) / sizeof(Part)) : (int)(sizeof(RSA) / sizeof(Part));
        if (part_ < count) { const Part& x = p[part_++]; fragment(x.type, x.len, now); at_ += x.skip; return; }
        step_ = BODY;
        at_ = scan_ = body_;
        // Тело - команды HCI подряд. Среди них лежит адрес запуска, он нужен в конце.
        for (int i = at_; i + 3 <= fw_.n; i += 3 + fw_.d[i + 2]) if (rd16(fw_.d + i) == FW_PARAMS && fw_.d[i + 2] >= 4 && i + 7 <= fw_.n) bootParam_ = rd32(fw_.d + i + 3);
    }
    if (at_ >= fw_.n) { step_ = LOADED; since_ = now; if (loadedEarly_) event(reinterpret_cast<const u8*>("\xFF\x02\x06\x00"), 4, now); return; }
    // Кусок кратен четырём и состоит из целых команд, длинные режутся по 252 байта.
    while (scan_ - at_ < CHUNK && (scan_ == at_ || (scan_ - at_) % 4) && scan_ + 3 <= fw_.n) scan_ += 3 + fw_.d[scan_ + 2];
    if (scan_ > fw_.n || scan_ == at_) { fail("файл прошивки оборван"); return; }
    fragment(DATA, scan_ - at_ < CHUNK ? scan_ - at_ : CHUNK, now);
}

void Loader::event(const u8* p, int n, u64 now) {
    if (!busy() || n < 3 || n < 2 + p[1]) return;
    n = 2 + p[1];
    if (p[0] == 0xFF) {
        if (p[2] == 0x06) {                                              // прошивка принята целиком
            if (step_ != LOADED) { loadedEarly_ = true; return; }
            if (n > 3 && p[3]) { fail("адаптер отверг прошивку"); return; }
            u8 d[8] = { 0, 0, 0, 1 };
            wr32(d + 4, bootParam_);
            step_ = STARTED;
            send(INTEL_RESET, d, 8, now);
        } else if (p[2] == 0x02 && step_ == STARTED) {                   // и запустилась
            io_.log("прошивка запущена");
            const Blob ddc = io_.find("ibt-0040-0041.ddc");
            step_ = DDC; at_ = 0;
            if (ddc.n && ddc.d[0] + 1 <= ddc.n) send(WRITE_DDC, ddc.d, ddc.d[0] + 1, now);
            else finish();
        }
        return;
    }
    if (p[0] == 0x0F && n >= 6 && p[2] && rd16(p + 4) == wait_) { fail("адаптер отказал"); return; }
    if (p[0] != 0x0E || n < 6 || rd16(p + 3) != wait_) return;
    switch (step_) {
        case VERSION: version(p + 5, n - 5, now); break;
        case HEADER: case BODY: if (p[5]) fail("адаптер отверг прошивку"); else next(now); break;
        case DDC: {
            const u8 mask[8] = { 0x87, 0x0C };
            step_ = MASK;
            send(SET_MASK, mask, 8, now);
            break;
        }
        case MASK: finish(); break;
        default: break;
    }
}

void Loader::tick(u64 now) {
    if (!busy() || now - since_ <= (step_ == LOADED ? LOAD_MS : step_ == STARTED ? START_MS : REPLY_MS)) return;
    if (step_ == DDC || step_ == MASK) { finish(); return; }             // тонкая настройка, работать можно и без неё
    if (step_ == VERSION && tries_++ < 2) { const u8 all = 0xFF; send(READ_VERSION, &all, 1, now); return; }
    fail("адаптер не ответил");
}
}
