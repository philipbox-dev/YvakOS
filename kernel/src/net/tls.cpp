// ЫвакОС - TLS-клиент (TLS 1.0-1.2) на BearSSL поверх нашего TCP.

#include "../lib/lock.hpp"
#include "tls.hpp"
#include "net.hpp"
#include "../mem/heap.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/hwinfo.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../fs/ramfs.hpp"

#include "bearssl.h"

extern "C" const br_x509_trust_anchor YVAK_TAs[];
extern "C" const size_t YVAK_TAs_NUM;

extern "C" br_prng_seeder br_prng_seeder_system(const char** name) {
    if (name) *name = "none";
    return nullptr;
}

namespace yvak::net::tls {
struct Session {
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    br_sslio_context io;
    int sock;
    int lastRead;       // что вернул tcpRecv в последний раз: 0 - закрыл, -1 - сброс, -2 - молчит
    unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
};

namespace {
using yvak::u8;
using yvak::u32;
using yvak::u64;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

inline u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

Lock g_randomLock;

bool rdrand64(u64& v) {
    unsigned char ok;
    asm volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
    return ok;
}

void gatherEntropy(u8* out, int n) {
    br_sha256_context h;
    br_sha256_init(&h);

    for (int i = 0; i < 64; ++i) {
        u64 t = pit::ticks();
        u64 a = rdtsc();
        while (pit::ticks() == t) asm volatile("pause");
        u64 b = rdtsc();
        u64 d = b - a;
        br_sha256_update(&h, &d, sizeof d);
    }
    if (hw::cpu().rdrand) {
        for (int i = 0; i < 8; ++i) { u64 v; for (int k = 0; k < 10 && !rdrand64(v); ++k) {} br_sha256_update(&h, &v, sizeof v); }
    }
    rtc::DateTime t = rtc::now();
    br_sha256_update(&h, &t, sizeof t);
    u64 tsc = rdtsc();
    br_sha256_update(&h, &tsc, sizeof tsc);
    u8 d[32];
    br_sha256_out(&h, d);
    for (int i = 0; i < n; ++i) out[i] = d[i % 32] ^ (u8)(i * 131);
}

u8 g_pool[32];
bool g_poolReady = false;

int lowRead(void* ctx, unsigned char* buf, size_t len) {
    Session* ss = static_cast<Session*>(ctx);
    int n = tcpRecv(ss->sock, buf, (int)len, 30000);
    ss->lastRead = n;
    return n > 0 ? n : -1;
}
int lowWrite(void* ctx, const unsigned char* buf, size_t len) {
    int s = static_cast<Session*>(ctx)->sock;
    int n = tcpSend(s, buf, (int)len, 30000);
    return n > 0 ? n : -1;
}

const char* errText(int e) {
    switch (e) {
        case BR_ERR_X509_EXPIRED: return "сертификат просрочен или ещё не действует (проверьте дату и время в Настройках)";
        case BR_ERR_X509_NOT_TRUSTED: return "сертификат сервера не заверен известным центром";
        case BR_ERR_X509_BAD_SERVER_NAME: return "сертификат выдан другому сайту";
        case BR_ERR_X509_UNSUPPORTED: return "неподдерживаемый сертификат";
        case BR_ERR_X509_BAD_SIGNATURE: return "неверная подпись сертификата";
        case BR_ERR_X509_WEAK_PUBLIC_KEY: return "слишком слабый ключ сервера";
        case BR_ERR_BAD_VERSION: return "сервер не говорит на TLS 1.2";
        case BR_ERR_BAD_CIPHER_SUITE: return "нет общего шифра с сервером";
        case BR_ERR_IO: return "соединение оборвалось";
        case BR_ERR_RECV_FATAL_ALERT: return "сервер прервал рукопожатие";
        case BR_ERR_SEND_FATAL_ALERT: return "рукопожатие отклонено (наша сторона)";
        case BR_ERR_NO_RANDOM: return "нет случайных чисел";
        default: return nullptr;
    }
}

u32 daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int unixDays = era * 146097 + doe - 719468;
    return (u32)(unixDays + 719528);
}

struct Bytes { u8* d = nullptr; size_t n = 0, cap = 0; };
void bytesAppend(void* ctx, const void* p, size_t n) {
    Bytes* b = static_cast<Bytes*>(ctx);
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        while (nc < b->n + n) nc *= 2;
        u8* nd = static_cast<u8*>(heap::kmalloc(nc));
        if (!nd) return;
        if (b->d) { memcpy(nd, b->d, b->n); heap::kfree(b->d); }
        b->d = nd; b->cap = nc;
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}
u8* dupBytes(const void* p, size_t n) { u8* d = static_cast<u8*>(heap::kmalloc(n ? n : 1)); if (d) memcpy(d, p, n); return d; }

const br_x509_trust_anchor* g_tas = nullptr;
size_t g_ntas = 0;
u64 g_extraSize = ~0ull;
int g_extraCount = 0;

bool addTa(br_x509_trust_anchor* out, const u8* der, size_t len) {
    Bytes dn;
    br_x509_decoder_context dc;
    br_x509_decoder_init(&dc, bytesAppend, &dn);
    br_x509_decoder_push(&dc, der, len);
    const br_x509_pkey* pk = br_x509_decoder_get_pkey(&dc);
    if (!pk || br_x509_decoder_last_error(&dc)) { if (dn.d) heap::kfree(dn.d); return false; }
    *out = br_x509_trust_anchor{};
    out->dn.data = dn.d; out->dn.len = dn.n;
    out->flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;
    out->pkey.key_type = pk->key_type;
    if (pk->key_type == BR_KEYTYPE_RSA) {
        out->pkey.key.rsa.n = dupBytes(pk->key.rsa.n, pk->key.rsa.nlen); out->pkey.key.rsa.nlen = pk->key.rsa.nlen;
        out->pkey.key.rsa.e = dupBytes(pk->key.rsa.e, pk->key.rsa.elen); out->pkey.key.rsa.elen = pk->key.rsa.elen;
    } else if (pk->key_type == BR_KEYTYPE_EC) {
        out->pkey.key.ec.curve = pk->key.ec.curve;
        out->pkey.key.ec.q = dupBytes(pk->key.ec.q, pk->key.ec.qlen); out->pkey.key.ec.qlen = pk->key.ec.qlen;
    } else return false;
    return true;
}

// Сертификаты из PEM в корни доверия; возвращает, сколько разобрано.
int parsePem(const u8* pem, size_t size, br_x509_trust_anchor* out, int max) {
    int ne = 0;
    br_pem_decoder_context pc;
    br_pem_decoder_init(&pc);
    Bytes der; bool inCert = false;
    size_t off = 0;
    while (off < size) {
        off += br_pem_decoder_push(&pc, pem + off, size - off);
        int ev = br_pem_decoder_event(&pc);
        if (ev == BR_PEM_BEGIN_OBJ) {
            const char* nm = br_pem_decoder_name(&pc);
            inCert = !strcmp(nm, "CERTIFICATE") || !strcmp(nm, "X509 CERTIFICATE");
            der.n = 0;
            br_pem_decoder_setdest(&pc, inCert ? bytesAppend : nullptr, inCert ? &der : nullptr);
        } else if (ev == BR_PEM_END_OBJ) {
            if (inCert && ne < max && addTa(&out[ne], der.d, der.n)) ++ne;
            inCert = false;
        } else if (ev == BR_PEM_ERROR) break;
    }
    if (der.d) heap::kfree(der.d);
    return ne;
}

// Корень Минцифры: только для российских доменов, как в Яндекс Браузере. Общим
// списком его не делаем - тогда он мог бы заверить и чужой сайт вроде google.com.
#include "ru_root.inc"
bool g_ruRoots = true;
Lock g_anchorLock;   // refreshAnchors и anchorsFor зовут потоки браузера и Телеграма
const br_x509_trust_anchor* g_tasRu = nullptr;   // g_tas и корень Минцифры
size_t g_ntasRu = 0;
const br_x509_trust_anchor* g_tasRuBase = nullptr;
br_x509_trust_anchor g_ruTa;
bool g_ruTaReady = false, g_ruTaTried = false;

bool endsWithCI(const char* s, const char* suf) {
    size_t n = strlen(s), m = strlen(suf);
    if (m > n) return false;
    for (size_t i = 0; i < m; ++i) {
        char a = s[n - m + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return false;
    }
    return true;
}

bool russianHost(const char* host) {
    if (!host) return false;
    size_t n = strlen(host);
    while (n && host[n - 1] == '.') --n;   // "sberbank.ru." тоже наш
    char h[256];
    if (n >= sizeof h) return false;
    memcpy(h, host, n); h[n] = 0;
    static const char* const SUF[] = { ".ru", ".su", ".xn--p1ai", ".рф" };
    for (const char* suf : SUF)
        if (endsWithCI(h, suf) || !strcmp(h, suf + 1)) return true;
    return false;
}

// Список корней для сайта: g_tas, а для российского домена ещё и корень Минцифры.
void anchorsFor(const char* host, const br_x509_trust_anchor*& tas, size_t& n) {
    tas = g_tas; n = g_ntas;
    if (!g_ruRoots || !russianHost(host)) return;
    if (!g_ruTaTried) {
        g_ruTaTried = true;
        g_ruTaReady = parsePem(reinterpret_cast<const u8*>(RU_ROOT_PEM), sizeof(RU_ROOT_PEM) - 1, &g_ruTa, 1) == 1;
        if (!g_ruTaReady) klog::f("tls: корень Минцифры не разобрался\n");
    }
    if (!g_ruTaReady) return;
    if (g_tasRuBase != g_tas) {
        auto* all = static_cast<br_x509_trust_anchor*>(heap::kmalloc(sizeof(br_x509_trust_anchor) * (g_ntas + 1)));
        if (!all) return;
        memcpy(all, g_tas, sizeof(br_x509_trust_anchor) * g_ntas);
        all[g_ntas] = g_ruTa;
        // Старый список не освобождаем: по нему может идти чужое рукопожатие. Меняется
        // он только вместе с /etc/ssl/extra.pem, утечка - пара килобайт за раз.
        g_tasRu = all; g_ntasRu = g_ntas + 1; g_tasRuBase = g_tas;
    }
    tas = g_tasRu; n = g_ntasRu;
}

void refreshAnchors() {
    fs::Node* f = fs::resolve("/etc/ssl/extra.pem", nullptr);
    u64 size = f && !f->isDir ? fs::sizeOf(f) : 0;
    if (g_tas && size == g_extraSize) return;
    g_extraSize = size;
    g_extraCount = 0;

    if (!size || size > (1u << 20)) { g_tas = YVAK_TAs; g_ntas = YVAK_TAs_NUM; return; }
    u8* pem = static_cast<u8*>(heap::kmalloc(size));
    if (!pem) { g_tas = YVAK_TAs; g_ntas = YVAK_TAs_NUM; return; }
    if (f->data) memcpy(pem, f->data, size); else fs::readAt(f, 0, pem, size);
    br_x509_trust_anchor extra[32];
    int ne = parsePem(pem, size, extra, 32);
    heap::kfree(pem);
    if (!ne) { g_tas = YVAK_TAs; g_ntas = YVAK_TAs_NUM; return; }
    auto* all = static_cast<br_x509_trust_anchor*>(heap::kmalloc(sizeof(br_x509_trust_anchor) * (YVAK_TAs_NUM + (size_t)ne)));
    if (!all) { g_tas = YVAK_TAs; g_ntas = YVAK_TAs_NUM; return; }
    memcpy(all, YVAK_TAs, sizeof(br_x509_trust_anchor) * YVAK_TAs_NUM);
    memcpy(all + YVAK_TAs_NUM, extra, sizeof(br_x509_trust_anchor) * (size_t)ne);
    g_tas = all; g_ntas = YVAK_TAs_NUM + (size_t)ne;
    g_extraCount = ne;
    klog::f("tls: свои корневые сертификаты из /etc/ssl/extra.pem: %d\n", ne);
}
}

bool available() { return true; }
void setRussianRoots(bool on) { g_ruRoots = on; }
bool russianRoots() { return g_ruRoots; }

void randomBytes(void* out, int n) {
    // Пул общий для потоков на разных ядрах: без защиты они выдали бы одно и то же.
    Guard guard(g_randomLock);
    if (!g_poolReady) { gatherEntropy(g_pool, 32); g_poolReady = true; }
    u8* d = static_cast<u8*>(out);
    for (int off = 0; off < n; off += 32) {
        u64 t = rdtsc(), v = 0;
        if (hw::cpu().rdrand) rdrand64(v);
        br_sha256_context h;
        br_sha256_init(&h);
        br_sha256_update(&h, g_pool, 32);
        br_sha256_update(&h, &t, sizeof t);
        br_sha256_update(&h, &v, sizeof v);
        u8 block[32];
        br_sha256_out(&h, block);
        // Пул обновляю из другого блока, иначе выданное раскрывало бы следующее.
        br_sha256_update(&h, "next", 4);
        br_sha256_out(&h, g_pool);
        int take = n - off < 32 ? n - off : 32;
        memcpy(d + off, block, (u64)take);
    }
}

Session* open(int sock, const char* host, char* err, int errCap, bool* retry) {
    if (retry) *retry = false;
    Session* s = static_cast<Session*>(heap::kmalloc(sizeof(Session)));
    if (!s) { scopy(err, "нет памяти", errCap); return nullptr; }
    memset(s, 0, sizeof(Session));
    s->sock = sock;
    const br_x509_trust_anchor* tas; size_t ntas;
    {
        Guard ag(g_anchorLock);
        refreshAnchors();
        anchorsFor(host, tas, ntas);
    }
    br_ssl_client_init_full(&s->cc, &s->xc, tas, ntas);
    br_ssl_engine_set_buffer(&s->cc.eng, s->iobuf, sizeof s->iobuf, 1);

    if (!g_poolReady) { gatherEntropy(g_pool, 32); g_poolReady = true; }
    u8 seed[48];
    memcpy(seed, g_pool, 32);
    u64 t = rdtsc(); memcpy(seed + 32, &t, 8);
    u64 v = 0; if (hw::cpu().rdrand) rdrand64(v); memcpy(seed + 40, &v, 8);
    br_ssl_engine_inject_entropy(&s->cc.eng, seed, sizeof seed);
    for (int i = 0; i < 32; ++i) g_pool[i] ^= (u8)(t >> ((i % 8) * 8)) + (u8)i;

    rtc::DateTime now = rtc::fromEpoch(rtc::epoch());   // с поправкой из сети, а не прямо с платы
    u32 days = daysFromCivil(now.year, now.month, now.day);
    u32 secs = (u32)now.hour * 3600 + (u32)now.minute * 60 + (u32)now.second;
    br_x509_minimal_set_time(&s->xc, days, secs);

    if (!br_ssl_client_reset(&s->cc, host, 0)) { scopy(err, "не удалось начать рукопожатие", errCap); heap::kfree(s); return nullptr; }
    br_sslio_init(&s->io, &s->cc.eng, lowRead, s, lowWrite, s);

    br_ssl_engine_context* eng = &s->cc.eng;
    for (;;) {
        unsigned st = br_ssl_engine_current_state(eng);
        if (st & BR_SSL_CLOSED) {
            int e = br_ssl_engine_last_error(eng);
            const char* t2 = errText(e);
            if (t2) scopy(err, t2, errCap);
            else {
                char b[48] = "ошибка TLS ";
                int k = (int)strlen(b); int x = e; char d[12]; int m = 0;
                do { d[m++] = (char)('0' + x % 10); x /= 10; } while (x);
                while (m) b[k++] = d[--m]; b[k] = 0;
                scopy(err, b, errCap);
            }
            klog::f("tls: %s - %s (код %d)\n", host, err, e);
            heap::kfree(s);
            return nullptr;
        }
        if (st & BR_SSL_SENDAPP) break;
        if (st & BR_SSL_SENDREC) {
            size_t len; unsigned char* buf = br_ssl_engine_sendrec_buf(eng, &len);
            int w = lowWrite(s, buf, len);
            if (w < 0) { br_ssl_engine_close(eng); scopy(err, "соединение оборвалось при рукопожатии", errCap); heap::kfree(s); return nullptr; }
            br_ssl_engine_sendrec_ack(eng, (size_t)w);
            continue;
        }
        if (st & BR_SSL_RECVREC) {
            size_t len; unsigned char* buf = br_ssl_engine_recvrec_buf(eng, &len);
            int r = lowRead(s, buf, len);
            if (r < 0) {
                // Закрыл сразу после нашего приветствия - так режут сайт фильтры провайдера
                // или сервер, которому мало TLS 1.2; молчание - тоже чаще всего фильтр.
                // Коротко: сообщение идёт в буфер ошибки HTTP на 128 байт.
                const char* why = s->lastRead == 0 ? "сервер закрыл соединение (фильтр?)"
                                : s->lastRead == -2 ? "сервер молчит 30 с"
                                : "соединение сброшено (фильтр?)";
                if (retry) *retry = s->lastRead != -2;
                scopy(err, why, errCap);
                klog::f("tls: %s - %s\n", host, why);
                heap::kfree(s);
                return nullptr;
            }
            br_ssl_engine_recvrec_ack(eng, (size_t)r);
            continue;
        }

        scopy(err, "рукопожатие застряло", errCap);
        heap::kfree(s);
        return nullptr;
    }
    const br_ssl_session_parameters* sp = &s->cc.eng.session;
    klog::f("tls: %s - TLS %x, шифр %04x\n", host, (unsigned)sp->version, (unsigned)sp->cipher_suite);
    return s;
}

int write(Session* s, const void* data, int len) {
    if (!s) return -1;
    if (br_sslio_write_all(&s->io, data, (size_t)len) < 0) return -1;
    if (br_sslio_flush(&s->io) < 0) return -1;
    return len;
}

int read(Session* s, void* buf, int cap, int) {
    if (!s) return -1;
    int n = br_sslio_read(&s->io, buf, (size_t)cap);
    if (n > 0) return n;

    return 0;
}

void close(Session* s) {
    if (!s) return;

    br_ssl_engine_context* eng = &s->cc.eng;
    br_ssl_engine_close(eng);
    for (int i = 0; i < 4; ++i) {
        unsigned st = br_ssl_engine_current_state(eng);
        if (!(st & BR_SSL_SENDREC)) break;
        size_t len; unsigned char* buf = br_ssl_engine_sendrec_buf(eng, &len);
        int w = lowWrite(s, buf, len);
        if (w <= 0) break;
        br_ssl_engine_sendrec_ack(eng, (size_t)w);
    }
    tcpClose(s->sock);
    heap::kfree(s);
}
}
