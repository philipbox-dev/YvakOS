// ЫвакОС - маленький веб-сервер, который отдаёт выбранные файлы телефону и принимает от него.
// Работает, пока открыто окно "На телефон". Адрес со случайным ключом, без него всё 404.
#pragma once
#include "desk.hpp"

namespace yvak::desk::share {
constexpr int MAX_FILES = 32, MAX_LOG = 24, WORKERS = 4;
struct Entry { char path[512]; u64 size; int taken; };          // taken - сколько раз скачали целиком
struct Got { char name[256]; u64 size, done; int state; };     // 0 идёт, 1 пришёл, 2 не вышло

// inbox - папка для присланного. false - нет сети или не открылся порт.
bool start(const char* inbox);
void stop();
bool running();
void url(char* out, int cap);                                  // "" - адреса нет
bool addFile(const char* path);                                // уже есть или нет места - false
void removeFile(int i);

int  files(Entry* out, int max);
int  received(Got* out, int max);
u32  version();                                                // растёт с каждой переменой
bool everOpened();                                             // телефон уже заходил
}
