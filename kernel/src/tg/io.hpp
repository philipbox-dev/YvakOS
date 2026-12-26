// ЫвакОС - всё, чем клиент Telegram касается внешнего мира. Под ядром это сеть и
// куча ядра, под тестом обычные сокеты: так протокол гоняется на хосте против
// настоящих серверов, без перезагрузок виртуальной машины.
#pragma once
#include "../types.h"

namespace yvak::tg::io {
void* alloc(u64 size);
void  release(void* p);

int  connect(u32 ip, u16 port, int timeoutMs);
int  connectStart(u32 ip, u16 port);
int  connectState(int s);          // 1 готово, 0 ждём, -1 не вышло
void connectAbort(int s);
int  send(int s, const void* data, int len, int timeoutMs);
// Сколько пришло; 0 - за timeoutMs ничего, меньше нуля - соединение умерло.
int  recv(int s, void* buf, int cap, int timeoutMs);
void close(int s);

u64  nowMs();
u32  unixTime();
// Меняется, когда сеть машины поменялась (адрес получен, кабель вставлен): повод
// переподключиться сразу, не дожидаясь паузы между попытками.
u64  netVersion();
void sleepMs(int ms);
void yield();
void random(void* out, int n);
// Строка в журнал (под ядром - dmesg и файл журнала), без \n в конце.
void log(const char* line);
bool gunzip(const u8* in, u32 n, u8* out, u32 cap, u32& got);
}
