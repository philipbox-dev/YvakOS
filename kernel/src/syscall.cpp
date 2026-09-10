// ЫвакОС - реализация системных вызовов.
#include "syscall.hpp"
#include "sched/sched.hpp"
#include "apps/process.hpp"
#include "fs/ramfs.hpp"

namespace yvak::syscall {

using namespace yvak;

namespace {

// Очередь вывода программ -> терминал (заполняется в ядре, читается gui-потоком).
char g_out[2048];
volatile u32 g_oh = 0, g_ot = 0;

void put(char c) {
    u32 nx = (g_oh + 1) % sizeof(g_out);
    if (nx == g_ot) return;
    g_out[g_oh] = c;
    g_oh = nx;
}

} // namespace

void handle(interrupts::Registers* r) {
    switch (r->rax) {
    case 1: {                                  // print(rdi=ptr, rsi=len)
        const char* p = reinterpret_cast<const char*>(r->rdi);
        u64 len = r->rsi;
        if (len > 4096) len = 4096;
        for (u64 i = 0; i < len; ++i) put(p[i]);
        r->rax = len;
        break;
    }
    case 2:                                    // getpid()
        r->rax = (u64)sched::current();
        break;
    case 0:                                    // exit()
        process::onExit(r);
        break;

    // --- Графика окна ---
    case 11: process::guiClear((u32)r->rdi); break;
    case 12: process::guiRect((int)r->rdi, (int)r->rsi, (int)r->rdx, (int)r->r10, (u32)r->r8); break;
    case 13: process::guiText((int)r->rdi, (int)r->rsi, reinterpret_cast<const char*>(r->rdx), (u32)r->r10); break;
    case 14: process::guiPixel((int)r->rdi, (int)r->rsi, (u32)r->rdx); break;
    case 15: process::flush(); break;

    // --- События ---
    case 20: {
        process::Event e;
        if (process::pollEvent(&e)) {
            auto* ue = reinterpret_cast<process::Event*>(r->rdi);
            *ue = e;
            r->rax = 1;
        } else {
            r->rax = 0;
        }
        break;
    }
    case 21:                                   // подождать (снизить нагрузку)
        asm volatile("sti; hlt; cli");
        break;

    // --- Файлы (для сохранения/загрузки из программ кольца 3) ---
    case 30: {   // fs_write(rdi=имя, rsi=длина_имени, rdx=данные, r10=длина) -> байт/-1
        const char* np = reinterpret_cast<const char*>(r->rdi);
        u64 nl = r->rsi;
        const char* dp = reinterpret_cast<const char*>(r->rdx);
        u64 dl = r->r10;
        char nm[fs::NAME_MAX + 1];
        if (nl > fs::NAME_MAX) nl = fs::NAME_MAX;
        for (u64 i = 0; i < nl; ++i) nm[i] = np[i];
        nm[nl] = 0;
        if (dl > 200000) dl = 200000;          // защита от огромных файлов
        fs::Node* f = fs::find(fs::root(), nm);
        if (!f) f = fs::createFile(fs::root(), nm);
        bool ok = f && !f->isDir && fs::write(f, dp, dl, false);
        r->rax = ok ? dl : (u64)-1;
        break;
    }
    case 31: {   // fs_read(rdi=имя, rsi=длина_имени, rdx=буфер, r10=размер) -> байт/-1
        const char* np = reinterpret_cast<const char*>(r->rdi);
        u64 nl = r->rsi;
        char* bp = reinterpret_cast<char*>(r->rdx);
        u64 cap = r->r10;
        char nm[fs::NAME_MAX + 1];
        if (nl > fs::NAME_MAX) nl = fs::NAME_MAX;
        for (u64 i = 0; i < nl; ++i) nm[i] = np[i];
        nm[nl] = 0;
        fs::Node* f = fs::find(fs::root(), nm);
        if (!f || f->isDir) { r->rax = (u64)-1; break; }
        u64 n = f->size; if (n > cap) n = cap;
        for (u64 i = 0; i < n; ++i) bp[i] = f->data[i];
        r->rax = n;
        break;
    }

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

} // namespace yvak::syscall
