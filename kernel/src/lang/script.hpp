// YvakOS - YScript: a small Python-like language (English keywords).
//
// Numbers: exact 64-bit integers plus fixed-point floats (16.16) - the kernel is
// built without SSE, so real doubles are unavailable. Integers are ideal for
// pointers/uint32/bitwise/syscalls; floats cover simple decimals.
//
// Public API mirrors the old lang:: interface so the shell and IDE keep working.
#pragma once

namespace yvak::lang {

using Out = void (*)(const char*);

// Check syntax only (no run). Returns true when there are no errors.
bool check(const char* src, Out out);

// Compile and execute. Returns true when the program ran without errors.
bool run(const char* src, Out out);

// Compile and report bytecode size without running (used by `build`/`check`).
bool compileInfo(const char* src, Out out);

// ---- cooperative stepper (lets programs sleep / wait for input / animate) ----
enum { YS_IDLE = 0, YS_RUNNING, YS_WAIT_INPUT, YS_WAIT_TIME, YS_DONE, YS_ERROR };

bool runStart(const char* src, Out out);   // compile and begin; false on compile error
int  runStep();                            // run a slice; returns YS_* status
bool active();                             // a program is currently running/waiting
bool waitingInput();                       // program is blocked on input()
void provideInput(const char* line);       // supply a line for input()
void postEvent(int type, int a, int b);    // feed a window event (1=key,2=move,3=click)
void stop();                               // abort the running program (e.g. window closed)

} // namespace yvak::lang
