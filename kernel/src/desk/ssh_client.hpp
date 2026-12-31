// ЫвакОС - SSH-клиент: задания ssh, scp и ssh-copy-id. Каждое идёт в своём потоке из пула, вывод
// и ввод через очереди: их разбирает окно (app_ssh.cpp) или команда Терминала.
#pragma once
#include "../net/ssh/keyfile.hpp"

namespace yvak::desk::sshc {
constexpr int JOBS = 6, FILES = 16, PATH = 512;
enum class Kind : u8 { SHELL, COMMAND, COPY, COPY_ID };

struct Task {
    Kind kind = Kind::SHELL;
    char user[64] = {}, host[256] = {};
    int  port = 22;
    char command[1024] = {};
    bool pty = true;                          // COMMAND: просить терминал (ssh -t)
    bool talk = true;                         // можно спрашивать пароль и про ключ сервера
    char expect[80] = {};                     // ssh -k: незнакомому серверу с таким отпечатком верить без вопроса
    // COPY: откуда и куда. up - наши файлы на сервер.
    bool up = false, recursive = false;
    int  nfiles = 0;
    char files[FILES][PATH] = {};             // свои пути полные, на сервере как написаны
    char to[PATH] = {};
    int  cols = 80, rows = 24;
};

int  start(const Task& t);                    // номер задания или -1: все заняты
int  output(int id, char* buf, int cap);      // что показать, 0 - пока ничего
bool input(int id, const char* s, int n);     // false - очередь полна, повторить позже
void endInput(int id);                        // ввода больше не будет
void resize(int id, int cols, int rows);
bool running(int id);
// Итог после running() == false: код выхода (255 - связь не состоялась), строка для человека.
int  finish(int id, char* note, int cap);
void stop(int id);                            // прервать и забыть

// Окно для задания. Из любого потока: откроет его поток интерфейса в tick.
void openWindow(const Task& t);
void tick();

// Разбор "[кто@]сервер". false - имя не годится.
bool target(const char* s, Task& t);

// Свой ключ ~/.ssh/id_ed25519.
net::ssh::KeyRead myKey(net::ssh::Key& k);    // BROKEN и при отсутствии файла
bool haveKeyFile();
bool makeKey(net::ssh::Key& k);               // создать и сохранить; уже есть - false
int  forgetHost(const char* host, int port);  // сколько строк known_hosts убрали
// Приписать к файлу в ~/.ssh, права 0600. Папку создаёт сам.
bool sshAppend(const char* name, const char* data, u64 n);
char* sshRead(const char* name, u64& n);      // освободить heap::kfree; nullptr - нет файла
}
