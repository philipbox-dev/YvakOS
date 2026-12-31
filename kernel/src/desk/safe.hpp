// ЫвакОС - сейф: папка под паролем одним файлом "Имя.сейф".
//
// Открытый сейф лежит только в памяти, в /media/Сейфы/Имя: ни снимок системы, ни Корзина его
// файлов не видят, на диск уходит один шифр. Изменения дописываются в файл сами. Всю работу
// (scrypt, шифр, запись) делает свой поток, окну остаётся спрашивать safeState.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
constexpr const char* SAFE_EXT = ".сейф";
constexpr u64 SAFE_MAX_BYTES = 128ull << 20;

enum SafeOp { SAFE_OPEN, SAFE_NEW, SAFE_PACK, SAFE_CLOSE };
// path: файл сейфа, для SAFE_PACK папка, для SAFE_CLOSE открытый сейф. false - ещё занят прошлым.
bool safeStart(SafeOp op, const char* path, const char* pass);
struct SafeState { bool busy = false, ok = false; const char* why = ""; char root[256] = {}; };
SafeState safeState();

int safeCount();
fs::Node* safeRoot(int i);
int safeOf(fs::Node* n);              // в каком открытом сейфе лежит, -1 ни в каком
u32 safeSig();                        // меняется, когда сейф открыли или закрыли
void safeCloseAll();                  // выход и выключение: дописать и закрыть, ждёт конца
Window* launchSafe(const char* path); // файл .сейф - ввод пароля, папка - закрыть её паролем,
                                      // "новый:/папка" - создать пустой
}
