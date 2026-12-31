// ЫвакОС - движок проигрывания музыки (без окна): декодер -> ресемплер -> кольцо звука.

#pragma once
#include "../fs/ramfs.hpp"

namespace yvak::desk::player {
bool play(fs::Node* f);
// Что играть следом без паузы. play() это забывает: очередь задаёт тот, кто запустил.
void setNext(fs::Node* f);
// Кто запустил, тот и листает: кнопки виджета и клавиши "следующий/предыдущий" зовут его.
using Step = void (*)(int dir);
void setStep(Step s);
Step stepper();
bool step(int dir);                              // false - листать некому
// Звук поверх музыки (голосовое): hold() перед play() запоминает, что играло, resume()
// возвращает с того же места. false - возвращать нечего.
void hold();
bool resume();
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
