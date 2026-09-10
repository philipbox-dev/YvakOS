// ЫвакОС - служба языковой модели: владеет моделью, чатами и рабочим потоком.
//
// Всё долгое (разбор модели, счёт токенов) происходит в отдельном потоке ядра,
// а окно "Разум" и терминал только читают отсюда состояние. Поэтому наружу
// торчат не блокирующие вызовы, а "поставить в работу" плюс набор геттеров,
// которые можно дёргать хоть каждый кадр.
#pragma once
#include "../types.h"
#include "ykm.hpp"

namespace yvak::ai::service {

enum State {
    ST_ABSENT,     // модели нет в образе
    ST_UNLOADED,   // веса в памяти, но не разобраны
    ST_LOADING,    // идёт разбор
    ST_READY,      // готова отвечать
    ST_BUSY,       // считает ответ
};

// Вызывается из boot.cpp, когда среди модулей загрузчика нашёлся файл .ykm.
void setBlob(const u8* data, u64 size);

State state();
const char* error();
int  progressPercent();          // 0..100 во время разбора
const char* progressPhase();     // что именно сейчас делается

bool requestLoad();              // начать разбор (вернётся сразу)
void requestUnload();            // отдать память обратно (нельзя во время счёта)
bool ask(const char* text);      // задать вопрос в текущем чате
void stop();                     // прервать ответ

// ---- чаты ----
// Внутри сеанса переключение чатов честное: у каждого свой снимок кэша, так что
// модель помнит разговор. После перезагрузки восстанавливается только текст -
// снимок кэша весит мегабайты и на диск не пишется.
constexpr int MAX_CHATS = 6;

int  chatCount();
int  currentChat();
const char* chatTitle(int i);
bool chatRemembered(int i);      // помнит ли модель этот разговор
bool selectChat(int i);
bool newChat();
bool deleteChat(int i);

const char* transcript();        // видимый текст текущего чата
u32  transcriptLen();

bool saveChats();                // записать на диск (переживает выключение)
void loadChats();                // прочитать при старте системы

// ---- параметры ----
float temperature();
void  setTemperature(float t);
// То же самое целыми десятыми (0..15). Нужно интерфейсу: gui.cpp собирается
// без SSE, и любая арифметика с float там тянет за собой софтверные вставки,
// которых во freestanding-ядре просто нет.
u32   temperatureTenths();
void  setTemperatureTenths(u32 t10);
u32   maxTokens();
void  setMaxTokens(u32 n);
const char* systemPrompt();
void  setSystemPrompt(const char* s);

// ---- цифры для окна ----
u32 ctxUsed();
u32 ctxSize();
u64 weightBytes();               // размер файла модели
u64 runtimeBytes();              // кэш контекста, буферы и снимки чатов
u64 msPerToken();
u64 tokensDone();
bool describe(u32& layers, u32& dModel, u32& heads, u32& vocab);

} // namespace yvak::ai::service
