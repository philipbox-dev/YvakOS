// YvakOS - host interface for YScript's system library.
// The VM (lang/script.cpp) calls these; the kernel provides them (memory, files,
// time in apps/scripthost.cpp; graphics/window in gui/gui.cpp). Keeping this
// behind one header avoids a lang<->gui include cycle.
#pragma once
#include "../types.h"

namespace yvak::host {

using namespace yvak;

void scriptBegin();     // called before a program runs (reset allocations/files)
void scriptEnd();       // called after a program ends (free its memory & files)

// --- memory manager (pointers) ---
u64  memAlloc(u64 n);                       // 0 on failure
void memFree(u64 addr);
bool memValid(u64 addr, int width);         // addr..addr+width inside a live block
u64  memPeek(u64 addr, int width);          // width 1/2/4/8
void memPoke(u64 addr, int width, u64 val);

// --- files (over the ramfs) ---
int  fileOpen(const char* path, int mode);  // 0=read, 1=write(truncate), 2=append; -1 on error
int  fileRead(int h, char* buf, int cap);   // bytes read (whole file)
bool fileWrite(int h, const char* data, int len);
void fileClose(int h);

// --- time / timers ---
u64  ticks();
u64  hz();
void sleepMs(u64 ms);

// --- graphics window (implemented in gui.cpp) ---
bool winOpen(const char* title, int w, int h);
void winClear(u32 color);
void winRect(int x, int y, int w, int h, u32 color);
void winPixel(int x, int y, u32 color);
void winLine(int x0, int y0, int x1, int y1, u32 color);
void winText(int x, int y, const char* s, u32 color);
void winFlush();
bool winPoll(int& type, int& a, int& b);    // false when no event pending

// --- raw syscall gate ---
i64  rawSyscall(i64 n, i64 a, i64 b, i64 c, i64 d);

} // namespace yvak::host
