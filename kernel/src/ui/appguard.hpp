// ЫвакОС - падение встроенной программы стола не роняет систему.
//
// Программы стола (Файлы, Доска, Настройки...) - код ядра в потоке интерфейса. Раньше
// любая их ошибка (чужая память, деление на ноль) уводила всё в панику. Теперь главный
// цикл стола ставит точку возврата, оконный менеджер помнит, в каком окне он сейчас,
// и исключение в этом потоке закрывает окно с уведомлением, как у программ Linux.
#pragma once
#include "../types.h"

namespace yvak::interrupts { struct Registers; }

namespace yvak::ui {
class Window;

namespace appguard {
struct KJmpBuf { u64 rbx, rbp, r12, r13, r14, r15, rsp, rip; };

// Главный цикл: точка возврата на этот проход. Зовётся из потока интерфейса.
KJmpBuf& point();
void arm();
// В какое окно оконный менеджер сейчас передал управление (nullptr - ни в какое).
Window* enter(Window* w);
void leave(Window* prev);
// Из обработчика исключений: true - поток интерфейса уходит в точку возврата.
bool tryRecover(interrupts::Registers* r);
// После возврата в точку: закрыть упавшее окно. Его заголовок - в title (пусто, если
// окно не известно). true - окно было и закрыто.
bool afterFault(char* title, int cap);
// Проверка руками: следующая отрисовка окна в фокусе упадёт (команда "oops окно").
void armOops();
bool oopsArmed(Window* w);

// RAII-метка "мы внутри окна w".
struct Scope {
    Window* prev;
    explicit Scope(Window* w) : prev(enter(w)) {}
    ~Scope() { leave(prev); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
}
}

extern "C" int kjmp_save(yvak::ui::appguard::KJmpBuf* b);
extern "C" [[noreturn]] void kjmp_jump(yvak::ui::appguard::KJmpBuf* b, int v);
