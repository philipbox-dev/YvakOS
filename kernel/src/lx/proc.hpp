// ЫвакОС - процессы, сигналы и futex модуля lx (proc.cpp, signal.cpp).
#pragma once
#include "internal.hpp"
#include "lx.hpp"

namespace yvak::lx {
i64  execInto(Proc* p, const char* lp, int argc, const char* const* argv, int envc,
              const char* const* envp, u64& entry, u64& sp, char* err, int errCap);
int  spawnTop(const char* lp, const char* root, const char* cwd, int argc, const char* const* argv,
              const Mount* mounts, int nmounts, char* err, int errCap, const char* const* env = nullptr,
              int ptyCols = 0, int ptyRows = 0);
void setMounts(Proc* p, const Mount* m, int n);
void freeTop(Proc* p);
Task* taskByTid(int tid);
Task* mainTask(Proc* p);
// Кому из задач процесса отдать сигнал: лучше той, у кого он не закрыт маской.
Task* pickTask(Proc* p, int sig);

i64  doClone(Proc* p, Task* t, Registers* r, u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls);
i64  doExecve(Proc* p, Task* t, Registers* r, int dirfd, u64 upath, u64 uargv, u64 uenvp);
i64  doWait(Proc* p, Task* t, int pid, u64 ustatus, int options, u64 urusage);

// futex: ключ - память процесса и адрес.
i64  futexWake(Mm* mm, u64 addr, int n, u32 bitset);
i64  futexCall(Proc* p, Task* t, const u64* a);

// Сигналы: вызовы rt_sigaction, rt_sigprocmask, kill и т. д. true - номер наш.
bool signalSyscall(Proc* p, Task* t, Registers* r, u64 nr, const u64* a, i64& ret, bool& noReturn);
// Синхронная ошибка (SIGSEGV, SIGILL, SIGFPE): обработчик есть - кадр, нет - конец.
void faultSignal(Task* t, Registers* r, int sig, u64 addr);
}
