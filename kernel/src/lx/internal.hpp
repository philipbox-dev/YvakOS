// ЫвакОС - общее для модуля lx. Как в Linux: память (Mm) и таблица дескрипторов (FdTable)
// - отдельные объекты со счётчиком ссылок, процесс (Proc) - группа задач (Task, поток
// Linux). fork копирует память и таблицу, vfork и posix_spawn делят память, потоки делят
// всё. Открытый файл (Fd) тоже со счётчиком: после dup и fork смещение общее.
#pragma once
#include "../types.h"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../cpu/interrupts.hpp"
#include "ldisc.hpp"

namespace yvak::lx {
using Registers = interrupts::Registers;

// Ошибки Linux (возвращаются как -errno).
enum Errno {
    E_PERM = 1, E_NOENT = 2, E_SRCH = 3, E_INTR = 4, E_IO = 5, E_NOEXEC = 8, E_BADF = 9, E_CHILD = 10,
    E_AGAIN = 11, E_NOMEM = 12, E_ACCES = 13, E_FAULT = 14, E_EXIST = 17, E_NOTDIR = 20, E_ISDIR = 21,
    E_INVAL = 22, E_MFILE = 24, E_NOTTY = 25, E_SPIPE = 29, E_PIPE = 32, E_RANGE = 34, E_DEADLK = 35, E_NOSYS = 38,
    E_NODEV = 19, E_LOOP = 40, E_OPNOTSUPP = 95, E_TIMEDOUT = 110,
};

constexpr u64 PAGE = 4096;
// Верх адресов программы: всё выше - ядро, туда программе нельзя ничего отображать.
constexpr u64 USER_TOP = 1ull << 47;
constexpr int MAX_VMA = 16384;    // Mesa, LLVM и десятки потоков WebKit: областей много
constexpr int MAX_FD = 256;
constexpr int OUT_CAP = 32 * 1024;
constexpr int PATH_CAP = 256;
constexpr int MAX_MOUNTS = 6;
constexpr int NSIG = 65;

enum Prot : u8 { PR_READ = 1, PR_WRITE = 2, PR_EXEC = 4 };
enum VmaKind : u8 { VK_ANON, VK_STACK, VK_HEAP, VK_IMAGE, VK_SHARED };
struct Shm;
// Область памяти. VK_SHARED - окно в общий объект shm с его смещения shmOff (start).
// priv - частное окно в объект (файл): страницы читаются из него, запись - в свою копию.
struct Vma { u64 start, end; u8 prot; u8 kind; Shm* shm = nullptr; u64 shmOff = 0; bool priv = false; };

// Адресное пространство: общее у потоков и у vfork-ребёнка до execve.
struct Mm {
    int refs = 1;
    u64 cr3 = 0;
    // Растёт по мере надобности: полный список на MAX_VMA весит почти мегабайт, и каждый
    // fork его заводил, чистил и копировал.
    Vma* vma = nullptr;
    int nvma = 0, capVma = 0;
    u64 brkStart = 0, brkCur = 0;
    u64 mmapTop = 0;
    Mutex lk;
};

// Терминал программы: её вывод забирает терминал ЫвакОС. Общий у всех её детей.
struct Tty {
    int refs = 1;
    Lock lk;
    char out[OUT_CAP];
    int outHead = 0, outLen = 0;
    static constexpr int IN_CAP = 4096;
    char in[IN_CAP];                 // ввод с клавиатуры: строки, набранные в терминале
    int inHead = 0, inLen = 0;
    bool inEof = false;              // Ctrl+D: следующее чтение вернёт конец
    // Псевдотерминал окна (lx::spawnPty): программа видит настоящий терминал - termios,
    // размер, сырой режим; вывод не теряется, а ждёт, пока окно заберёт.
    bool pty = false;
    bool lossless = false;           // не терминал, а канал (SSH): байты как есть, вывод тоже ждёт
    Termios tio = defaultTermios();
    LineEdit edit;
    u16 rows = 30, cols = 100;
    int fgPgid = 0;                  // группа переднего плана (TIOCSPGRP), ей идёт Ctrl+C
};

struct Pipe {
    Lock lk;
    static constexpr u32 CAP = 64 * 1024;
    u8 buf[CAP];
    u32 head = 0, len = 0;
    int readers = 0, writers = 0;
    u32 seq = 0;                     // записей (EPOLLET)
};

enum FdKind : u8 {
    FD_NONE, FD_TTY_IN, FD_TTY_OUT, FD_FILE, FD_DIR, FD_NULL, FD_ZERO, FD_RANDOM, FD_TEXT,
    FD_PIPE_R, FD_PIPE_W, FD_EVENT, FD_MEMFD, FD_SOCK, FD_EPOLL, FD_TIMER, FD_WINDOW, FD_AUDIO,
    FD_MIC,
    FD_PROCDIR,                      // папка в /proc, список готов в text
};
// Открытый файл (open file description).
struct Fd {
    int refs = 1;
    u8 kind = FD_NONE;
    int flags = 0;                   // O_* при открытии (O_APPEND, O_NONBLOCK, режим доступа)
    void* node = nullptr;            // fs::Node файла или папки
    u64 off = 0;                     // смещение; у папки - номер следующей записи
    char* text = nullptr;            // FD_TEXT: готовое содержимое (/proc), куча ядра
    u64 textLen = 0;
    Pipe* pipe = nullptr;
    Shm* shm = nullptr;              // FD_MEMFD
    void* obj = nullptr;             // FD_SOCK, FD_EPOLL, FD_TIMER: своё описание
    Tty* tty = nullptr;
    volatile u64 counter = 0;        // eventfd
    bool semaphore = false;
    char path[PATH_CAP] = {};        // путь, как его видит программа
};

struct FdTable {
    int refs = 1;
    Fd* f[MAX_FD] = {};
    bool cloexec[MAX_FD] = {};
    Lock lk;
};

struct SigAction { u64 handler = 0, flags = 0, restorer = 0, mask = 0; };

enum ProcState : u8 { PS_FREE, PS_LIVE, PS_ZOMBIE };

struct Proc {
    volatile ProcState state = PS_FREE;
    int pid = 0, ppid = 0, pgid = 0;
    Mm* mm = nullptr;
    FdTable* fds = nullptr;
    Tty* tty = nullptr;
    SigAction sig[NSIG];
    int nthreads = 0;
    char name[64] = {};
    char cwd[PATH_CAP] = {};         // рабочая папка, путь Linux
    char root[PATH_CAP] = {};        // корень Linux в нашей ФС ("" - наш корень)
    char exe[PATH_CAP] = {};         // путь программы (Linux) для /proc/self/exe
    // Папки нашей ФС, подставленные внутрь корня: /app - папка приложения, /media/home -
    // домашняя папка человека, /tmp - в памяти. Наследуются детьми.
    char mountAt[MAX_MOUNTS][32] = {};
    char mountTo[MAX_MOUNTS][PATH_CAP] = {};
    u32 layers = 0;                  // слои программ поверх корня, биты linuxpack::layerRoot
    // execve в многопоточной программе: остальные задачи уходят, пока эта меняет память.
    struct Task* volatile execBy = nullptr;
    volatile bool exiting = false;   // exit_group или смерть от сигнала: задачи уходят
    int exitStatus = 0;              // как у wait4: код << 8 или номер сигнала
    bool topLevel = false;           // запущена из терминала, её прибирает терминал
    u32 launchTag = 0;               // метка запуска со стола: по ней окно узнаёт своё приложение
    bool vpnDirect = false;          // сам VPN (sing-box): его соединения идут мимо перенаправления
    volatile bool vforkWait = false; // родитель ждёт, пока ребёнок не сделает execve или exit
    volatile u64 alarmAt = 0;        // ITIMER_REAL: когда послать SIGALRM (монотонные мкс), 0 - нет
    u64 alarmEvery = 0;
    int vforkParent = 0;
};

enum TaskState : u8 { TS_FREE, TS_READY, TS_RUN };

struct Task {
    volatile TaskState state = TS_FREE;
    int tid = 0;
    int kthread = -1;                // поток ядра-исполнитель
    Proc* proc = nullptr;
    u64 clearTid = 0;                // CLONE_CHILD_CLEARTID / set_tid_address
    char name[16] = {};              // PR_SET_NAME потока ("" - как у процесса)
    u64 fsBase = 0;                  // TLS задачи: clone (CLONE_SETTLS) и arch_prctl(ARCH_SET_FS)
    u64 gsBase = 0;                  // arch_prctl(ARCH_SET_GS)
    volatile u64 sigPending = 0;     // бит (n - 1) - сигнал n
    u64 sigMask = 0;
    u64 restoreMask = 0;             // ppoll, pselect, sigsuspend: маска до вызова, вернуть
    bool hasRestore = false;         //   после доставки сигнала (она попадёт в кадр)
    u64 altStack = 0, altSize = 0;
    Registers frame;                 // с чего начать (новая задача)
    u64 callRsp = 0, callArg0 = 0;   // для linux debug: стек и первый аргумент текущего вызова
    volatile u32 lastNr = 0;         // для linux ps: последний вызов, идёт ли он сейчас
    volatile bool inCall = false;
    volatile bool futexSleep = false;  // спит на futex: будит futexWake
    volatile bool sleeping = false;  // спит в waitTick: lxKick разбудит
    bool kernelDying = false;        // ядро упало в её вызове: kernelFault уже снимает
    u64 calls = 0;
    u64 startTicks = 0;              // счётчик потока-исполнителя, когда задача началась
    char dbg[96] = {};               // чего ждёт (poll: номер:вид:события)
};

// ---- задачи и процессы (proc.cpp) ----
Task* currentTask();
Proc* current();
Proc* procByPid(int pid);
extern Lock g_procLk;
void forEachProc(void (*fn)(Proc*, void*), void* ctx);
void forEachTask(Proc* p, void (*fn)(Task*, void*), void* ctx);   // под g_procLk
// Задача уходит (exit, сигнал, exit_group). Кадр r переписывается на возврат в исполнитель.
void exitTask(Task* t, Registers* r);
void exitGroup(Proc* p, int status, Registers* r);
// Сигналы: послать, доставить при выходе в программу, проверить, прерван ли сон.
void sendSignal(Proc* p, Task* t, int sig);
void deliverSignals(Task* t, Registers* r);
bool interrupted(Task* t);
// Ожидание: true - пора бросить (сигнал или конец процесса).
bool waitTick(Task* t, int& spins);
// Что-то изменилось (данные в канале или сокете, futex, сигнал, ввод): спящих - будить.
void lxKick();                       // случилось событие: разбудить ждущих в poll, read и т.п.
void lxKickAll();                    // и ждущих futex: сигнал, выход
u32 lxCpuMask();     // на каких ядрах живут задачи программ Linux
int lxCpuCount();    // сколько ядер видят программы Linux
// Будильник процесса (alarm, setitimer): пора - послать SIGALRM.
void checkAlarm(Proc* p);

// ---- память (mem.cpp) ----
Mm*  mmNew();
Mm*  mmClone(Mm* src);               // копия всех страниц (fork)
void mmPut(Mm* m);                   // отпустить; последняя ссылка освобождает
int  vmaFind(Proc* p, u64 addr);
bool vmaAdd(Proc* p, u64 start, u64 end, u8 prot, u8 kind);
void vmaRemove(Proc* p, u64 start, u64 end);     // и страницы снимает
void vmaDiscard(Proc* p, u64 start, u64 end);    // MADV_DONTNEED: страницы снять, области оставить
bool vmaProtect(Proc* p, u64 start, u64 end, u8 prot);
u64  vmaPick(Proc* p, u64 len);                 // свободное место сверху вниз, 0 - нет
// Страницы [va, va+n) есть и доступны (read/write): заводит недостающие. false - нельзя.
bool touch(Proc* p, u64 va, u64 n, bool write);
bool copyIn(Proc* p, void* dst, u64 va, u64 n);
bool copyOut(Proc* p, u64 va, const void* src, u64 n);
int  strIn(Proc* p, char* dst, u64 va, int cap); // длина или -1
// Запись в память, чей CR3 не загружен (новая программа при exec).
bool poke(Proc* p, u64 va, const void* src, u64 n);
// Ошибка страницы: true - страницу завели, можно повторять.
bool demandPage(Proc* p, u64 addr, bool write);

// ---- файлы (files.cpp) ----
bool fileSyscall(Proc* p, u64 nr, const u64* a, i64& ret);
FdTable* fdsNew();
FdTable* fdsClone(FdTable* src);
void fdsPut(FdTable* t);
void closeOnExec(FdTable* t);
Fd*  fdGet(Proc* p, int fd);         // без новой ссылки; nullptr - нет такого. Только сравнить!
Fd*  fdAcquire(Proc* p, int fd);     // с новой ссылкой, под замком таблицы
// Ссылка на дескриптор на время вызова: соседний поток может закрыть номер, пока
// вызов спит или работает с Fd, и без ссылки это было бы чтение освобождённой памяти.
struct FdHold {
    Fd* f;
    FdHold(Proc* p, int fd) : f(fdAcquire(p, fd)) {}
    ~FdHold();
    FdHold(const FdHold&) = delete;
    FdHold& operator=(const FdHold&) = delete;
};
Fd*  fdNew(u8 kind);
void fdRef(Fd* f);
void fdPut(Fd* f);
int  fdInstall(Proc* p, Fd* f, bool cloexec, int from = 0);  // номер или -E_MFILE
i64  fdWrite(Proc* p, Fd* f, const char* data, u64 n);
i64  fdRead(Proc* p, Fd* f, char* data, u64 n);
// Путь программы в узел нашей ФС: ссылки "!<symlink>" разворачиваются.
void* lookupLinux(Proc* p, const char* lpath, bool followLast, char* resolved = nullptr);
// Папка со всеми её слоями: дети корня и установленных программ. Сколько узлов в out,
// главный (тот же, что даёт lookupLinux) последний.
int  mergedDirs(Proc* p, const char* lpath, void** out, int cap);
int  linuxPathOf(Proc* p, int dirfd, const char* upath, char* out);
void ttyOut(Tty* t, const char* s, u64 n);
i64  ttyWrite(Task* t, Tty* y, const char* s, u64 n);   // запись программы: у псевдотерминала с ожиданием места
i64  ttyIoctl(Proc* p, Tty* y, u64 req, u64 arg);
void ttySignalGroup(Tty* y, int pgid, int sig);
i64  ttyRead(Task* t, Fd* f, char* data, u64 n);

// ---- каналы, eventfd, poll (ipc.cpp) ----
bool ipcSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret);
// Готовность дескриптора: биты POLLIN 1, POLLOUT 4, POLLERR 8, POLLHUP 16.
int  pollMask(Fd* f);
i64  pipeRead(Task* t, Fd* f, char* data, u64 n);
i64  pipeWrite(Task* t, Fd* f, const char* data, u64 n);
void pipeClose(Fd* f);

// ---- общая память (shm.cpp) ----
Shm* shmNew(u64 size);
void shmRef(Shm* s);
void shmPut(Shm* s);
u64  shmSize(Shm* s);
int  shmRefs(Shm* s);
u64  shmPage(Shm* s, u64 index);     // физический адрес страницы (заводится), 0 - нет памяти
bool shmResize(Shm* s, u64 size);
bool vmaAddShared(Proc* p, u64 start, u64 end, u8 prot, Shm* s, u64 off, bool priv = false);
// Кэш страниц файла: один объект на файл (путь, размер, время), страницы - по требованию.
Shm* fileCache(void* node, const char* path);
bool shmFill(Shm* s, void* node, u64 size);          // содержимое файла в объект памяти
i64  shmCopy(Shm* s, u64 off, void* out, u64 n);      // прочитать кусок объекта, сколько есть
void fileCacheDrop(void* node);
void fileCacheWrite(void* node, u64 off, const char* data, u64 n);   // запись программы: и в кэш
void fileCacheResize(void* node);                                      // после ftruncate
bool sysvSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret);   // shmget, semget (sysv.cpp)
void sysvExit(Proc* p);                                                // процесс ушёл: SEM_UNDO
bool shmSyscall(Proc* p, u64 nr, const u64* a, i64& ret);
i64  shmRead(Fd* f, char* data, u64 n);
i64  shmWrite(Fd* f, const char* data, u64 n);

// ---- сокеты, epoll, timerfd (sock.cpp, epoll.cpp) ----
bool sockSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret);
bool epollSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret);
int  sockPollMask(Fd* f);
int  timerPollMask(Fd* f);
int  epollPollMask(Fd* f);
i64  sockRead(Task* t, Fd* f, char* data, u64 n);
i64  sockWrite(Task* t, Fd* f, const char* data, u64 n);
i64  timerRead(Task* t, Fd* f, char* data, u64 n);
void objClose(Fd* f);                // сокет, epoll, таймер: последний close

// ---- окно /dev/yvak/window (window.cpp) ----
Fd*  windowOpen(Proc* p);
void windowClose(Fd* f);
i64  windowWrite(Fd* f, const char* data, u64 n);
i64  windowRead(Task* t, Fd* f, char* data, u64 n);
int  windowPollMask(Fd* f);
Fd*  audioOpen();                                  // /dev/yvak/audio (audio.cpp)
void audioClose(Fd* f);
i64  audioWrite(Task* t, Fd* f, const char* data, u64 n);
i64  audioRead(Fd* f, char* data, u64 n);
int  audioPollMask(Fd* f);
// /dev/yvak/mic (audio.cpp): чтение - моно 16 бит 48 кГц с микрофона системы.
Fd*  micOpen();
void micClose(Fd* f);
i64  micRead(Task* t, Fd* f, char* data, u64 n);
int  micPollMask(Fd* f);

// ---- загрузка (elf.cpp) ----
// Загрузить программу (и её ld.so) в p->mm, собрать стек. entry и sp - куда прыгать.
bool loadElf(Proc* p, Shm* file, int argc, const char* const* argv,
             int envc, const char* const* envp, u64& entry, u64& sp, char* err, int errCap);

// ---- время (lx.cpp) ----
u64 nowUs();
u64 monoUs();
}
