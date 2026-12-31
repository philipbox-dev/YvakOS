// ЫвакОС - микшер (этап З0). Каждая программа открывает свой поток: своя частота, моно или
// стерео, громкость, панорама и категория (система, музыка, видео, голос, игры). Микшер
// пересчитывает частоту в 48 кГц, сводит всё в стерео, умножает на громкость категории и
// общую, а на выходе стоят лимитер (перегрузка не трещит, а плавно поджимается) и дизеринг.
//
// Внутри отсчёты 32-битные с 8 лишними битами точности и запасом над 16 битами: сумма
// десятка громких потоков не переполняется до лимитера. Плавающей точки нет: звук считается
// в потоке ядра, где регистры SSE не сохраняются.
//
// Запись в поток (write) без блокировки: один писатель, один читатель (render). Открытие,
// закрытие и параметры идут под короткой спин-блокировкой.
//
// Модуль не зависит от остального ядра, его проверяет тест на хосте (test_mixer).
#pragma once
#include "../types.h"
#include "dsp.hpp"

namespace yvak::audio::mixer {
constexpr u32 OUT_RATE = 48000;
constexpr int MAX_STREAMS = 24;
constexpr int UNITY = 1 << 16;            // громкость 1,0 в Q16
constexpr int MAX_GAIN = UNITY * 4;       // больше +12 дБ не даём
constexpr int SCOPE = 1024;               // хвост выхода для осциллографа, моно

enum Category : u8 { CAT_SYSTEM, CAT_MUSIC, CAT_VIDEO, CAT_VOICE, CAT_GAME, CAT_COUNT };
const char* categoryName(Category c);

struct Info {
    int id = -1;
    char name[32] = {};
    Category cat = CAT_SYSTEM;
    u32 rate = 0;
    int channels = 0;
    u32 queued = 0, capacity = 0;
    int volume = UNITY, pan = 0;
    bool paused = false, sample = false;
    u32 underruns = 0;
    i32 peak = 0;                         // наибольший модуль отсчёта за последний render
};

// Поток с кольцом на bufferFrames кадров своей частоты. rate 8000..192000, каналов 1 или 2.
// Возвращает id или -1, если мест нет или параметры не те.
int open(const char* name, u32 rate, int channels, Category cat, u32 bufferFrames);
// Готовый звук без копирования: играет один раз и сам закрывается. data живёт, пока играет.
int openSample(const char* name, const i16* data, u32 frames, u32 rate, int channels, Category cat);
void close(int id);
bool alive(int id);
void closeCategory(Category cat);          // все потоки категории (стоп системных звуков)

u32 write(int id, const i16* frames, u32 n);   // кадров принято
u32 space(int id);
u32 queued(int id);
void flush(int id);
void pause(int id, bool on);
bool paused(int id);

void setVolume(int id, int q16);
int volume(int id);
void setPan(int id, int pan);              // -100 левый край, 0 середина, 100 правый
void setCategoryVolume(Category c, int q16);
int categoryVolume(Category c);
void setMaster(int q16);
int master();
void setDither(bool on);                   // для тестов: без шума выход детерминирован
// Приглушение: музыка и видео опускаются до level на ms миллисекунд и плавно (около 80 мс)
// возвращаются. Для уведомлений и голоса поверх музыки.
void duck(int levelQ16, u32 ms);
// Эквалайзер и эффекты на общем выходе (dsp.hpp). Коэффициенты считает dsp::design.
void setDsp(const dsp::Params& p, const dsp::Biquad* coef);
int duckGain();                            // текущий множитель приглушения, Q16

// Следующие frames кадров стерео 48 кГц в out (2 * frames отсчётов).
void render(i16* out, u32 frames);

int list(Info* out, int max);
void scope(i16* out, int n);               // последние n отсчётов музыки и видео до громкости, моно
// Копия общего выхода: tap 0 для записи экрана, 1 для телефона. Кольцо даёт вызывающий: frames кадров стерео.
// tapRead отдаёт накопленное; при переполнении теряется самое старое. tapClose - и кольцо
// снова принадлежит вызывающему.
constexpr int MAX_TAPS = 2;
bool tapOpen(i16* ring, u32 frames, int tap = 0);
u32  tapReady(int tap = 0);
u32  tapRead(i16* out, u32 max, int tap = 0);
void tapClose(int tap = 0);
u32 limited();                             // сколько кадров лимитер поджимал с запуска
}
