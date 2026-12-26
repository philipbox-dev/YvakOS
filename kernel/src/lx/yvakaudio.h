/* ЫвакОС - звук для программ Linux: устройство /dev/yvak/audio (lx/audio.cpp).
 * Общий заголовок ядра и модуля GStreamer (linux/yvaksink).
 * Сначала программа пишет struct ya_open, дальше - отсчёты s16le, кадры целиком
 * (каналы чередуются). Запись ждёт, пока в микшере есть место; O_NONBLOCK - EAGAIN.
 * Чтение отдаёт struct ya_state: сколько кадров ещё не сыграно (задержка). */
#ifndef YVAKAUDIO_H
#define YVAKAUDIO_H
#include <stdint.h>

struct ya_open { uint32_t rate, channels, bufferMs; };
struct ya_state { uint32_t queued, rate; };

#endif
