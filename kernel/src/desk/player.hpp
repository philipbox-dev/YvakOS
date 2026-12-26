// ЫвакОС - движок проигрывания музыки (без окна): декодер -> ресемплер -> кольцо звука.

#pragma once
#include "../fs/ramfs.hpp"

namespace yvak::desk::player {
bool play(fs::Node* f);
void setNext(fs::Node* f);
void stop();
void pause(bool p);
bool paused();
bool active();
// Трек доиграл сам, а не остановлен. Читается один раз.
bool takeFinished();
// Скорость в процентах: звук ускоряется вместе с высотой, как пластинка.
void setSpeed(int percent);
int  speed();
bool seekMs(yvak::u64 ms);
fs::Node* current();
yvak::u64 posMs();
yvak::u64 durMs();
const char* format();
int  gen();
const char* lastError();
void pump();
}
