// ЫвакОС - программы Linux x86-64: загрузка ELF и системные вызовы Linux (как WSL1).
// Цель - запускать готовые сборки (busybox, потом WebKit), не перенося их по одной.
#pragma once
#include "../types.h"
#include "../cpu/interrupts.hpp"

namespace yvak::lx {
// Вход syscall на этом ядре процессора: MSR LSTAR, STAR, FMASK, KERNEL_GS_BASE.
void initCpu(int cpu);

// Запустить программу. root - корень Linux в нашей ФС ("" - наш корень), path и cwd -
// пути внутри него; без "/" в имени при своём корне ищем в /bin, /usr/bin, /sbin.
// argv[0] - имя. pid или -1, причина - в err.
int  spawn(const char* root, const char* path, const char* cwd, int argc, const char* const* argv,
           char* err, int errCap);
// То же, плюс папки нашей ФС внутри корня (не больше трёх): { "/app", "/home/Я/Приложения/X.yapp" }.
// at "/" - слой поверх корня: папка программы /linux/apps/<id> или /linux/apps, тогда все.
struct Mount { const char* at; const char* to; };
// Где лежит /root программ Linux у вошедшего пользователя.
void userRootDir(char* out, int cap);
// env - свои переменные окружения поверх обычных ("GODEBUG=..."), с nullptr в конце.
int  spawnMounted(const char* root, const char* path, const char* cwd, int argc, const char* const* argv,
                  const Mount* mounts, int nmounts, char* err, int errCap, const char* const* env = nullptr,
                  int ptyCols = 0, int ptyRows = 0);
constexpr int LOSSLESS = -1;         // вместо ptyCols: без терминала, вывод не теряется, а ждёт readOutput
// С ptyCols/ptyRows программа получает псевдотерминал: termios, размер окна, сырой режим.
// Ввод с клавиатуры - через ptyInput (там построчная правка, эхо, Ctrl+C), размер - ptyResize.
void ptyInput(int pid, const char* s, int n);
void ptyResize(int pid, int cols, int rows);
// Соединения программы идут мимо перенаправления VPN (net::tcpSetRedirect).
void setVpnDirect(int pid);
bool running(int pid);
// Метка запуска: стол ставит её сразу после spawn, дети программы её наследуют, окно
// (/dev/yvak/window) получает метку открывшего процесса. 0 - без метки.
void setLaunchTag(int pid, u32 tag);
// Кэш файлов программ (страницы библиотек и данных): сколько держит и сколько отдать.
// memoryPressureCheck зовётся раз в секунду: при нехватке памяти отдаёт давно не нужное.
u64  fileCacheBytes();
u64  fileCacheTrim(u64 wantBytes);
void memoryPressureCheck();
bool launchTagAlive(u32 tag);        // жив ли ещё хоть один процесс с этой меткой
int  exitCode(int pid);              // после завершения: код или 128 + номер сигнала
int  readOutput(int pid, char* buf, int cap);   // вывод программы (stdout и stderr)
void kill(int pid);
int  programs();                     // сколько процессов Linux живо
bool layerBusy(u32 layers);          // открыта ли программа из этих слоёв (linuxpack::layerMask)
void killAll();
void reap(int pid);                  // забыть завершившуюся программу
// Программа, которой терминал отдаёт ввод (0 - нет), строка в её stdin, Ctrl+D.
void setForeground(int pid);
int  foreground();
void writeInput(int pid, const char* s, int n);   // что не влезло в inputRoom, пропадёт
int  inputRoom(int pid);
void closeInput(int pid);
// Список задач для "linux ps": строки "pid tid имя состояние".
int  listTasks(char* out, int cap);
void traceBlockedMains();          // linux debug: стек главных потоков, ждущих futex
void startDebugLog();
void traceCalls(const char* name, int count);   // linux trace: вызовы программы в журнал ядра                // раз в 15 с список задач в журнал ядра

// Из диспетчера прерываний.
void syscall(interrupts::Registers* r);
bool fault(interrupts::Registers* r);    // true - это поток Linux, разобрались
void tick(interrupts::Registers* r);     // таймер над потоком программы: просьба остановить
// Ошибка процессора в коде ядра, который работал за программу Linux (её вызов, подкачка
// страницы): программу снимаем, замки потока отпускаем. false - не наш случай, паника.
bool kernelFault(interrupts::Registers* r);
void armOops();                          // linux oops: следующий вызов программы уронит ядро
}
