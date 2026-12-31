// ЫвакОС - USB-камеры для программ. Снимает одна камера за раз: шина у них общая.
// Кадр всегда отдаётся готовым JPEG. Пока никто не смотрит, камера выключена.
#pragma once
#include "../types.h"

namespace yvak::camera {
constexpr int MAX = 4;
constexpr u32 FRAME_CAP = 2u << 20;

int  count();                              // подключено камер
bool name(int i, char* out, int cap);

// Открыть камеру i. Кто открыл последним, того камера и включена. Возвращает номер просмотра или -1.
int  open(int i);
void close(int view);
bool alive(int view);                      // камера на месте и не занята другой программой
bool busy();                               // хоть кто-то смотрит: для значка на панели

// Новый кадр, если он появился после seq. Возвращает длину JPEG, 0 - нового нет.
u32  jpeg(int view, u8* out, u32 cap, u32& seq);

// Для драйвера USB.
namespace drv {
int  wanted();                             // какую камеру держать включённой, -1 - никакую
void attach(int i, const char* name);
void detach(int i);
void failed(int i);
void frame(const u8* data, u32 len, int w, int h, bool compressed);
}
}
