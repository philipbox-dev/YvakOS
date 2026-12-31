// ЫвакОС - общее для контроллеров USB 2.0 и 1.1 (EHCI, UHCI): что слой устройств
// (usb2.cpp) просит у контроллера. Так флешка и мышь не знают, через какой он их видит.
#pragma once
#include "../types.h"
#include "../lib/mutex.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"

namespace yvak::usb2 {

enum Speed : yvak::u8 { SPEED_LOW = 0, SPEED_FULL = 1, SPEED_HIGH = 2 };

// Ответы контроллера на передачу (неотрицательное - сколько байт прошло).
constexpr int X_ERR = -1;      // ошибка на шине или нет ответа
constexpr int X_STALL = -2;    // устройство отказало (STALL)
constexpr int X_TIMEOUT = -3;

// Порт: устройство отдано контроллеру-компаньону (низкая или полная скорость на EHCI).
constexpr int PORT_HANDED_OFF = -2;

struct [[gnu::packed]] Setup {
    yvak::u8 rt, req;
    yvak::u16 val, idx, len;
};

// Точка устройства. hcData - что контроллер держит за ней (у EHCI номер QH, -1 - ещё нет).
struct Pipe {
    yvak::u8 addr = 0, ep = 0, speed = SPEED_FULL, toggle = 0;
    bool in = false;
    yvak::u16 mps = 8;
    int hcData = -1;
    bool bulk = false;            // приём без ожидания (intrOpen) из объёмной точки
    // Медленное устройство за быстрым хабом: с ним говорит переводчик (TT) этого хаба.
    yvak::u8 ttAddr = 0, ttPort = 0;
};

struct HcOps {
    const char* kind;
    int  (*ports)(void* hc);
    // Бит 0 - устройство есть, бит 1 - подключение менялось (флаг снимается).
    int  (*portStatus)(void* hc, int port);
    // Сброс порта: скорость устройства, -1 если его нет, PORT_HANDED_OFF - ушло компаньону.
    int  (*portReset)(void* hc, int port);
    int  (*control)(void* hc, Pipe& p, const Setup& s, void* data);
    int  (*bulk)(void* hc, Pipe& p, void* data, yvak::u32 len);
    // Приём без ожидания: точка прерываний (клавиатура, мышь) или объёмная (данные Bluetooth).
    // slot 0..MAX_INTR-1, len - не больше пакета и INTR_BYTES.
    bool (*intrOpen)(void* hc, int slot, Pipe& p, yvak::u16 len);
    // Байт нового отчёта, 0 - пока нечего, <0 - ошибка (опрос перезапущен). После X_STALL
    // точку надо снять с отказа и открыть заново.
    int  (*intrPoll)(void* hc, int slot, yvak::u8* out);
    void (*intrClose)(void* hc, int slot);
    // Точку больше не трогаем: контроллер забывает всё, что держал за ней.
    void (*pipeClose)(void* hc, Pipe& p);
    // EHCI: порт снова свой (устройство на компаньоне отключилось). У UHCI nullptr.
    void (*reclaim)(void* hc, int port);
    yvak::u32 maxXfer;   // байт за один вызов bulk
};

constexpr int MAX_INTR = 10;          // 8 - клавиатуры и мыши, 2 - Bluetooth
constexpr int INTR_BYTES = 512;

struct Hc {
    const HcOps* ops = nullptr;
    void* ctx = nullptr;
    bool high = false;           // EHCI: сначала его порты, потом компаньоны
    yvak::u16 vendor = 0, device = 0;
    yvak::u8 bus = 0, slot = 0, func = 0;
    int perCompanion = 0;        // EHCI: портов на один компаньон (N_PCC)
    Mutex lock;                  // передачи по нулевой точке и накопителю - по одной
};

inline yvak::u64 nowMs() {
    yvak::u64 hz = pit::hz() ? pit::hz() : 100;
    return pit::ticks() * 1000 / hz;
}
inline void sleepMs(yvak::u32 ms) { sched::nap(ms); }

// Ожидание передачи: первые ~0,1 мс крутимся, дальше спим по тику.
inline void waitStep(yvak::u32& spins) {
    if (spins < 6000) { ++spins; asm volatile("pause"); return; }
    sched::nap(1);
}

// Найти контроллеры и запустить их. Вернут, сколько записали в out.
extern u32 g_softRetries;      // передачи EHCI, продолженные после сбоя на линии
int ehciInit(Hc* out, int max);
int uhciInit(Hc* out, int max);
}
