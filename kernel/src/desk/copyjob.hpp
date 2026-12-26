// ЫвакОС - копирование и перенос файлов (см. copyjob.cpp).
#pragma once
#include "desk.hpp"

namespace yvak::desk {
// Копия или перенос f в папку dest. Если там уже есть такое имя, спрашивает: заменить,
// оставить оба или не трогать, и показывает, чем файлы отличаются. Большое едет в фоне
// с окошком хода. after зовётся, когда в dest что-то поменялось (обновить список).
// Возвращает то, что появилось в dest сразу; nullptr - ждём ответа, едет в фоне или не вышло.
fs::Node* transfer(Window* owner, fs::Node* f, fs::Node* dest, bool move, Fn<void()> after = nullptr);

// Копирует src в dstDir под именем name, без вопросов. Мелкое сразу; большое в фоне,
// а возвращается уже созданный корень копии.
fs::Node* copyWithProgress(fs::Node* src, fs::Node* dstDir, const char* name);

// Переименовать f в name. Имя занято другим - вопрос со сравнением: заменить тот
// (он уйдёт в Корзину), взять свободное имя или отменить. after - когда имя сменилось.
void renameAsk(Window* owner, fs::Node* f, const char* name, Fn<void(fs::Node*)> after = nullptr);

// Две строки для вопроса о замене: что лежит в папке, что приходит и разница между ними.
void compareText(fs::Node* have, fs::Node* incoming, char* out, int cap);
}
