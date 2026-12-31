// ЫвакОС - SSH-сервер: терминал ЫвакШелл, bash из слоя Linux, scp и sftp с другого компьютера.
//
// Выключен, пока его не включат. Пускает только вошедшего сейчас пользователя, только из
// домашней сети и по умолчанию только по ключу. sudo по сети нет, порты не перенаправляет.
#pragma once
#include "../net/ssh/keyfile.hpp"
#include "../net/ssh/sftp.hpp"

namespace yvak::desk::sshd {
void tick(bool loggedIn);                 // поток интерфейса, каждый проход
void userLeft();                          // "Выйти": закрыть порт и сеансы
bool listening();
int  port();
int  sessions();                          // сколько вошли
void kick();                              // закрыть все
bool hostFingerprint(char out[net::ssh::FINGERPRINT]);
int  keyCount();                          // строк в authorized_keys
enum class Added { OK, ALREADY, BAD, FAILED };
Added addKey(const char* line, u64 n);

// Файлы пользователя для SFTP (sshd_files.cpp), по одному на соединение.
net::ssh::sftp::Files* makeFiles();
void freeFiles(net::ssh::sftp::Files* f);
}
