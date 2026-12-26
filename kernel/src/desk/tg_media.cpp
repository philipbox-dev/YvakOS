// ЫвакОС - картинки Телеграма вне потока интерфейса.
//
// Jpeg на 1280 точек считается десятки миллисекунд, и пока он считался прямо в
// обработчике события, лента вставала на каждом фото. Теперь разбор и сжатие идут
// в своём потоке, а интерфейс только забирает готовое.
//
// Кеш лежит в ~/.telegram/cache: без него каждый запуск заново качал все аватарки
// и фото. Пишем по одному файлу за раз и не чаще WRITE_GAP_MS: запись на флешку идёт
// через поток USB, и пачка файлов подряд снова превратилась бы во фриз. Лента чатов
// идёт той же очередью в ~/.telegram/chats, см. tg_history.cpp.
#include "applist.hpp"
#include "fileutil.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../fs/ramfs.hpp"
#include "../cpu/smp.hpp"
#include "../lib/lock.hpp"
#include "../lib/string.h"
#include "../sched/sched.hpp"
#include "../ui/image.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int QUEUE = 128, MAX_WRITES = 256, MAX_WORKERS = 4, SEND_RESERVE = 8;
constexpr int PHOTO_SIDE = 2560, JPEG_QUALITY = 87;
constexpr u32 MAX_PHOTO_FILE = 10u << 20;
constexpr u64 WRITE_GAP_MS = 50;
// Домашняя папка теперь на разделе данных в десятки гигабайт. Старый предел в 32 МБ
// остался от снимка на 175 МБ и выбрасывал фото быстрее, чем человек их листал.
constexpr u64 HISTORY_LIMIT = 512ull << 20, HISTORY_TRIM = 384ull << 20;
constexpr u64 PENDING_LIMIT = 128ull << 20;

enum JobKind : u8 { J_DECODE, J_SEND_FILE, J_SEND_SURFACE };

struct Job {
    JobKind kind;
    u64 token;
    u8* data;
    u32 size;
    int w, h;
    bool jpeg, asFile;
    PeerKey to;
    Surface src;
    char* caption;
};
struct Done {
    JobKind kind;
    u64 token;
    bool ok;
    Surface img;
    u8* data;
    u32 size;
    PeerKey to;
    bool asFile;
    char* caption;
};
struct Write { char name[20]; u8* data; u32 size; bool history; };

Lock g_lock;
Job g_jobs[QUEUE];
Done g_done[QUEUE];
int g_jobHead = 0, g_jobN = 0, g_doneHead = 0, g_doneN = 0;
bool g_threadUp = false;

Write g_writes[MAX_WRITES];
int g_writeHead = 0, g_writeN = 0;
u64 g_lastWrite = 0;
u64 g_cacheBytes = 0, g_historyBytes = 0, g_pendingBytes = 0;
bool g_cacheCounted = false, g_historyCounted = false;

u8* encodePhoto(const Surface& full, u64& outSize) {
    int side = imax(full.w, full.h);
    if (side <= PHOTO_SIDE) return encodeJpeg(full, JPEG_QUALITY, outSize);
    Surface small;
    int w = imax(1, (int)((i64)full.w * PHOTO_SIDE / side)), h = imax(1, (int)((i64)full.h * PHOTO_SIDE / side));
    if (!small.alloc(w, h)) return nullptr;
    scaleInto(full, small, false);
    u8* out = encodeJpeg(small, JPEG_QUALITY, outSize);
    small.release();
    return out;
}

void finish(Done& d) {
    Guard g(g_lock);
    if (g_doneN < QUEUE) {
        g_done[(g_doneHead + g_doneN++) % QUEUE] = d;
        return;
    }
    // Очередь готового переполнена, только если интерфейс встал: отдавать некому.
    d.img.release();
    if (d.data) freeBytes(d.data);
}

void runDecode(const Job& j) {
    Done d{};
    d.kind = J_DECODE;
    d.token = j.token;
    Surface full;
    if (decodeImage(j.data, j.size, full)) {
        if (j.w <= 0) {
            d.img = full;
            d.ok = true;
        } else {
            if (d.img.alloc(j.w, j.h)) {
                scaleInto(full, d.img, true);
                d.ok = true;
            }
            full.release();
        }
    }
    freeBytes(j.data);
    finish(d);
}

void runSend(Job& j) {
    Done d{};
    d.kind = j.kind;
    d.to = j.to;
    d.token = j.token;
    d.asFile = j.asFile;
    d.caption = j.caption;
    if (j.kind == J_SEND_SURFACE) {
        u64 n = 0;
        d.data = encodePhoto(j.src, n);
        d.size = (u32)n;
        j.src.release();
    } else {
        // Готовый маленький jpeg не пережимаем: качество только упадёт.
        Surface full;
        if (decodeImage(j.data, j.size, full)) {
            if (j.jpeg && imax(full.w, full.h) <= PHOTO_SIDE && j.size <= MAX_PHOTO_FILE) {
                d.data = j.data;
                d.size = j.size;
                j.data = nullptr;
            } else {
                u64 n = 0;
                d.data = encodePhoto(full, n);
                d.size = (u32)n;
            }
            full.release();
        }
        if (j.data) freeBytes(j.data);
    }
    d.ok = d.data != nullptr;
    finish(d);
}

bool takeJob(Job& out) {
    Guard g(g_lock);
    if (!g_jobN) return false;
    out = g_jobs[g_jobHead];
    g_jobHead = (g_jobHead + 1) % QUEUE;
    --g_jobN;
    return true;
}

[[noreturn]] void thread() {
    for (;;) {
        Job j;
        if (!takeJob(j)) { sched::nap(4); continue; }
        if (j.kind == J_DECODE) runDecode(j);
        else runSend(j);
    }
}

bool pushJob(const Job& j) {
    if (!g_threadUp) {
        // Каждому потоку своё ядро: фото в чате разбираются параллельно, а интерфейс
        // на первом ядре вообще этого не замечает.
        int workers = iclamp(smp::count() - 1, 1, MAX_WORKERS);
        for (int i = 0; i < workers; ++i) {
            int id = sched::create(thread, 256 * 1024);
            if (id < 0) { if (!i) return false; break; }
            sched::setName(id, "Картинки Телеграма");
            sched::setAnyCpu(id);
        }
        g_threadUp = true;
    }
    Guard g(g_lock);
    // Лента с сотней аватаров забивала очередь, и отправленная картинка терялась без
    // единого слова. Несколько мест всегда держим для того, что человек просил сам.
    if (g_jobN >= (j.kind == J_DECODE ? QUEUE - SEND_RESERVE : QUEUE)) return false;
    g_jobs[(g_jobHead + g_jobN++) % QUEUE] = j;
    return true;
}

void cacheName(const FileRef& f, char* out) {
    static const char HEX[] = "0123456789abcdef";
    u64 v = (u64)f.id;
    for (int i = 0; i < 16; ++i) out[i] = HEX[(v >> (60 - i * 4)) & 15];
    // У одного фото несколько размеров, а id общий.
    out[16] = f.thumb[0] ? f.thumb[0] : '0';
    out[17] = 0;
}

fs::Node* cacheDir(bool create) {
    fs::Node* h = homeDir();
    fs::Node* d = h ? fs::find(h, ".telegram") : nullptr;
    if (!d) return nullptr;
    fs::Node* c = fs::find(d, "cache");
    if (!c && create) c = fs::mkdir(d, "cache");
    return c;
}

fs::Node* oldestFile(fs::Node* dir) {
    fs::Node* best = nullptr;
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling)
        if (!best || c->mtime < best->mtime) best = c;
    return best;
}

// Времени чтения мы не храним, поэтому выносим то, что записано раньше всего.
void trimDir(fs::Node* dir, u64& bytes, bool& counted, u64 limit, u64 target) {
    fs::list(dir);
    if (!counted) {
        counted = true;
        for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) bytes += fs::sizeOf(c);
    }
    if (bytes < limit) return;
    while (bytes > target) {
        fs::Node* c = oldestFile(dir);
        if (!c) break;
        u64 size = fs::sizeOf(c);
        if (!fs::remove(c)) break;
        bytes = bytes > size ? bytes - size : 0;
    }
}

void writeHistory(const Write& w) {
    fs::Node* dir = tgHistoryDir(true);
    if (!dir) return;
    trimDir(dir, g_historyBytes, g_historyCounted, HISTORY_LIMIT, HISTORY_TRIM);
    if (fs::Node* old = fs::find(dir, w.name)) {
        u64 was = fs::sizeOf(old);
        if (fs::write(old, (const char*)w.data, w.size, false))
            g_historyBytes = g_historyBytes - (g_historyBytes > was ? was : g_historyBytes) + w.size;
    } else if (writeAll(dir, w.name, (const char*)w.data, (int)w.size)) {
        g_historyBytes += w.size;
    }
}

void pumpWrites() {
    if (!g_writeN) return;
    u64 now = wm::nowMs();
    if (now - g_lastWrite < WRITE_GAP_MS) return;
    g_lastWrite = now;
    Write w = g_writes[g_writeHead];
    g_writeHead = (g_writeHead + 1) % MAX_WRITES;
    --g_writeN;
    g_pendingBytes -= w.size;
    fs::setQuiet(true);
    if (w.history) {
        writeHistory(w);
    } else if (fs::Node* dir = cacheDir(true)) {
        u64 limit = (u64)iclamp(cfgInt("tg.cacheGb", 4), 1, 16) << 30;
        trimDir(dir, g_cacheBytes, g_cacheCounted, limit, limit / 4 * 3);
        if (writeAll(dir, w.name, (const char*)w.data, (int)w.size)) g_cacheBytes += w.size;
    }
    fs::setQuiet(false);
    freeBytes(w.data);
}

void wipeDir(fs::Node* dir) {
    if (!dir) return;
    fs::list(dir);
    while (fs::Node* c = dir->firstChild) if (!fs::remove(c)) break;
}
}

fs::Node* tgHistoryDir(bool create) {
    fs::Node* h = homeDir();
    fs::Node* d = h ? fs::find(h, ".telegram") : nullptr;
    if (!d) return nullptr;
    fs::Node* c = fs::find(d, "chats");
    if (!c && create) c = fs::mkdir(d, "chats");
    return c;
}

bool tgQueueHistory(const char* name, u8* data, u32 size) {
    if (g_writeN >= MAX_WRITES || g_pendingBytes + size > PENDING_LIMIT) { freeBytes(data); return false; }
    Write w{};
    int k = 0;
    for (; name[k] && k < 19; ++k) w.name[k] = name[k];
    w.data = data;
    w.size = size;
    w.history = true;
    g_writes[(g_writeHead + g_writeN++) % MAX_WRITES] = w;
    g_pendingBytes += size;
    return true;
}

void tgCacheWipe() {
    while (g_writeN) {
        freeBytes(g_writes[g_writeHead].data);
        g_writeHead = (g_writeHead + 1) % MAX_WRITES;
        --g_writeN;
    }
    g_pendingBytes = g_cacheBytes = g_historyBytes = 0;
    g_cacheCounted = g_historyCounted = false;
    fs::setQuiet(true);
    wipeDir(cacheDir(false));
    wipeDir(tgHistoryDir(false));
    fs::setQuiet(false);
}

u64 tgCacheBytes() {
    u64 total = 0;
    fs::Node* dirs[] = { cacheDir(false), tgHistoryDir(false) };
    for (fs::Node* d : dirs) {
        if (!d) continue;
        fs::list(d);
        for (fs::Node* c = d->firstChild; c; c = c->nextSibling) total += fs::sizeOf(c);
    }
    return total;
}

void tgMarkRead(PeerKey p, int maxId) {
    if (cfgInt("tg.readMark", 1)) markRead(p, maxId);
}

bool tgDecode(u64 token, u8* data, u32 size, int w, int h) {
    Job j{};
    j.kind = J_DECODE;
    j.token = token;
    j.data = data;
    j.size = size;
    j.w = w;
    j.h = h;
    if (pushJob(j)) return true;
    freeBytes(data);
    return false;
}

bool tgCacheRead(const FileRef& f, u8*& data, u32& size) {
    char name[20];
    cacheName(f, name);
    fs::Node* dir = cacheDir(false);
    fs::Node* n = dir ? fs::find(dir, name) : nullptr;
    if (!n) return false;
    u64 len = fs::sizeOf(n);
    if (!len || len > (64u << 20)) return false;
    data = (u8*)allocBytes(len);
    if (!data) return false;
    if (fs::readAt(n, 0, data, len) != (i64)len) { freeBytes(data); data = nullptr; return false; }
    size = (u32)len;
    return true;
}

void tgCacheWrite(const FileRef& f, const u8* data, u32 size) {
    if (!size || g_writeN >= MAX_WRITES || g_pendingBytes + size > PENDING_LIMIT) return;
    Write w{};
    cacheName(f, w.name);
    w.data = (u8*)allocBytes(size);
    if (!w.data) return;
    memcpy(w.data, data, size);
    w.size = size;
    g_writes[(g_writeHead + g_writeN++) % MAX_WRITES] = w;
    g_pendingBytes += size;
}

namespace {
char* copyCaption(const char* s) {
    if (!s || !s[0]) return nullptr;
    u64 n = strlen(s) + 1;
    char* c = (char*)allocBytes(n);
    if (c) memcpy(c, s, n);
    return c;
}

void sendFailed(u64 token, char* caption) {
    if (caption) freeBytes(caption);
    tgUploadGone(token);
    notify("Ывакграм", "Не получилось подготовить картинку.", "app-telegram", N_WARN);
}
}

void tgSendEncoded(PeerKey to, u8* data, u32 size, bool jpeg, const char* caption, u64 token) {
    Job j{};
    j.kind = J_SEND_FILE;
    j.to = to;
    j.data = data;
    j.size = size;
    j.jpeg = jpeg;
    j.token = token;
    j.caption = copyCaption(caption);
    if (!pushJob(j)) { freeBytes(data); sendFailed(token, j.caption); }
}

void tgSendCopy(PeerKey to, const Surface& s, const char* caption, u64 token, bool asFile) {
    Job j{};
    j.kind = J_SEND_SURFACE;
    j.to = to;
    j.token = token;
    j.asFile = asFile;
    if (!j.src.alloc(s.w, s.h)) { sendFailed(token, nullptr); return; }
    j.caption = copyCaption(caption);
    for (int y = 0; y < s.h; ++y) memcpy(j.src.row(y), s.row(y), (u64)s.w * 4);
    if (!pushJob(j)) { j.src.release(); sendFailed(token, j.caption); }
}

void tgMediaPump() {
    for (;;) {
        Done d;
        {
            Guard g(g_lock);
            if (!g_doneN) break;
            d = g_done[g_doneHead];
            g_doneHead = (g_doneHead + 1) % QUEUE;
            --g_doneN;
        }
        if (d.kind == J_DECODE) {
            if (tgAvatarReady(d.token, d.img, d.ok)) continue;
            if (tgPhotoReady(d.token, d.img, d.ok)) continue;
            if (tgProfileImageReady(d.token, d.img, d.ok)) continue;
            if (tgSendDialogReady(d.token, d.img, d.ok)) continue;
            if (!g_tg.view.imageReady(d.token, d.img, d.ok)) d.img.release();
        } else if (d.ok) {
            tgUploadSized(d.token, (int)(d.size >> 10));
            upload(d.to, d.asFile ? "image.jpg" : "photo.jpg", "image/jpeg", d.data, d.size, !d.asFile, d.caption ? d.caption : "", d.token);
            if (d.caption) freeBytes(d.caption);
        } else {
            sendFailed(d.token, d.caption);
        }
    }
    pumpWrites();
    if (g_tg.open.kind != P_NONE) tgHistoryAutosave();
}

fs::Node* tgDownloads() {
    fs::Node* base = userDir("Загрузки");
    if (!base) return nullptr;
    fs::Node* d = fs::find(base, "yvaktelegram");
    return d ? d : fs::mkdir(base, "yvaktelegram");
}
}
