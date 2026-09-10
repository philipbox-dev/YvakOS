// ЫвакОС - процессы: несколько программ кольца 3 одновременно (общее адресное
// пространство, PIC-бинарники по разным адресам, у каждого свой поток/стек/окно).
#pragma once
#include "../cpu/interrupts.hpp"
#include "../types.h"

namespace yvak::process {

constexpr int CW = 640;     // размер холста окна программы
constexpr int CH = 400;
constexpr int MAX = 4;      // одновременно работающих программ

struct Event { int type; yvak::u32 code; int x; int y; };

void init();                                          // создать пул потоков-исполнителей
int  launch(const char* name, const yvak::u8* data, yvak::u64 size); // слот или -1
void onExit(yvak::interrupts::Registers* r);
void onFault(yvak::interrupts::Registers* r);  // сбой в кольце 3: снять программу, не ронять ядро

// --- Текущий (выполняемый) процесс - для системных вызовов ---
void guiClear(yvak::u32 color);
void guiRect(int x, int y, int w, int h, yvak::u32 color);
void guiText(int x, int y, const char* s, yvak::u32 color);
void guiPixel(int x, int y, yvak::u32 color);
void flush();
bool pollEvent(Event* out);

// --- Для рабочего стола (по слоту) ---
int  maxSlots();
bool slotRunning(int slot);
const char* slotName(int slot);
yvak::u32* canvasOf(int slot);
bool takeDirty(int slot);
void postEvent(int slot, const Event& e);

// --- Для диспетчера задач ---
int  slotOfOwner(void* owner);   // индекс слота по sched::ThreadInfo.owner, -1 если не найден
yvak::u64 slotSize(int slot);    // размер загруженного бинарника (для оценки памяти)

// --- Диспетчер задач ---
bool kill(int slot);       // принудительно завершить программу
void corrupt(int slot);    // "помехи": заляпать холст случайными блоками
void chaos(int slot);      // "хаос": завалить случайными событиями

} // namespace yvak::process
