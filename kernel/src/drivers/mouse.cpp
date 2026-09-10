// ЫвакОС - драйвер мыши PS/2 + абсолютный режим VMMouse.
//
// VMMouse - протокол QEMU/VMware: абсолютные координаты читаются через "бэкдор"-порт
// 0x5658. PS/2-мышь при этом служит источником прерываний (IRQ12). В абсолютном режиме
// окно QEMU не нужно "захватывать" - курсор следует за указателем хоста.
#include "mouse.hpp"
#include "ps2.hpp"
#include "../cpu/interrupts.hpp"
#include "../cpu/pic.hpp"

namespace yvak::mouse {

using yvak::u8;
using yvak::u32;
using yvak::i32;

namespace {

// ---- Бэкдор VMware/QEMU ----
constexpr u32 VM_MAGIC = 0x564D5868;   // "VMXh"
constexpr u16 VM_PORT  = 0x5658;
constexpr u32 CMD_GETVERSION       = 10;
constexpr u32 CMD_ABSPOINTER_DATA  = 39;
constexpr u32 CMD_ABSPOINTER_STATUS= 40;
constexpr u32 CMD_ABSPOINTER_CMD   = 41;
constexpr u32 ABS_ENABLE   = 0x45414552;
constexpr u32 ABS_ABSOLUTE = 0x53424152;

inline void vmCall(u32& a, u32& b, u32& c, u32& d) {
    asm volatile("inl %%dx, %%eax" : "+a"(a), "+b"(b), "+c"(c), "+d"(d));
}

bool vmDetect() {
    u32 a = VM_MAGIC, b = ~VM_MAGIC, c = CMD_GETVERSION, d = VM_PORT;
    vmCall(a, b, c, d);
    return b == VM_MAGIC;
}

// Включить абсолютный режим VMMouse. Работает в QEMU/VMware; на реальном
// железе просто не определяется, и мы честно падаем обратно на PS/2-дельты.
//
// Отдельно оставлю зарубку: события мыши, которые шлёт монитор QEMU
// (`mouse_move`), сюда не доезжают вообще - устройство активное, порт отвечает,
// а координаты не меняются. Автотесты оболочки из-за этого приходится водить с
// клавиатуры. Разбирался два вечера, так и не понял, чья это сторона.
bool vmEnableAbsolute() {
    u32 a, b, c, d;
    // Включить абсолютный указатель.
    a = VM_MAGIC; b = ABS_ENABLE; c = CMD_ABSPOINTER_CMD; d = VM_PORT; vmCall(a, b, c, d);
    // Проверить статус.
    a = VM_MAGIC; b = 0; c = CMD_ABSPOINTER_STATUS; d = VM_PORT; vmCall(a, b, c, d);
    if ((a & 0xFFFF0000u) != 0) return false;     // не поддерживается
    // Прочитать версию (1 слово).
    a = VM_MAGIC; b = 1; c = CMD_ABSPOINTER_DATA; d = VM_PORT; vmCall(a, b, c, d);
    // Перевести в абсолютный режим.
    a = VM_MAGIC; b = ABS_ABSOLUTE; c = CMD_ABSPOINTER_CMD; d = VM_PORT; vmCall(a, b, c, d);
    return true;
}

// ---- Состояние ----
bool g_abs = false;

// относительный режим
volatile i32 g_accDx = 0, g_accDy = 0, g_accZ = 0;
volatile bool g_updated = false;
u8 g_packet[4];
u8 g_phase = 0;
bool g_wheel = false;      // IntelliMouse (4-байтные пакеты со scroll)

// абсолютный режим
volatile i32 g_absX = 0, g_absY = 0;
volatile bool g_left = false, g_right = false, g_middle = false;

void readAbsolute() {
    u32 a = VM_MAGIC, b = 0, c = CMD_ABSPOINTER_STATUS, d = VM_PORT;
    vmCall(a, b, c, d);
    if (a & 0xFFFF0000u) { vmEnableAbsolute(); return; }  // ошибка - переинициализировать
    u32 words = a & 0xFFFF;
    while (words >= 4) {
        u32 ea = VM_MAGIC, eb = 4, ec = CMD_ABSPOINTER_DATA, ed = VM_PORT;
        vmCall(ea, eb, ec, ed);
        // ea: флаги/кнопки, eb: X, ec: Y, ed: Z(колесо)
        g_left   = ea & 0x20;
        g_right  = ea & 0x10;
        g_middle = ea & 0x08;
        g_absX = (i32)(eb & 0xFFFF);
        g_absY = (i32)(ec & 0xFFFF);
        i8 z = (i8)(ed & 0xFF); if (z) g_accZ += z;   // колесо
        g_updated = true;
        words -= 4;
    }
}

void onIrq(yvak::interrupts::Registers*) {
    u8 data = ps2::read();      // снять байт с контроллера (источник IRQ)
    if (g_abs) { readAbsolute(); return; }

    // Относительный режим - 3 или 4 байта (IntelliMouse со scroll).
    if (g_phase == 0 && !(data & 0x08)) return;       // ресинхронизация по первому байту
    g_packet[g_phase++] = data;
    int need = g_wheel ? 4 : 3;
    if (g_phase < need) return;
    g_phase = 0;
    u8 f = g_packet[0];
    if (f & 0xC0) return;                              // переполнение
    i32 dx = (i32)g_packet[1] - ((f & 0x10) ? 256 : 0);
    i32 dy = (i32)g_packet[2] - ((f & 0x20) ? 256 : 0);
    g_accDx += dx;
    g_accDy -= dy;
    if (g_wheel) { i8 z = (i8)(g_packet[3] << 4) >> 4; g_accZ -= z; }   // 4-битный знаковый Z
    g_left = f & 0x01; g_right = f & 0x02; g_middle = f & 0x04;
    g_updated = true;
}

} // namespace

void init() {
    using namespace yvak::interrupts;

    // Сброс и включение PS/2-мыши (источник IRQ12).
    ps2::writeMouse(0xFF); ps2::waitRead(); ps2::read();
    ps2::waitRead(); ps2::read();
    ps2::waitRead(); ps2::read();
    ps2::writeMouse(0xF3); ps2::waitRead(); ps2::read();
    ps2::writeMouse(100);  ps2::waitRead(); ps2::read();
    ps2::writeMouse(0xF6); ps2::waitRead(); ps2::read();

    // "Стук" IntelliMouse: sample rate 200,100,80 -> прочитать ID; 3 = есть колесо.
    ps2::writeMouse(0xF3); ps2::waitRead(); ps2::read(); ps2::writeMouse(200); ps2::waitRead(); ps2::read();
    ps2::writeMouse(0xF3); ps2::waitRead(); ps2::read(); ps2::writeMouse(100); ps2::waitRead(); ps2::read();
    ps2::writeMouse(0xF3); ps2::waitRead(); ps2::read(); ps2::writeMouse(80);  ps2::waitRead(); ps2::read();
    ps2::writeMouse(0xF2); ps2::waitRead(); ps2::read();               // Get Device ID (ack)
    ps2::waitRead(); u8 id = ps2::read();
    if (id == 3) g_wheel = true;

    ps2::writeMouse(0xF4); ps2::waitRead(); ps2::read();

    // Попробовать абсолютный режим (VMMouse).
    if (vmDetect() && vmEnableAbsolute()) g_abs = true;

    registerHandler(32 + 12, onIrq);
    pic::setMask(2, false);
    pic::setMask(12, false);
}

bool absolute() { return g_abs; }

// USB-мышь ушла - в виртуальной машине снова доступен абсолютный режим, и без
// этого курсор оставался бы на относительных дельтах от PS/2 до перезагрузки.
void rearmAbsolute() {
    if (g_abs) return;
    if (vmDetect() && vmEnableAbsolute()) { g_abs = true; g_updated = false; }
}

void injectRel(i32 dx, i32 dy, i32 dz, bool l, bool r, bool mid) {
    g_abs = false;                 // USB-мышь относительная - отдать ей управление
    g_accDx += dx; g_accDy += dy; g_accZ += dz;
    g_left = l; g_right = r; g_middle = mid;
    g_updated = true;
}

bool poll(Delta& out) {
    if (!g_updated || g_abs) return false;
    interrupts::disable();
    out.dx = g_accDx; out.dy = g_accDy; out.dz = g_accZ;
    out.left = g_left; out.right = g_right; out.middle = g_middle;
    g_accDx = 0; g_accDy = 0; g_accZ = 0; g_updated = false;
    interrupts::enable();
    return true;
}

bool pollAbs(Abs& out) {
    if (!g_updated || !g_abs) return false;
    interrupts::disable();
    out.x = g_absX; out.y = g_absY; out.dz = g_accZ;
    out.left = g_left; out.right = g_right; out.middle = g_middle;
    g_accZ = 0; g_updated = false;
    interrupts::enable();
    return true;
}

} // namespace yvak::mouse
