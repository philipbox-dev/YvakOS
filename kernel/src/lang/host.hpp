// YvakOS - host interface for YScript's system library.

#pragma once
#include "../types.h"

namespace yvak::host {
using namespace yvak;

void scriptBegin();
void scriptEnd();

u64  memAlloc(u64 n);
void memFree(u64 addr);
bool memValid(u64 addr, int width);
u64  memPeek(u64 addr, int width);
void memPoke(u64 addr, int width, u64 val);

int  fileOpen(const char* path, int mode);
int  fileRead(int h, char* buf, int cap);
bool fileWrite(int h, const char* data, int len);
void fileClose(int h);

u64  ticks();
u64  hz();
void sleepMs(u64 ms);

bool winOpen(const char* title, int w, int h);
void winClear(u32 color);
void winRect(int x, int y, int w, int h, u32 color);
void winPixel(int x, int y, u32 color);
void winLine(int x0, int y0, int x1, int y1, u32 color);
void winText(int x, int y, const char* s, u32 color);
void winFlush();
bool winPoll(int& type, int& a, int& b);

i64  rawSyscall(i64 n, i64 a, i64 b, i64 c, i64 d);
}
