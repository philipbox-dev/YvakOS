// ЫвакОС - процессы: несколько программ кольца 3 одновременно (общее адресное

#pragma once
#include "../cpu/interrupts.hpp"
#include "../types.h"

namespace yvak::process {
constexpr int CW = 640;         // холст по умолчанию
constexpr int CH = 400;
constexpr int MAX_CW = 3840, MAX_CH = 2160;
constexpr int MAX = 32;

// Холст одним куском: размеры рядом с точками, поэтому окно, читая его с другого ядра,
// никогда не видит новые размеры со старыми точками. Старый холст освобождается при
// следующей смене размера, к тому времени окно его давно дорисовало.
struct Canvas { int w, h; yvak::u32 px[1]; };
constexpr int EV_RESIZE = 5;    // окно поменяло размер: x, y - новые ширина и высота
constexpr int EV_KEYUP = 6;     // клавишу отпустили (code - тот же, что был при нажатии)
constexpr int EV_WHEEL = 7;     // колесо: x - шаги, плюс от себя

struct Event { int type; yvak::u32 code; int x; int y; };

void init();
// takeData - образ лежит в куче ядра и после загрузки больше не нужен: освободит запуск.
int  launch(const char* name, const yvak::u8* data, yvak::u64 size, bool takeData = false);
void onExit(yvak::interrupts::Registers* r);
void onFault(yvak::interrupts::Registers* r);

void guiClear(yvak::u32 color);
void guiRect(int x, int y, int w, int h, yvak::u32 color);
void guiText(int x, int y, const char* s, yvak::u32 color);
// Текст шрифтом стола: style - размер | насыщенность/100 << 16 | моно << 24. Вернёт x за текстом.
constexpr yvak::u32 TEXT_STYLE = 15 | (5u << 16);
int  guiTextEx(int x, int y, const char* s, yvak::u32 color, yvak::u32 style);
int  textWidthEx(const char* s, yvak::u32 style);
void guiPixel(int x, int y, yvak::u32 color);
// Кадр целиком из памяти программы: w*h точек 0xRRGGBB в позицию (x, y) холста.
// Один вызов вместо сотни тысяч guiPixel: на этом держатся 3D-игры.
bool guiBlit(const yvak::u32* src, int w, int h, int x, int y);
void flush();
bool pollEvent(Event* out);

int  maxSlots();
bool slotRunning(int slot);
bool slotCrashed(int slot);      // последняя программа слота закончилась исключением
const char* slotName(int slot);
yvak::u32* canvasOf(int slot);
const Canvas* canvas(int slot);
// Из системных вызовов текущей программы.
bool setCanvasSize(int w, int h);
void setTitle(const char* s, yvak::u64 len);
yvak::u64 windowSize();          // ширина << 32 | высота клиентской части окна
// Окно сообщает свой размер и забирает заголовок, если он менялся.
void reportWindowSize(int slot, int w, int h);
bool takeTitle(int slot, char* out, int cap);
// Указатель из программы лежит в её памяти (защита ядра от чужих адресов).
bool userRange(const void* p, yvak::u64 len);
// Строка программы целиком в её памяти (до нуля или max байт).
bool userString(const char* p, yvak::u64 max);
bool takeDirty(int slot);
void postEvent(int slot, const Event& e);

int  slotOfOwner(void* owner);
yvak::u64 slotSize(int slot);

// Просьбы программ к столу: стол не потокобезопасен, поэтому программа кладёт просьбу
// в очередь, а цикл стола забирает её (desk/main.cpp, pumpPrograms).
enum DeskReqKind : yvak::u8 { REQ_NOTIFY = 1, REQ_LAUNCH, REQ_CLIP_SET };
struct DeskReq { yvak::u8 kind; char a[64]; char b[256]; int blen; };
bool pushDeskReq(const DeskReq& r);
bool takeDeskReq(DeskReq& out);
// Буфер обмена для программ: стол кладёт сюда копию, программы читают её.
void clipSnapshot(const char* s, int len);
int  clipCopy(char* out, int cap);

// Ещё памяти программе (yv_grow): адрес нового куска или 0.
yvak::u64 grow(yvak::u64 bytes);

bool kill(int slot);
void corrupt(int slot);
void chaos(int slot);
}
