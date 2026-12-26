// ЫвакОС - TestTools: тест интернета, бенчи и проверка системы в одном окне.
//
// Всё считается в своём потоке, иначе окно замирало бы на время замера, а сам замер
// мерил бы ещё и отрисовку. Поток создаётся один раз и живёт вечно: завершать потоки
// планировщик не умеет. Отрисовку и файлы трогать из него нельзя, эти шаги он
// передаёт окну через guiStep и ждёт.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/smp.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/hda.hpp"
#include "../fs/ramfs.hpp"
#include "../gui/gui.hpp"
#include "../lib/string.h"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/image.hpp"
#include "../ui/widgets.hpp"
#include "../ui/wm.hpp"
#include <bearssl_hash.h>

namespace yvak::desk {
namespace {
enum Page { PG_NET, PG_BENCH, PG_TEST, PG_COUNT };
enum RowState : u8 { RS_WAIT, RS_RUN, RS_OK, RS_FAIL };
enum GuiStep { GS_NONE, GS_DRAW, GS_DISK_WRITE, GS_FILES };

constexpr int MAX_ROWS = 14, GRAPH_N = 120;
constexpr u32 PING_HOST = 0x01010101;   // 1.1.1.1
constexpr u32 DOWN_LIMIT_MS = 12000;
constexpr u64 UP_BYTES = 4ull << 20;
constexpr u64 DISK_READ_BYTES = 32ull << 20, DISK_WRITE_BYTES = 4ull << 20;
constexpr u32 DISK_CHUNK = 256, SECTOR = 512;
constexpr int DRAW_FRAMES = 30;
const char* const HTTP_URL = "http://ipv4.download.thinkbroadband.com/20MB.zip";
const char* const HTTPS_URL = "https://speed.cloudflare.com/__down?bytes=25000000";
const char* const HTTPS_SMALL = "https://speed.cloudflare.com/__down?bytes=1";
const char* const UP_URL = "https://speed.cloudflare.com/__up";

struct Row { char name[64]; char value[72]; u8 state; };
struct Section { Row rows[MAX_ROWS]; int n; };

struct Shared {
    Section sec[PG_COUNT];
    volatile int request;          // номер страницы + 1
    volatile int running;          // то же, пока идёт
    volatile bool stop;
    volatile int guiStep;
    volatile bool guiOk;
    char guiText[72];
    volatile float live;           // текущая скорость, Мбит/с
    volatile float peak;
    float graph[GRAPH_N];
    volatile int graphN;
    char liveName[48];
};
Shared* g = nullptr;
bool g_threadUp = false;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void catNum(char* d, u64 v, int cap) {
    char t[24]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    char r[24]; int j = 0;
    while (k) r[j++] = t[--k];
    r[j] = 0;
    scat(d, r, cap);
}
// Значение с одним знаком после запятой.
void catTenths(char* d, float v, int cap) {
    u64 t = (u64)(v * 10 + 0.5f);
    catNum(d, t / 10, cap);
    scat(d, ",", cap);
    catNum(d, t % 10, cap);
}

u64 nowMs() { return pit::ticks() * 1000 / (pit::hz() ? pit::hz() : 1000); }

Row& begin(int page, int i) {
    Row& r = g->sec[page].rows[i];
    r.state = RS_RUN;
    r.value[0] = 0;
    return r;
}
void done(Row& r, bool ok) { r.state = ok ? RS_OK : RS_FAIL; }
void fail(Row& r, const char* why) { scopy(r.value, why, sizeof(r.value)); done(r, false); }

void defineRows(int page, const char* const* names, int n) {
    Section& s = g->sec[page];
    s.n = n;
    for (int i = 0; i < n; ++i) { scopy(s.rows[i].name, names[i], sizeof(s.rows[i].name)); s.rows[i].value[0] = 0; s.rows[i].state = RS_WAIT; }
}

// Шаг, который обязан выполнить поток окна.
bool askGui(int step, char* out, int cap) {
    g->guiOk = false;
    g->guiText[0] = 0;
    g->guiStep = step;
    while (g->guiStep && !g->stop) sched::nap(5);
    scopy(out, g->guiText, cap);
    return g->guiOk;
}

// ---- Интернет ----
struct Transfer { u64 start, lastAt, lastGot; };

bool onProgress(void* ctx, u64 got, u64) {
    Transfer* t = (Transfer*)ctx;
    u64 now = nowMs();
    if (now - t->lastAt >= 200) {
        float mbit = (float)(got - t->lastGot) * 8.0f / 1000.0f / (float)(now - t->lastAt);
        g->live = mbit;
        if (mbit > g->peak) g->peak = mbit;
        int n = g->graphN;
        if (n < GRAPH_N) { g->graph[n] = mbit; g->graphN = n + 1; }
        t->lastAt = now;
        t->lastGot = got;
    }
    return !g->stop && now - t->start < DOWN_LIMIT_MS;
}

void download(int row, const char* url, const char* label) {
    Row& r = begin(PG_NET, row);
    scopy(g->liveName, label, sizeof(g->liveName));
    g->graphN = 0;
    g->live = 0;
    g->peak = 0;
    Transfer t{};
    t.start = t.lastAt = nowMs();
    u64 got = 0;
    net::http::Response resp;
    net::http::Options o;
    o.maxBody = 48ull << 20;
    o.progress = onProgress;
    o.ctx = &t;
    bool ok = net::http::get(url, resp, o);
    got = resp.len ? resp.len : t.lastGot;
    u64 ms = nowMs() - t.start;
    net::http::free(resp);
    if (!ms || got < 4096) { fail(r, !ok && resp.error[0] ? resp.error : "сервер не ответил"); return; }
    catTenths(r.value, (float)got * 8.0f / 1000.0f / (float)ms, sizeof(r.value));
    scat(r.value, " Мбит/с, ", sizeof(r.value));
    catNum(r.value, got >> 20, sizeof(r.value));
    scat(r.value, " МБ за ", sizeof(r.value));
    catTenths(r.value, (float)ms / 1000.0f, sizeof(r.value));
    scat(r.value, " с", sizeof(r.value));
    done(r, true);
    g->live = 0;
}

void upload(int row) {
    Row& r = begin(PG_NET, row);
    char* body = (char*)allocBytes(UP_BYTES + 1);
    if (!body) { fail(r, "не хватило памяти"); return; }
    memset(body, 'y', UP_BYTES);
    body[UP_BYTES] = 0;
    net::http::Response resp;
    net::http::Options o;
    o.method = "POST";
    o.postData = body;
    o.postType = "application/octet-stream";
    u64 t0 = nowMs();
    bool ok = net::http::get(UP_URL, resp, o);
    u64 ms = nowMs() - t0;
    if (ok && resp.status / 100 == 2 && ms) {
        catTenths(r.value, (float)UP_BYTES * 8.0f / 1000.0f / (float)ms, sizeof(r.value));
        scat(r.value, " Мбит/с", sizeof(r.value));
        done(r, true);
    } else fail(r, resp.error[0] ? resp.error : "сервер отказал");
    net::http::free(resp);
    freeBytes(body);
}

void pingRow(int row, u32 ip, const char* none) {
    Row& r = begin(PG_NET, row);
    if (!ip) { fail(r, none); return; }
    constexpr int TRIES = 5;
    int okN = 0, sum = 0, best = 1 << 30;
    for (int i = 0; i < TRIES && !g->stop; ++i) {
        int ms = net::ping(ip, 1000, i + 1);
        if (ms >= 0) { ++okN; sum += ms; if (ms < best) best = ms; }
    }
    if (!okN) { fail(r, "нет ответа"); return; }
    catNum(r.value, (u64)(sum / okN), sizeof(r.value));
    scat(r.value, " мс, лучшее ", sizeof(r.value));
    catNum(r.value, (u64)best, sizeof(r.value));
    scat(r.value, " мс, потери ", sizeof(r.value));
    catNum(r.value, (u64)((TRIES - okN) * 100 / TRIES), sizeof(r.value));
    scat(r.value, "%", sizeof(r.value));
    done(r, true);
}

void runNet() {
    static const char* const NAMES[] = { "Подключение", "Роутер", "Пинг до интернета", "DNS", "Соединение TCP", "Запрос HTTPS",
                                         "Загрузка без шифрования", "Загрузка через HTTPS", "Отдача через HTTPS" };
    defineRows(PG_NET, NAMES, 9);
    net::Netif* nif = net::primary();
    Row& r0 = begin(PG_NET, 0);
    if (!nif || !net::online()) { fail(r0, "сети нет"); return; }
    char ip[24];
    net::ipStr(nif->ip, ip);
    scopy(r0.value, nif->name, sizeof(r0.value)); scat(r0.value, ", ", sizeof(r0.value)); scat(r0.value, ip, sizeof(r0.value));
    done(r0, true);
    pingRow(1, nif->gw, "шлюза нет");
    if (g->stop) return;
    pingRow(2, PING_HOST, "");
    if (g->stop) return;

    Row& dns = begin(PG_NET, 3);
    u32 addr = 0;
    u64 t0 = nowMs();
    if (net::resolve("speed.cloudflare.com", addr)) {
        catNum(dns.value, nowMs() - t0, sizeof(dns.value));
        scat(dns.value, " мс", sizeof(dns.value));
        done(dns, true);
    } else fail(dns, "имя не найдено");

    Row& tcp = begin(PG_NET, 4);
    t0 = nowMs();
    int s = net::tcpConnect(addr ? addr : PING_HOST, 443, 5000);
    if (s >= 0) {
        catNum(tcp.value, nowMs() - t0, sizeof(tcp.value));
        scat(tcp.value, " мс", sizeof(tcp.value));
        done(tcp, true);
        net::tcpClose(s);
    } else fail(tcp, "не соединилось");

    Row& tls = begin(PG_NET, 5);
    net::http::Response resp;
    t0 = nowMs();
    bool ok = net::http::get(HTTPS_SMALL, resp);
    if (ok && resp.status / 100 == 2) {
        catNum(tls.value, nowMs() - t0, sizeof(tls.value));
        scat(tls.value, " мс с шифрованием", sizeof(tls.value));
        done(tls, true);
    } else fail(tls, resp.error[0] ? resp.error : "запрос не прошёл");
    net::http::free(resp);
    if (g->stop) return;
    download(6, HTTP_URL, "Загрузка без шифрования");
    if (g->stop) return;
    download(7, HTTPS_URL, "Загрузка через HTTPS");
    if (g->stop) return;
    upload(8);
}

// ---- Бенчи ----
void rate(Row& r, float v, const char* unit) {
    catTenths(r.value, v, sizeof(r.value));
    scat(r.value, unit, sizeof(r.value));
    done(r, true);
}

constexpr u64 RUN_MS = 400;

void benchInt(Row& r) {
    u64 ops = 0, t0 = nowMs();
    u32 x = 0x12345678;
    while (nowMs() - t0 < RUN_MS) {
        for (int i = 0; i < 1000000; ++i) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; }
        ops += 3000000;
    }
    asm volatile("" : : "r"(x));
    rate(r, (float)ops / 1000.0f / (float)(nowMs() - t0), " млн операций/с");
}

void benchFloat(Row& r) {
    u64 ops = 0, t0 = nowMs();
    volatile float sink = 0;
    while (nowMs() - t0 < RUN_MS) {
        float a = 1.5f;
        for (int i = 1; i < 1000000; ++i) a = sqrtf_(a * a + 1.0f / (float)i);
        sink = a;
        ops += 1000000;
    }
    (void)sink;
    rate(r, (float)ops / 1000.0f / (float)(nowMs() - t0), " млн корней/с");
}

void benchMemory(Row& r) {
    constexpr u64 SIZE = 32ull << 20;
    u8* a = (u8*)allocBytes(SIZE);
    u8* b = (u8*)allocBytes(SIZE);
    if (a && b) {
        // Приёмник тоже прогреваем: иначе меряется первое касание страниц, а не память.
        memset(a, 1, SIZE);
        memset(b, 2, SIZE);
        memcpy(b, a, SIZE);
        u64 copied = 0, t0 = nowMs();
        while (nowMs() - t0 < RUN_MS) { memcpy(b, a, SIZE); copied += SIZE; }
        u64 big = (copied >> 20) * 1000 / imax((int)(nowMs() - t0), 1);
        // Тот же замер на куске, который лежит в кеше: если он в разы быстрее, упираемся в ОЗУ.
        constexpr u64 SMALL = 1ull << 20;
        copied = 0;
        t0 = nowMs();
        while (nowMs() - t0 < RUN_MS) { memcpy(b, a, SMALL); copied += SMALL; }
        u64 small = (copied >> 20) * 1000 / imax((int)(nowMs() - t0), 1);
        catNum(r.value, big, sizeof(r.value));
        scat(r.value, " МБ/с, 1 МБ в кеше: ", sizeof(r.value));
        catNum(r.value, small, sizeof(r.value));
        scat(r.value, " МБ/с", sizeof(r.value));
        done(r, true);
    } else fail(r, "не хватило памяти");
    if (a) freeBytes(a);
    if (b) freeBytes(b);
}

void benchSha(Row& r) {
    constexpr u32 SIZE = 1u << 20;
    u8* buf = (u8*)allocBytes(SIZE);
    if (!buf) { fail(r, "не хватило памяти"); return; }
    memset(buf, 0x5A, SIZE);
    u64 n = 0, t0 = nowMs();
    br_sha256_context c;
    br_sha256_init(&c);
    while (nowMs() - t0 < RUN_MS) { br_sha256_update(&c, buf, SIZE); ++n; }
    u8 out[32];
    br_sha256_out(&c, out);
    freeBytes(buf);
    rate(r, (float)n * 1000.0f / (float)(nowMs() - t0), " МБ/с");
}

// Все ядра сразу: те же хеши, но столько потоков, сколько ядер. Помощники живут вечно,
// как и все потоки, и между замерами спят.
constexpr int MAX_HELPERS = smp::MAX_CPU;
volatile int g_helpRun = 0;
volatile u64 g_helpDone[MAX_HELPERS];
int g_helpers = 0;

[[noreturn]] void helper() {
    static volatile int nextSlot = 0;
    int slot = __atomic_fetch_add(&nextSlot, 1, __ATOMIC_RELAXED);
    constexpr u32 SIZE = 256 * 1024;
    u8* buf = (u8*)allocBytes(SIZE);
    if (buf) memset(buf, 0x5A, SIZE);
    for (;;) {
        if (!g_helpRun || !buf) { sched::nap(5); continue; }
        br_sha256_context c;
        br_sha256_init(&c);
        while (g_helpRun) { br_sha256_update(&c, buf, SIZE); g_helpDone[slot] = g_helpDone[slot] + SIZE; }
    }
}

void benchAllCores(Row& r) {
    int n = smp::count();
    while (g_helpers < n && g_helpers < MAX_HELPERS) {
        int id = sched::create(helper, 32 * 1024);
        if (id < 0) break;
        sched::setName(id, "TestTools, ядро");
        sched::setAnyCpu(id);
        ++g_helpers;
    }
    for (int i = 0; i < g_helpers; ++i) g_helpDone[i] = 0;
    u64 t0 = nowMs();
    g_helpRun = 1;
    sched::nap((u32)RUN_MS * 2);
    g_helpRun = 0;
    u64 ms = nowMs() - t0, sum = 0;
    for (int i = 0; i < g_helpers; ++i) sum += g_helpDone[i];
    catNum(r.value, (u64)n, sizeof(r.value));
    scat(r.value, " ядер, потоков ", sizeof(r.value));
    catNum(r.value, (u64)g_helpers, sizeof(r.value));
    scat(r.value, ": ", sizeof(r.value));
    catNum(r.value, (sum >> 20) * 1000 / imax((int)ms, 1), sizeof(r.value));
    scat(r.value, " МБ/с", sizeof(r.value));
    done(r, true);
}

void gradient(Surface& s) {
    for (int y = 0; y < s.h; ++y) {
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) row[x] = 0xFF000000u | (u32)(x * 255 / s.w) << 16 | (u32)(y * 255 / s.h) << 8 | (u32)((x ^ y) & 255);
    }
}

void benchImages(Row& rj, Row& rp) {
    Surface s;
    if (!s.alloc(1280, 720)) { fail(rj, "не хватило памяти"); fail(rp, "не хватило памяти"); return; }
    gradient(s);
    u64 size = 0, t0 = nowMs();
    u8* jpg = encodeJpeg(s, 87, size);
    u64 encMs = nowMs() - t0;
    if (jpg) {
        Surface d;
        t0 = nowMs();
        int runs = 0;
        while (nowMs() - t0 < RUN_MS) { if (decodeImage(jpg, size, d)) d.release(); ++runs; }
        u64 ms = nowMs() - t0;
        catNum(rj.value, ms / (u64)runs, sizeof(rj.value));
        scat(rj.value, " мс разбор, ", sizeof(rj.value));
        catNum(rj.value, encMs, sizeof(rj.value));
        scat(rj.value, " мс сжатие (720p)", sizeof(rj.value));
        done(rj, true);
        freeBytes(jpg);
    } else fail(rj, "не сжалось");
    t0 = nowMs();
    u8* png = encodePng(s, size);
    if (png) {
        catNum(rp.value, nowMs() - t0, sizeof(rp.value));
        scat(rp.value, " мс сжатие (720p)", sizeof(rp.value));
        done(rp, true);
        freeBytes(png);
    } else fail(rp, "не сжалось");
    s.release();
}

void benchNap(Row& r) {
    constexpr int N = 200;
    u64 worst = 0, t0 = nowMs();
    for (int i = 0; i < N; ++i) {
        u64 a = pit::ticks();
        sched::nap(1);
        u64 d = pit::ticks() - a;
        if (d > worst) worst = d;
    }
    catTenths(r.value, (float)(nowMs() - t0) / N, sizeof(r.value));
    scat(r.value, " мс в среднем, худшее ", sizeof(r.value));
    catNum(r.value, worst, sizeof(r.value));
    scat(r.value, " мс", sizeof(r.value));
    done(r, true);
}

void benchDisk(Row& r) {
    int dev = blk::systemDev();
    if (dev < 0) { fail(r, "системного диска нет"); return; }
    u8* buf = (u8*)allocBytes(DISK_CHUNK * SECTOR);
    if (!buf) { fail(r, "не хватило памяти"); return; }
    // Только чтение и с начала диска: на флешке живые данные пользователя.
    u64 total = 0, t0 = nowMs();
    u64 lba = 2048;
    bool ok = true;
    while (total < DISK_READ_BYTES && ok && !g->stop) {
        ok = blk::readDev(dev, lba, buf, DISK_CHUNK);
        lba += DISK_CHUNK;
        total += DISK_CHUNK * SECTOR;
    }
    u64 ms = nowMs() - t0;
    freeBytes(buf);
    if (ok && ms) rate(r, (float)(total >> 10) / 1024.0f * 1000.0f / (float)ms, " МБ/с");
    else fail(r, "чтение не удалось");
}

void guiRow(Row& r, int step) {
    char text[72];
    bool ok = askGui(step, text, sizeof(text));
    scopy(r.value, text, sizeof(r.value));
    done(r, ok);
}

void runBench() {
    static const char* const NAMES[] = { "Процессор, целые числа", "Процессор, дробные числа", "Память, копирование", "SHA-256", "SHA-256, все ядра",
                                         "JPEG", "PNG", "Планировщик, сон 1 мс", "Диск, чтение", "Диск, запись файла", "Отрисовка экрана" };
    defineRows(PG_BENCH, NAMES, 11);
    Row* R = g->sec[PG_BENCH].rows;
    begin(PG_BENCH, 0); benchInt(R[0]); if (g->stop) return;
    begin(PG_BENCH, 1); benchFloat(R[1]); if (g->stop) return;
    begin(PG_BENCH, 2); benchMemory(R[2]); if (g->stop) return;
    begin(PG_BENCH, 3); benchSha(R[3]); if (g->stop) return;
    begin(PG_BENCH, 4); benchAllCores(R[4]); if (g->stop) return;
    begin(PG_BENCH, 5); begin(PG_BENCH, 6); benchImages(R[5], R[6]); if (g->stop) return;
    begin(PG_BENCH, 7); benchNap(R[7]); if (g->stop) return;
    begin(PG_BENCH, 8); benchDisk(R[8]); if (g->stop) return;
    begin(PG_BENCH, 9); guiRow(R[9], GS_DISK_WRITE); if (g->stop) return;
    begin(PG_BENCH, 10); guiRow(R[10], GS_DRAW);
}

// ---- Тесты ----
void testHeap(Row& r) {
    constexpr int N = 64;
    u8* p[N];
    bool ok = true;
    for (int i = 0; i < N; ++i) {
        u64 size = 64ull << (i % 12);
        p[i] = (u8*)allocBytes(size);
        if (!p[i]) { ok = false; continue; }
        memset(p[i], i + 1, size);
    }
    for (int i = 0; i < N; ++i) {
        if (!p[i]) continue;
        u64 size = 64ull << (i % 12);
        if (p[i][0] != (u8)(i + 1) || p[i][size - 1] != (u8)(i + 1)) ok = false;
        freeBytes(p[i]);
    }
    scopy(r.value, ok ? "64 блока целы" : "блоки испорчены", sizeof(r.value));
    done(r, ok);
}

void testTimer(Row& r) {
    constexpr u64 WANT = 200, SLACK = 30;
    u64 t0 = nowMs();
    sched::nap((u32)WANT);
    u64 ms = nowMs() - t0;
    catNum(r.value, ms, sizeof(r.value));
    scat(r.value, " мс вместо 200", sizeof(r.value));
    done(r, ms >= WANT - 1 && ms <= WANT + SLACK);
}

void testImages(Row& rj, Row& rp) {
    Surface s;
    if (!s.alloc(320, 200)) { fail(rj, "не хватило памяти"); fail(rp, "не хватило памяти"); return; }
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) s.row(y)[x] = 0xFF000000u | (u32)(x * 255 / s.w) << 16 | (u32)(y * 255 / s.h) << 8 | 0x40;
    u64 n = 0;
    Surface d;
    u8* j = encodeJpeg(s, 90, n);
    bool ok = j && decodeImage(j, n, d) && d.w == s.w && d.h == s.h;
    int worst = 0;
    if (ok) for (int y = 0; y < s.h; y += 7) for (int x = 0; x < s.w; x += 7) {
        int e = iabs((int)((s.row(y)[x] >> 16) & 255) - (int)((d.row(y)[x] >> 16) & 255));
        if (e > worst) worst = e;
    }
    constexpr int JPEG_WORST = 24;
    if (ok) { scopy(rj.value, "отличие ", sizeof(rj.value)); catNum(rj.value, (u64)worst, sizeof(rj.value)); }
    else scopy(rj.value, "не разобрался", sizeof(rj.value));
    done(rj, ok && worst <= JPEG_WORST);
    if (d.px) d.release();
    if (j) freeBytes(j);
    d = Surface{};
    u8* p = encodePng(s, n);
    ok = p && decodeImage(p, n, d) && d.w == s.w;
    if (ok) for (int y = 0; y < s.h; ++y) if (memcmp(d.row(y), s.row(y), (u64)s.w * 4)) ok = false;
    scopy(rp.value, ok ? "совпало точка в точку" : "картинка изменилась", sizeof(rp.value));
    done(rp, ok);
    if (d.px) d.release();
    if (p) freeBytes(p);
    s.release();
}

void testRandom(Row& r) {
    u8 a[32], b[32];
    net::tls::randomBytes(a, 32);
    net::tls::randomBytes(b, 32);
    bool ok = memcmp(a, b, 32) != 0;
    scopy(r.value, ok ? "числа разные" : "числа повторились", sizeof(r.value));
    done(r, ok);
}

void runTests() {
    static const char* const NAMES[] = { "Память", "Таймер", "JPEG туда и обратно", "PNG туда и обратно", "Случайные числа", "Стек потока",
                                         "Файлы", "Системный раздел", "Чтение с диска", "Звук", "Сеть", "Интернет", "HTTPS" };
    defineRows(PG_TEST, NAMES, 13);
    Row* R = g->sec[PG_TEST].rows;
    begin(PG_TEST, 0); testHeap(R[0]);
    begin(PG_TEST, 1); testTimer(R[1]);
    begin(PG_TEST, 2); begin(PG_TEST, 3); testImages(R[2], R[3]);
    begin(PG_TEST, 4); testRandom(R[4]);
    begin(PG_TEST, 5);
    scopy(R[5].value, sched::stackOk() ? "не тронут" : "испорчен", sizeof(R[5].value));
    done(R[5], sched::stackOk());
    if (g->stop) return;
    begin(PG_TEST, 6); guiRow(R[6], GS_FILES);
    if (g->stop) return;
    begin(PG_TEST, 7);
    if (fs::mounted()) { scopy(R[7].value, fs::lastSaveOk() || !fs::unsaved() ? "подключён, сохранение работает" : "подключён, сохранение не удалось", sizeof(R[7].value)); done(R[7], fs::lastSaveOk() || !fs::unsaved()); }
    else fail(R[7], "не подключён, изменения не сохранятся");
    begin(PG_TEST, 8);
    {
        u8* buf = (u8*)allocBytes(SECTOR);
        int dev = blk::systemDev();
        bool ok = buf && dev >= 0 && blk::readDev(dev, 0, buf, 1);
        scopy(R[8].value, ok ? "сектор прочитан" : "не читается", sizeof(R[8].value));
        done(R[8], ok);
        if (buf) freeBytes(buf);
    }
    begin(PG_TEST, 9);
    scopy(R[9].value, hda::ready() ? "карта отвечает" : "звуковой карты нет", sizeof(R[9].value));
    done(R[9], hda::ready());
    begin(PG_TEST, 10);
    net::Netif* nif = net::primary();
    bool on = nif && net::online();
    scopy(R[10].value, on ? nif->name : "сети нет", sizeof(R[10].value));
    done(R[10], on);
    begin(PG_TEST, 11);
    int ms = on ? net::ping(PING_HOST, 1500, 1) : -1;
    if (ms >= 0) { catNum(R[11].value, (u64)ms, sizeof(R[11].value)); scat(R[11].value, " мс", sizeof(R[11].value)); done(R[11], true); }
    else fail(R[11], "нет ответа");
    begin(PG_TEST, 12);
    net::http::Response resp;
    bool ok = on && net::http::get(HTTPS_SMALL, resp) && resp.status / 100 == 2;
    scopy(R[12].value, ok ? "сертификат и ответ в порядке" : (resp.error[0] ? resp.error : "запрос не прошёл"), sizeof(R[12].value));
    done(R[12], ok);
    net::http::free(resp);
}

[[noreturn]] void worker() {
    for (;;) {
        int req = g->request;
        if (!req) { sched::nap(30); continue; }
        g->request = 0;
        g->running = req;
        g->stop = false;
        if (req - 1 == PG_NET) runNet();
        else if (req - 1 == PG_BENCH) runBench();
        else runTests();
        for (int i = 0; i < g->sec[req - 1].n; ++i) {
            Row& r = g->sec[req - 1].rows[i];
            if (r.state == RS_RUN || r.state == RS_WAIT) { r.state = RS_WAIT; }
        }
        g->live = 0;
        g->running = 0;
    }
}

// Шаги, которые выполняются в потоке окна. Окно на это время замирает, поэтому они короткие.
void stepDraw() {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    u64 ms = gui::benchRedraw(DRAW_FRAMES) * 1000 / hz;
    catNum(g->guiText, ms ? (u64)DRAW_FRAMES * 1000 / ms : 0, sizeof(g->guiText));
    scat(g->guiText, " кадров/с", sizeof(g->guiText));
    g->guiOk = ms != 0;
}

void stepDiskWrite() {
    fs::Node* h = homeDir();
    u8* buf = (u8*)allocBytes(DISK_WRITE_BYTES);
    if (!h || !buf) { scopy(g->guiText, "негде писать", sizeof(g->guiText)); if (buf) freeBytes(buf); return; }
    memset(buf, 0xA5, DISK_WRITE_BYTES);
    u64 t0 = nowMs();
    bool ok = writeAll(h, ".testtools-write", (const char*)buf, (int)DISK_WRITE_BYTES);
    u64 ms = nowMs() - t0;
    if (fs::Node* f = fs::find(h, ".testtools-write")) fs::remove(f);
    freeBytes(buf);
    if (ok && ms) {
        catTenths(g->guiText, (float)(DISK_WRITE_BYTES >> 10) / 1024.0f * 1000.0f / (float)ms, sizeof(g->guiText));
        scat(g->guiText, " МБ/с", sizeof(g->guiText));
        // Без домашней папки на диске файл лёг в память, и это не скорость диска.
        if (!h->ext) scat(g->guiText, " (в память, не на диск)", sizeof(g->guiText));
    }
    else if (ok) scopy(g->guiText, "быстрее таймера, в память", sizeof(g->guiText));
    else scopy(g->guiText, "запись не удалась", sizeof(g->guiText));
    g->guiOk = ok;
}

void stepFiles() {
    static const char DATA[] = "ЫвакОС проверяет файлы";
    fs::Node* dir = fs::mkdirs("/tmp");
    bool ok = dir && writeAll(dir, ".testtools-check", DATA, (int)sizeof(DATA));
    fs::Node* f = ok ? fs::find(dir, ".testtools-check") : nullptr;
    char back[sizeof(DATA)];
    ok = f && fs::readAt(f, 0, back, sizeof(DATA)) == (i64)sizeof(DATA) && !memcmp(back, DATA, sizeof(DATA));
    if (f) ok = fs::remove(f) && ok;
    scopy(g->guiText, ok ? "создан, прочитан, удалён" : "файл не прошёл круг", sizeof(g->guiText));
    g->guiOk = ok;
}

class TestTools : public Form {
public:
    NavList* nav;
    Button* run;
    int page = PG_NET;
    bool wasRunning = false;

    TestTools() : Form("TestTools", 980, 680) {
        minW = 760; minH = 520;
        nav = add(new NavList());
        nav->add("Интернет", "globe");
        nav->add("Бенчи", "gauge");
        nav->add("Тесты", "circle-check");
        TestTools* self = this;
        nav->onSelect = [self](int i) { self->page = i; self->syncButton(); self->invalidate(); };
        run = add(new Button("Запустить", BTN_PRIMARY, "play"));
        run->onClick = [self]() { self->toggle(); };
        setTimer(100);
        layout();
    }
    ~TestTools() override { if (g) { g->stop = true; g->guiStep = GS_NONE; } }

    void layout() override {
        nav->r = Rect(12, 16, 220, clientH() - 32);
        run->setRect(Rect(clientW() - 196, 22, 164, 40));
    }

    void onTimer() override {
        Form::onTimer();
        if (!g) return;
        int s = g->guiStep;
        if (s) {
            if (s == GS_DRAW) stepDraw();
            else if (s == GS_DISK_WRITE) stepDiskWrite();
            else if (s == GS_FILES) stepFiles();
            g->guiStep = GS_NONE;
        }
        syncButton();
        // Последний кадр нужен и после конца замера, иначе застынет шаг в работе.
        if (g->running || wasRunning) invalidate();
        wasRunning = g->running != 0;
    }

    void syncButton() {
        bool busy = g && g->running;
        const char* want = !busy ? "Запустить" : g->running - 1 == page ? "Остановить" : "Занято";
        if (strcmp(run->text, want)) run->setText(want);
    }

    void toggle() {
        if (!ensure()) return;
        if (g->running) { if (g->running - 1 == page) g->stop = true; return; }
        g->request = page + 1;
        g->running = page + 1;
        invalidate();
    }

    bool ensure() {
        if (!g) {
            g = (Shared*)allocBytes(sizeof(Shared));
            if (!g) return false;
            memset(g, 0, sizeof(Shared));
        }
        if (!g_threadUp) {
            int id = sched::create(worker, 128 * 1024);
            if (id < 0) { notify("TestTools", "Не удалось запустить поток замеров.", "gauge", N_WARN); return false; }
            sched::setName(id, "TestTools");
            sched::setAnyCpu(id);
            g_threadUp = true;
        }
        return true;
    }

    void paintGraph(Painter& p, Rect r) {
        const Theme& t = theme();
        p.fillRound(r, RADIUS_S, t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        char num[32] = "";
        bool live = g && g->running - 1 == PG_NET && g->liveName[0] && g->live > 0;
        float peak = g ? g->peak : 0;
        if (live) catTenths(num, g->live, sizeof(num));
        else if (peak > 0) catTenths(num, peak, sizeof(num));
        else scopy(num, "-", sizeof(num));
        p.text(r.x + 18, r.y + 10, num, font(40, 800), t.text);
        p.text(r.x + 22, r.y + 64, live || peak <= 0 ? "Мбит/с" : "Мбит/с, пик последней загрузки", fonts().small, t.textDim);
        if (live) p.textIn(Rect(r.x + 240, r.y + 12, r.w - 256, 22), g->liveName, fonts().bodySemi, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
        if (!g || g->graphN < 2) return;
        Rect plot(r.x + 240, r.y + 38, r.w - 256, r.h - 50);
        float top = 1;
        int n = g->graphN;
        for (int i = 0; i < n; ++i) if (g->graph[i] > top) top = g->graph[i];
        float px = 0, py = 0;
        for (int i = 0; i < n; ++i) {
            float x = plot.x + (float)plot.w * (float)i / (float)(GRAPH_N - 1);
            float y = plot.bottom() - (float)plot.h * g->graph[i] / top;
            if (i) p.line(px, py, x, y, 2, t.accent);
            px = x; py = y;
        }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, 244, clientH()), t.sidebar);
        p.fill(Rect(244, 0, 2, clientH()), t.ink);
        static const char* const TITLES[PG_COUNT] = { "Интернет", "Бенчи", "Тесты" };
        static const char* const NOTES[PG_COUNT] = {
            "Скорость, пинг и DNS. Качает данные с thinkbroadband.com и speed.cloudflare.com.",
            "Сколько выдаёт это железо. Запись создаёт на диске временный файл на 4 МБ.",
            "Проверка основных частей системы. Ничего не меняет.",
        };
        int x = 276, w = clientW() - x - 32, y = 22;
        p.text(x, y, TITLES[page], font(40, 800), t.text);
        p.textIn(Rect(x, y + 50, w, 22), NOTES[page], F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y += 84;
        if (page == PG_NET) {
            paintGraph(p, Rect(x, y, w, 104));
            y += 120;
        }
        const Section* s = g ? &g->sec[page] : nullptr;
        if (!s || !s->n) {
            p.textIn(Rect(x, y, w, 60), "Нажмите \"Запустить\".", F.body, t.textDim, AL_LEFT | AL_VCENTER);
            return;
        }
        int rowH = imin(36, (clientH() - y - 16) / imax(s->n, 1));
        Rect card(x, y, w, rowH * s->n + 8);
        p.fillRound(card, RADIUS_S, t.card);
        p.strokeRound(card, RADIUS_S, 2, t.ink);
        for (int i = 0; i < s->n; ++i) {
            const Row& r = s->rows[i];
            int ry = y + 4 + i * rowH;
            if (i) p.fill(Rect(x + 14, ry, w - 28, 1), withAlpha(t.ink, 30));
            const char* ic = r.state == RS_OK ? "circle-check" : r.state == RS_FAIL ? "x" : r.state == RS_RUN ? "hourglass" : "circle";
            Color c = r.state == RS_OK ? t.success : r.state == RS_FAIL ? t.danger : t.textDim;
            p.icon(ic, 18, x + 14, ry + (rowH - 18) / 2, c);
            p.textIn(Rect(x + 42, ry, 250, rowH), r.name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(x + 296, ry, w - 310, rowH), r.value, F.bodySemi, r.state == RS_FAIL ? t.danger : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }
};
TestTools* g_tools = nullptr;
}

Window* launchTestTools(const char*) {
    for (int i = 0; i < wm::count(); ++i)
        if (wm::at(i) == g_tools && g_tools) { g_tools->requestFocus(); return g_tools; }
    g_tools = new TestTools();
    g_tools->centerOn(nullptr);
    wm::add(g_tools, true);
    return g_tools;
}
}
