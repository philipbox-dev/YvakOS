// ЫвакОС - графическая подсистема: линейный framebuffer от Limine/GOP.
#pragma once
#include "types.h"

struct limine_framebuffer; // из limine.h

namespace yvak::fb {

struct Framebuffer {
    // ВАЖНО: не volatile. Back-буфер лежит в обычном ОЗУ, и volatile тут только
    // запрещал компилятору объединять записи - каждый пиксель превращался в
    // отдельный store. Записи в настоящую видеопамять идут через g_hw внутри
    // present(), там volatile на месте.
    yvak::u8* base = nullptr;
    yvak::u64 width = 0;
    yvak::u64 height = 0;
    yvak::u64 pitch = 0;   // байт на строку
    yvak::u16 bpp = 0;     // бит на пиксель
    yvak::u8 red_shift = 0, green_shift = 0, blue_shift = 0;
};

// Инициализация из ответа Limine. false - если framebuffer недоступен.
bool init(const limine_framebuffer* lfb);

// Инициализация из "сырых" параметров (bare-metal: mailbox VideoCore на RPi4,
// где нет Limine). false - если bpp != 32. Прямой режим (без двойной буферизации).
bool initRaw(yvak::u8* base, yvak::u64 width, yvak::u64 height,
             yvak::u64 pitch, yvak::u16 bpp,
             yvak::u8 rShift, yvak::u8 gShift, yvak::u8 bShift);

// Включить двойную буферизацию (вызывать ПОСЛЕ pmm::init). Рисование идёт в
// back-буфер в ОЗУ (быстрые чтение/запись), а present() копирует на экран.
// Заодно интерфейс масштабируется (логическое разрешение = экран / scale),
// чтобы всё было крупнее и рисовалось вчетверо быстрее.
void enableDoubleBuffer();

void present();                                   // вытолкнуть "грязный" прямоугольник на экран
void markDirty(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h);
void markDirtyAll();
int  uiScale();                                   // множитель масштаба интерфейса
bool setScale(int s);                             // сменить масштаб (1..3) на лету; true при успехе

const Framebuffer& get();   // ЛОГИЧЕСКИЙ буфер (в нём все рисуют)
bool ready();

// ---- Отсечение (clipping) ----
// Прямоугольник, за пределы которого не выходит НИ ОДИН примитив рисования.
// Нужен, чтобы содержимое окна не вылезало за его рамку и чтобы окно, уехавшее
// за край экрана, обрезалось, а не заворачивалось на противоположную сторону.
// Координаты знаковые: окно может стоять в минусе.
struct ClipRect { yvak::i64 x0, y0, x1, y1; };   // полуинтервал [x0,x1) x [y0,y1)

void setClip(yvak::i64 x0, yvak::i64 y0, yvak::i64 x1, yvak::i64 y1);
void resetClip();                                 // вернуть отсечение во весь экран
ClipRect getClip();
void restoreClip(const ClipRect& c);              // вернуть сохранённое (для вложенности)

// Пересечь прямоугольник с текущим отсечением. false - от него ничего не осталось.
bool clipTo(yvak::i64& x, yvak::i64& y, yvak::i64& w, yvak::i64& h);

// Указатель на начало строки y ЛОГИЧЕСКОГО буфера. Без проверок - вызывающий
// обязан сам отсечь y и диапазон x (см. clipTo). Для построчных блиттеров
// (обои, холсты программ), которым не нужен вызов на каждый пиксель.
yvak::u32* rowPtr(yvak::i64 y);

// Растянуть готовый буфер пикселей src (srcW x srcH) в прямоугольник
// (dstX,dstY,dstW,dstH) методом ближайшего соседа, с отсечением.
//
// Живёт здесь, а не в оболочке, ровно по одной причине: это единственный
// путь, которым в буфер пишут построчно, минуя putPixel, и именно на нём
// раньше окно, уехавшее за край экрана, писало за конец строки - "обрезанный"
// край вылезал с противоположной стороны. Пусть отсечение будет в одном месте
// и под тестом (tests/test_clip.cpp).
void blitScaled(yvak::i64 dstX, yvak::i64 dstY, yvak::i64 dstW, yvak::i64 dstH,
                const yvak::u32* src, int srcW, int srcH);

// Упаковать цвет 0xRRGGBB в формат текущего framebuffer.
yvak::u32 pack(yvak::u8 r, yvak::u8 g, yvak::u8 b);
yvak::u32 packHex(yvak::u32 rgb); // 0xRRGGBB

void putPixel(yvak::u64 x, yvak::u64 y, yvak::u32 color);
void fillRect(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h, yvak::u32 color);
void clear(yvak::u32 color);

// Залить n пикселей подряд начиная с p. Вынесено, чтобы 64-битные записи парами
// были в одном месте: на -mno-sse компилятор сам их не соберёт.
void fillSpan(yvak::u32* p, yvak::u32 color, yvak::u64 n);

// Чистая функция альфа-блендинга одного пикселя (без обращения к состоянию fb::).
// src/dst - уже упакованные пиксели ОДНОГО формата; shift'ы передаются явно,
// чтобы функцию можно было использовать и для чужих буферов того же формата
// (канвас Ывуля-скриптов, Slot-канвасы приложений и т.п.), не только для fb::get().
yvak::u32 blendPacked(yvak::u32 srcPacked, yvak::u32 dstPacked, yvak::u8 alpha,
                       yvak::u8 rShift, yvak::u8 gShift, yvak::u8 bShift);

// Альфа-блендинг пикселя (x,y) главного (лог.) буфера с текущими shift'ами fb::get().
void blendPixel(yvak::u64 x, yvak::u64 y, yvak::u32 srcPacked, yvak::u8 alpha);

// Заливка прямоугольника со скруглёнными углами: прямые края/центр - обычным
// fillRect (дёшево), только 4 угла считаются попиксельно с аналитическим AA
// на однопиксельной кайме. corners - битовая маска, какие углы скруглять
// (бит 0 = верх-лево, 1 = верх-право, 2 = низ-лево, 3 = низ-право).
void fillRoundedRect(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h,
                      yvak::u32 radius, yvak::u32 colorPacked, yvak::u8 corners = 0xF);

// Дешёвая мягкая тень под виджетом: несколько смещённых полупрозрачных
// fillRoundedRect с падающей альфой (не настоящий гаусс). Рисовать ДО виджета.
void drawSoftShadow(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h,
                     yvak::u32 radius, yvak::u8 baseAlpha, int layers);

} // namespace yvak::fb
