// ЫвакОС - реализация системных вызовов.
#include "syscall.hpp"
#include "sched/sched.hpp"
#include "cpu/pit.hpp"
#include "apps/process.hpp"
#include "fs/ramfs.hpp"
#include "net/http.hpp"
#include "lib/klog.hpp"
#include "lib/string.h"
#include "cpu/fpu.hpp"
#include "lx/internal.hpp"
#include "drivers/rtc.hpp"
#include "mem/pmm.hpp"
#include "cpu/smp.hpp"
#include "net/tls.hpp"
#include "ui/theme.hpp"
#include "desk/api.hpp"
#include "version.hpp"

namespace yvak::syscall {
using namespace yvak;

namespace {
char g_out[2048];
volatile u32 g_oh = 0, g_ot = 0;

void put(char c) {
    u32 nx = (g_oh + 1) % sizeof(g_out);
    if (nx == g_ot) return;
    g_out[g_oh] = c;
    g_oh = nx;
}
}

namespace {
constexpr u64 URL_MAX = 2048, POST_MAX = 1 << 20;

i64 httpCall(interrupts::Registers* r) {
    const char* uurl = reinterpret_cast<const char*>(r->rdi);
    char* buf = reinterpret_cast<char*>(r->rsi);
    u64 cap = r->rdx;
    const char* body = reinterpret_cast<const char*>(r->r10);
    u64 blen = r->r8;
    if (!process::userRange(uurl, 1) || (cap && !process::userRange(buf, cap))) return -1;
    if (body && (blen > POST_MAX || !process::userRange(body, blen))) return -1;
    char url[URL_MAX];
    u64 i = 0;
    for (; i < URL_MAX - 1 && process::userRange(uurl + i, 1) && uurl[i]; ++i) url[i] = uurl[i];
    url[i] = 0;
    char* post = nullptr;
    if (body) {
        post = new char[blen + 1];
        for (u64 k = 0; k < blen; ++k) post[k] = body[k];
        post[blen] = 0;
    }
    net::http::Options o;
    o.maxBody = cap < (16ull << 20) ? cap + 1 : (16ull << 20);
    if (post) { o.method = "POST"; o.postData = post; o.postType = "application/json"; }
    net::http::Response resp;
    // Ждать сеть приходится долго: на это время разрешаем прерывания, как у потоков ядра.
    asm volatile("sti");
    bool ok = net::http::get(url, resp, o);
    asm volatile("cli");
    delete[] post;
    i64 ret;
    if (!ok) ret = -1;
    else if (resp.status >= 400) ret = -(i64)resp.status;
    else {
        u64 n = resp.len < cap ? resp.len : cap;
        for (u64 k = 0; k < n; ++k) buf[k] = (char)resp.body[k];
        if (n < cap) buf[n] = 0;
        ret = (i64)n;
    }
    net::http::free(resp);
    return ret;
}
}

bool hasSlash(const char* s) { for (; *s; ++s) if (*s == '/') return true; return false; }


namespace {
// Строка программы в буфер ядра: до cap-1 байт, обрезается по нулю. false - чужой адрес.
bool copyInString(u64 up, char* out, int cap) {
    const char* p = reinterpret_cast<const char*>(up);
    int i = 0;
    for (; i < cap - 1; ++i) {
        if (!process::userRange(p + i, 1)) return false;
        if (!p[i]) break;
        out[i] = p[i];
    }
    out[i] = 0;
    return true;
}

// Раскладки структур совпадают с userland/yvakos.h (yv_time, yv_theme_info, yv_sysinfo).
struct UTime { i32 year, month, day, hour, minute, second, weekday; };
struct UTheme { u32 dark, accent, onAccent, window, card, text, textDim, border, danger, success, warning; };
struct USysinfo { u64 memTotal, memFree, uptimeMs; u32 cpus, screenW, screenH, reserved; char version[64]; };

i64 fsList(u64 up, u64 cap) {
    if (!cap || !process::userRange(reinterpret_cast<void*>(up), cap)) return -1;
    char* out = reinterpret_cast<char*>(up);
    u64 n = 0;
    int count = 0;
    for (fs::Node* c = fs::root()->firstChild; c; c = c->nextSibling) {
        if (c->isDir) continue;
        u64 len = strlen(c->name);
        if (n + len + 1 >= cap) break;
        memcpy(out + n, c->name, len);
        n += len;
        out[n++] = '\n';
        ++count;
    }
    out[n < cap ? n : cap - 1] = 0;
    return count;
}
}

// Регистры FPU и SSE программы: код интерфейса ядра (шрифты, холст) собран с SSE и
// затёр бы XMM программы посреди её расчёта (Мандельброт считает в double).
struct ProgFpu {
    alignas(fpu::STATE_ALIGN) u8 area[fpu::STATE_SIZE];
    bool held = false;
    ProgFpu() { if (fpu::available()) { memset(area + 512, 0, 64); fpu::save(area); held = true; } }
    ~ProgFpu() { if (held) fpu::restore(area); }
    ProgFpu(const ProgFpu&) = delete;
    ProgFpu& operator=(const ProgFpu&) = delete;
};

void handle(interrupts::Registers* r) {
    ProgFpu keepFpu;
    // Шлюз 0x80 открыт для кольца 3, а программа Linux тоже может сделать int $0x80 и
    // пройти мимо lx::syscall с его проверками и корнем. Наши вызовы - только своим.
    if (lx::currentTask()) { r->rax = (u64)-38; return; }      // ENOSYS
    // Помощник только считает: холст, события и файлы рассчитаны на один поток программы.
    if (process::isHelper() && r->rax != 0 && r->rax != 22 && r->rax != 23 && r->rax != 42 && r->rax != 43) { r->rax = (u64)-1; return; }
    auto in = [](u64 p, u64 len) { return process::userRange(reinterpret_cast<const void*>(p), len); };
    switch (r->rax) {
    case 1: {
        const char* p = reinterpret_cast<const char*>(r->rdi);
        u64 len = r->rsi;
        if (len > 4096) len = 4096;
        if (!in(r->rdi, len)) { r->rax = (u64)-1; break; }
        for (u64 i = 0; i < len; ++i) put(p[i]);
        r->rax = len;
        break;
    }
    case 2:
        r->rax = (u64)sched::current();
        break;
    case 0:
        process::onExit(r);
        break;

    case 11: process::guiClear((u32)r->rdi); break;
    case 12: process::guiRect((int)r->rdi, (int)r->rsi, (int)r->rdx, (int)r->r10, (u32)r->r8); break;
    case 13:
        if (process::userString(reinterpret_cast<const char*>(r->rdx), 4096))
            process::guiText((int)r->rdi, (int)r->rsi, reinterpret_cast<const char*>(r->rdx), (u32)r->r10);
        break;
    case 14: process::guiPixel((int)r->rdi, (int)r->rsi, (u32)r->rdx); break;
    case 15: process::flush(); break;
    case 19: r->rax = process::guiBlit(reinterpret_cast<const u32*>(r->rdi), (int)r->rsi, (int)r->rdx, (int)r->r10, (int)r->r8) ? 0 : (u64)-1; break;

    case 20: {
        process::Event e;
        if (!in(r->rdi, sizeof(process::Event))) { r->rax = (u64)-1; break; }
        if (process::pollEvent(&e)) {
            auto* ue = reinterpret_cast<process::Event*>(r->rdi);
            *ue = e;
            r->rax = 1;
        } else {
            r->rax = 0;
        }
        break;
    }
    case 21: {
        process::idleFlush();
        static u64 next[64];
        int t = sched::current() & 63;
        u64 hz = pit::hz() ? pit::hz() : 1000;
        u64 per = (hz + 30) / 60; if (!per) per = 1;
        u64 now = pit::ticks();
        if (next[t] + per < now) next[t] = now;
        while (pit::ticks() < next[t]) sched::nap();
        next[t] += per;
        break;
    }

    // Время с загрузки в мс и сон: программам на Си для игр и анимации.
    case 22: { u64 hz = pit::hz() ? pit::hz() : 1000; r->rax = pit::ticks() * 1000 / hz; break; }
    case 23: { u64 ms = r->rdi > 60000 ? 60000 : r->rdi; if (!process::isHelper()) process::idleFlush(); sched::nap((u32)ms); r->rax = 0; break; }

    case 30: {
        const char* np = reinterpret_cast<const char*>(r->rdi);
        u64 nl = r->rsi;
        const char* dp = reinterpret_cast<const char*>(r->rdx);
        u64 dl = r->r10;
        char nm[fs::NAME_MAX + 1];
        if (nl > fs::NAME_MAX) nl = fs::NAME_MAX;
        if (dl > 200000) dl = 200000;
        if (!in(r->rdi, nl) || !in(r->rdx, dl)) { r->rax = (u64)-1; break; }
        for (u64 i = 0; i < nl; ++i) nm[i] = np[i];
        nm[nl] = 0;
        // Имя - только файл в корне, без путей: иначе программа писала куда угодно.
        if (!nm[0] || hasSlash(nm) || !strcmp(nm, ".") || !strcmp(nm, "..")) { r->rax = (u64)-1; break; }
        fs::Node* f = fs::find(fs::root(), nm);
        if (!f) f = fs::createFile(fs::root(), nm);
        // Системные файлы (NF_SYSTEM) программе не переписать.
        bool ok = f && !f->isDir && !(f->flags & fs::NF_SYSTEM) && fs::write(f, dp, dl, false);
        r->rax = ok ? dl : (u64)-1;
        break;
    }
    case 31: {
        const char* np = reinterpret_cast<const char*>(r->rdi);
        u64 nl = r->rsi;
        char* bp = reinterpret_cast<char*>(r->rdx);
        u64 cap = r->r10;
        char nm[fs::NAME_MAX + 1];
        if (nl > fs::NAME_MAX) nl = fs::NAME_MAX;
        if (!in(r->rdi, nl) || !in(r->rdx, cap)) { r->rax = (u64)-1; break; }
        for (u64 i = 0; i < nl; ++i) nm[i] = np[i];
        nm[nl] = 0;
        if (!nm[0] || hasSlash(nm)) { r->rax = (u64)-1; break; }
        fs::Node* f = fs::find(fs::root(), nm);
        if (!f || f->isDir || (f->flags & fs::NF_SYSTEM)) { r->rax = (u64)-1; break; }
        u64 n = f->size; if (n > cap) n = cap;
        for (u64 i = 0; i < n; ++i) bp[i] = f->data[i];
        r->rax = n;
        break;
    }

    // Новый API программ (yvakos.h): время, случайные числа, тема, стол, файлы, система.
    case 24: {
        if (!in(r->rdi, sizeof(UTime))) { r->rax = (u64)-1; break; }
        rtc::DateTime t = rtc::local();
        *reinterpret_cast<UTime*>(r->rdi) = UTime{ t.year, t.month, t.day, t.hour, t.minute, t.second, t.weekday };
        r->rax = rtc::epoch();
        break;
    }
    case 25: {
        u64 n = r->rsi > 4096 ? 4096 : r->rsi;
        if (!in(r->rdi, n)) { r->rax = (u64)-1; break; }
        // Первый вызов собирает энтропию по тикам таймера: с выключенными прерываниями
        // таймер стоит, и программа висла навсегда. Как у HTTP, на время вызова - sti.
        asm volatile("sti");
        net::tls::randomBytes(reinterpret_cast<void*>(r->rdi), (int)n);
        asm volatile("cli");
        r->rax = n;
        break;
    }
    case 26: {
        if (!in(r->rdi, sizeof(UTheme))) { r->rax = (u64)-1; break; }
        const ui::Theme& t = ui::theme();
        *reinterpret_cast<UTheme*>(r->rdi) = UTheme{ t.dark ? 1u : 0u, t.accent, t.onAccent, t.window, t.card,
                                                     t.text, t.textDim, t.border, t.danger, t.success, t.warning };
        r->rax = 0;
        break;
    }
    case 27: case 28: case 29: {
        process::DeskReq q{};
        q.kind = r->rax == 27 ? process::REQ_NOTIFY : r->rax == 28 ? process::REQ_LAUNCH : process::REQ_CLIP_SET;
        if (q.kind == process::REQ_CLIP_SET) {
            u64 n = r->rsi > sizeof(q.b) - 1 ? sizeof(q.b) - 1 : r->rsi;
            if (!in(r->rdi, n)) { r->rax = (u64)-1; break; }
            memcpy(q.b, reinterpret_cast<const void*>(r->rdi), n);
            q.blen = (int)n;
        } else {
            if (!copyInString(r->rdi, q.a, sizeof(q.a))) { r->rax = (u64)-1; break; }
            if (r->rsi && !copyInString(r->rsi, q.b, sizeof(q.b))) { r->rax = (u64)-1; break; }
            q.blen = (int)strlen(q.b);
        }
        r->rax = process::pushDeskReq(q) ? 0 : (u64)-1;
        break;
    }
    case 32: r->rax = (u64)fsList(r->rdi, r->rsi); break;
    case 35: r->rax = process::grow(r->rdi); break;
    case 36: {
        char t[1025];
        if (!copyInString(r->rdi, t, sizeof(t))) { r->rax = 0; break; }
        r->rax = (u64)process::textWidthEx(t, r->rsi ? (u32)r->rsi : process::TEXT_STYLE);
        break;
    }
    case 37: {
        char t[1025];
        if (!copyInString(r->rdx, t, sizeof(t))) { r->rax = 0; break; }
        r->rax = (u64)process::guiTextEx((int)r->rdi, (int)r->rsi, t, (u32)r->r10, r->r8 ? (u32)r->r8 : process::TEXT_STYLE);
        break;
    }
    case 33: {
        u64 cap = r->rsi > 4096 ? 4096 : r->rsi;
        if (!cap || !in(r->rdi, cap)) { r->rax = (u64)-1; break; }
        char* out = reinterpret_cast<char*>(r->rdi);
        int n = process::clipCopy(out, (int)cap - 1);
        out[n] = 0;
        r->rax = (u64)n;
        break;
    }
    case 34: {
        if (!in(r->rdi, sizeof(USysinfo))) { r->rax = (u64)-1; break; }
        USysinfo si{};
        si.memTotal = pmm::totalBytes(); si.memFree = pmm::freeBytes();
        u64 hz = pit::hz() ? pit::hz() : 1000;
        si.uptimeMs = pit::ticks() * 1000 / hz;
        si.cpus = (u32)smp::count();
        si.screenW = (u32)deskapi::screenW(); si.screenH = (u32)deskapi::screenH();
        const char* v = YVAK_VERSION_FULL;
        u64 vl = strlen(v); if (vl > 63) vl = 63;
        memcpy(si.version, v, vl);
        *reinterpret_cast<USysinfo*>(r->rdi) = si;
        r->rax = 0;
        break;
    }

    // Окно программы: размер холста, заголовок, размер окна на экране.
    case 16: r->rax = process::setCanvasSize((int)r->rdi, (int)r->rsi) ? 0 : (u64)-1; break;
    case 17:
        if (process::userRange(reinterpret_cast<const void*>(r->rdi), r->rsi))
            process::setTitle(reinterpret_cast<const char*>(r->rdi), r->rsi);
        break;
    case 18: r->rax = process::windowSize(); break;

    case 41: r->rax = (u64)(i64)process::startHelper(r->rdi, r->rsi); break;
    case 42:
        if ((r->rdi & 3) || !in(r->rdi, 4)) { r->rax = (u64)-1; break; }
        r->rax = 0;
        process::waitOn(r, reinterpret_cast<const u32*>(r->rdi), (u32)r->rsi, (u32)r->rdx);
        break;
    case 43:
        if (!in(r->rdi, 4)) { r->rax = (u64)-1; break; }
        r->rax = (u64)process::wakeOn(reinterpret_cast<const u32*>(r->rdi), (int)r->rsi);
        break;
    case 44: process::wantMouse(r->rdi != 0); r->rax = 0; break;

    // HTTP и HTTPS: url, буфер, его размер, тело POST (0 - GET), длина тела.
    // Возвращает длину ответа (обрезанного по буферу) или минус код: -1 сеть, -404 и т.п.
    case 40: r->rax = (u64)httpCall(r); break;

    default:
        r->rax = (u64)-1;
        break;
    }
}

bool poll(char& c) {
    if (g_ot == g_oh) return false;
    c = g_out[g_ot];
    g_ot = (g_ot + 1) % sizeof(g_out);
    return true;
}
}
