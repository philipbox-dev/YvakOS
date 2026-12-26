// ЫвакОС - графическая подсистема: линейный framebuffer от Limine/GOP.
#pragma once
#include "types.h"

struct limine_framebuffer;
struct limine_framebuffer_response;

namespace yvak::fb {
struct Framebuffer {
    yvak::u8* base = nullptr;
    yvak::u64 width = 0;
    yvak::u64 height = 0;
    yvak::u64 pitch = 0;
    yvak::u16 bpp = 0;
    yvak::u8 red_shift = 0, green_shift = 0, blue_shift = 0;
};

bool init(const limine_framebuffer* lfb);
constexpr int MAX_OUTPUTS = 8;
struct OutputConfig {
    int x = 0, y = 0, width = 0, height = 0;
    int rotation = 0; // четверти оборота по часовой
    int fit = 0; // 0: сохранять пропорции, 1: растянуть
    bool enabled = true, primary = false;
};
struct Output {
    char name[32] = {};
    int nativeWidth = 0, nativeHeight = 0;
    int mmWidth = 0, mmHeight = 0;
    int milliHz = 0;   // 0 значит "не знаем": прошивка частоту не сообщает
    OutputConfig config;
    // Видеорежимы, которые UEFI карты умеет на этом выходе. Включаются через загрузчик.
    static constexpr int MAX_MODES = 32;
    int modeCount = 0;
    int modeWidth[MAX_MODES] = {}, modeHeight[MAX_MODES] = {};
};
void initOutputs(const limine_framebuffer_response* response);
int outputCount();
// Как кадр уходил на каждый экран в последних выводах (для bench).
enum PresentPath : yvak::u8 { PATH_NONE, PATH_CARD, PATH_ROWS, PATH_FILTER, PATH_HALF, PATH_SLOW, PATH_SCALED };
struct PresentStat { yvak::u64 tsc = 0; yvak::u32 calls = 0; yvak::u8 path = PATH_NONE; };
PresentStat presentStat(int i);
void resetPresentStats();
const Output* output(int index);
// Сначала проверяет и выделяет память, потом подменяет текущий рабочий стол.
bool configureOutputs(const OutputConfig* configs, int count);
void constrainPointer(int& x, int& y);
int outputAt(int x, int y);
int primaryOutput();
// Где экран лежит в заднем буфере и сколько пикселей у него на точку. Плотность у каждого
// своя: основной на 200% и соседний на 100% рисуются честно, без лишних пикселей.
struct OutputPixels { int x = 0, y = 0, k = 1; };
OutputPixels outputPixels(int index);
bool layoutActive();
int  logicalWidth();
int  logicalHeight();
// Первый включённый экран кроме основного, -1 если его нет.
int secondaryOutput();

bool initRaw(yvak::u8* base, yvak::u64 width, yvak::u64 height,
             yvak::u64 pitch, yvak::u16 bpp,
             yvak::u8 rShift, yvak::u8 gShift, yvak::u8 bShift);

void enableDoubleBuffer();

// Быстрые строки на SSE живут в ui/, а этот файл собирается без него. Пока их не задали,
// работают обычные циклы: при заставке SSE ещё может быть не включён.
using RowCopy = void (*)(volatile yvak::u32* dst, const yvak::u32* src, yvak::u64 n);
using RowHalve = void (*)(volatile yvak::u32* dst, const yvak::u32* row0, const yvak::u32* row1, yvak::u64 n);
void setRowFunctions(RowCopy copy, RowHalve halve);
// Кусок строки экрана при дробном масштабе (lib/scale_row.hpp, на SSE2 из ui/).
using ScaleChunk = void (*)(yvak::u32* out, const yvak::u32* row0, const yvak::u32* row1, yvak::u32 ty,
                            const yvak::u32* tab, int k, yvak::u32* mixed);
void setScaleChunk(ScaleChunk f);
// Копия прямоугольника заднего буфера в кадр карты чужими руками (копировщик видеокарты).
// dst - адрес кадра, как его видит процессор; srcPhys - физический адрес заднего буфера.
// false значит "не взялся", тогда копирует процессор.
using CardBlit = bool (*)(volatile yvak::u8* dst, yvak::u32 dstPitch, yvak::u64 srcPhys, yvak::u32 srcPitch,
                          yvak::u32 rowBytes, yvak::u32 rows);
void setCardBlit(CardBlit blit);

void present();
void presentRect(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h);
void markDirty(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h);
void markDirtyAll();
int  uiScale();
bool setScale(int s);

void setColorFilter(int warmth, int dim);
yvak::u64 hwWidth();
yvak::u64 hwHeight();
volatile yvak::u8* hwBase();
yvak::u64 hwPitch();
// Новый экран появляется из потока драйвера, а раскладку меняет только поток рисования:
// старый задний буфер освобождается, и писать в него на лету нельзя.
// Что умеет карта на этом выходе. Запасной кадр нужен для переворота, head говорит драйверу,
// какая это головка. Без драйвера всё нулевое и экран работает как раньше.
struct OutputCaps { volatile yvak::u8* spare = nullptr; int head = -1, milliHz = 0; };
void queueOutput(volatile yvak::u8* base, yvak::u64 pitch, int width, int height, const char* name, int mmWidth, int mmHeight, const OutputCaps& caps = {});
// Основной экран переезжает с кадра прошивки на родной. Вызывать до queueOutput.
void queuePrimaryFrame(volatile yvak::u8* base, yvak::u64 pitch, int width, int height, const char* name, int mmWidth, int mmHeight, const OutputCaps& caps = {});
// Вызывается из потока рисования. true значит, что экран подключён и раскладку надо пересчитать.
bool attachPendingOutput();
bool outputPending();
// Переворот кадра. Драйвер даёт две функции, framebuffer отвечает за очерёдность и за откат.
struct FlipOps {
    void (*flip)(int head, int buffer);
    bool (*done)(int head);
};
void setFlipOps(const FlipOps* ops);
bool flipSupported();
void setFlipEnabled(bool on);
bool flipEnabled();
// Прошлый кадр ещё на экране? Пока да, в запасной кадр писать нельзя, он сейчас уходит.
bool frameReady();
// Кадр дописан: готовые выходы переворачиваются на vblank.
void frameDone();
// Когда карта последний раз подтвердила кадр, в миллисекундах. 0 если не подтверждала.
yvak::u64 lastFlipMs();
// Канал курсора: квадратная картинка в байтах ARGB и точка её верхнего левого угла.
struct CursorOps {
    int side;
    void (*image)(int head, const yvak::u32* pixels);
    void (*point)(int head, int x, int y);
};
void setCursorOps(const CursorOps* ops);
const CursorOps* cursorOps();
// Кадр видео прямо на плоскость карты, мимо композитора.
struct PlaneFrame { const yvak::u32* pixels; int stride, width, height, x, y, outWidth, outHeight; };
struct PlaneOps {
    bool (*show)(int head, const PlaneFrame& frame);
    void (*hide)(int head);
};
void setPlaneOps(const PlaneOps* ops);
const PlaneOps* planeOps();
// Построчно в память карты самым быстрым способом, какой есть. stride в словах, pitch в байтах.
void copyToCard(volatile yvak::u8* to, const yvak::u32* from, int width, int height, int pitch, int stride);
// Точка холста в пикселях головки. false: поворот или этот выход не наш.
bool outputPoint(int output, int x, int y, int& headX, int& headY, int& head);
// Один лист на все экраны для заставки, прощания и паники. Без второго экрана ничего не меняет.
void beginSharedScreen();
void endSharedScreen();

const Framebuffer& get();
bool ready();

struct ClipRect { yvak::i64 x0, y0, x1, y1; };

void setClip(yvak::i64 x0, yvak::i64 y0, yvak::i64 x1, yvak::i64 y1);
void resetClip();
ClipRect getClip();
void restoreClip(const ClipRect& c);

bool clipTo(yvak::i64& x, yvak::i64& y, yvak::i64& w, yvak::i64& h);

yvak::u32* rowPtr(yvak::i64 y);

void blitScaled(yvak::i64 dstX, yvak::i64 dstY, yvak::i64 dstW, yvak::i64 dstH,
                const yvak::u32* src, int srcW, int srcH);

yvak::u32 pack(yvak::u8 r, yvak::u8 g, yvak::u8 b);
yvak::u32 packHex(yvak::u32 rgb);

void putPixel(yvak::u64 x, yvak::u64 y, yvak::u32 color);
void fillRect(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h, yvak::u32 color);
void clear(yvak::u32 color);

void fillSpan(yvak::u32* p, yvak::u32 color, yvak::u64 n);

yvak::u32 blendPacked(yvak::u32 srcPacked, yvak::u32 dstPacked, yvak::u8 alpha,
                       yvak::u8 rShift, yvak::u8 gShift, yvak::u8 bShift);

void blendPixel(yvak::u64 x, yvak::u64 y, yvak::u32 srcPacked, yvak::u8 alpha);

void fillRoundedRect(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h,
                      yvak::u32 radius, yvak::u32 colorPacked, yvak::u8 corners = 0xF);

void drawSoftShadow(yvak::u64 x, yvak::u64 y, yvak::u64 w, yvak::u64 h,
                     yvak::u32 radius, yvak::u8 baseAlpha, int layers);
}
