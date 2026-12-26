// ЫвакОС - дисциплина линии псевдотерминала, как n_tty в Linux: termios, построчный ввод с
// правкой (Backspace, Ctrl+U, Ctrl+W), эхо, Ctrl+C и Ctrl+\ как сигналы, \n в \r\n на
// выводе. Чистая часть без ядра, тест tests/test_ldisc.cpp.
#pragma once
#include "../types.h"

namespace yvak::lx {
// Ровно struct termios ядра Linux (ioctl TCGETS/TCSETS): 36 байт.
struct Termios {
    u32 iflag, oflag, cflag, lflag;
    u8 line;
    u8 cc[19];
};
static_assert(sizeof(Termios) == 36, "termios ядра Linux - 36 байт");

namespace tio {
constexpr u32 IGNCR = 0x80, ICRNL = 0x100, INLCR = 0x40, IXON = 0x400, IUTF8 = 0x4000;
constexpr u32 OPOST = 1, ONLCR = 4;
constexpr u32 CS8 = 0x30, CREAD = 0x80, B38400 = 0xF;
constexpr u32 ISIG = 1, ICANON = 2, ECHO = 8, ECHOE = 0x10, ECHOK = 0x20, ECHONL = 0x40, NOFLSH = 0x80,
              ECHOCTL = 0x200, ECHOKE = 0x800, IEXTEN = 0x8000;
enum Cc { VINTR = 0, VQUIT = 1, VERASE = 2, VKILL = 3, VEOF = 4, VTIME = 5, VMIN = 6, VSTART = 8,
          VSTOP = 9, VSUSP = 10, VEOL = 11, VREPRINT = 12, VDISCARD = 13, VWERASE = 14, VLNEXT = 15, VEOL2 = 16 };
}

inline Termios defaultTermios() {
    using namespace tio;
    Termios t{};
    t.iflag = ICRNL | IXON | IUTF8;
    t.oflag = OPOST | ONLCR;
    t.cflag = B38400 | CS8 | CREAD;
    t.lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE | IEXTEN;
    t.cc[VINTR] = 3; t.cc[VQUIT] = 0x1C; t.cc[VERASE] = 0x7F; t.cc[VKILL] = 0x15; t.cc[VEOF] = 4;
    t.cc[VTIME] = 0; t.cc[VMIN] = 1; t.cc[VSTART] = 0x11; t.cc[VSTOP] = 0x13; t.cc[VSUSP] = 0x1A;
    t.cc[VREPRINT] = 0x12; t.cc[VDISCARD] = 0x0F; t.cc[VWERASE] = 0x17; t.cc[VLNEXT] = 0x16;
    return t;
}

// Буфер с пределом: лишнее молча не пишется.
struct Out {
    char* buf;
    int cap;
    int len = 0;
    void put(char c) { if (len < cap) buf[len++] = c; }
    void put(const char* s) { while (*s) put(*s++); }
};

// Вывод программы на экран: OPOST|ONLCR превращает \n в \r\n.
inline void outputProcess(const Termios& t, const char* in, int n, Out& out) {
    bool crlf = (t.oflag & tio::OPOST) && (t.oflag & tio::ONLCR);
    for (int i = 0; i < n; ++i) {
        if (crlf && in[i] == '\n') out.put('\r');
        out.put(in[i]);
    }
}

// Набираемая строка в построчном режиме.
struct LineEdit {
    static constexpr int CAP = 4096;
    char buf[CAP];
    int len = 0;
};

// Что получилось из ввода: готовые для чтения байты, эхо на экран, сигнал, конец ввода.
struct InputResult {
    int signal = 0;      // 2 SIGINT, 3 SIGQUIT, 20 SIGTSTP
    bool eof = false;    // Ctrl+D на пустой строке
};

namespace detail {
inline void echoChar(const Termios& t, u8 c, Out& echo) {
    if (!(t.lflag & tio::ECHO)) return;
    if ((t.lflag & tio::ECHOCTL) && c < 0x20 && c != '\t' && c != '\n') { echo.put('^'); echo.put((char)(c + '@')); return; }
    echo.put((char)c);
}
// Стереть последний символ строки (UTF-8 целиком). true - было что стирать.
inline bool eraseOne(const Termios& t, LineEdit& le, Out& echo) {
    if (!le.len) return false;
    do { --le.len; } while (le.len && ((u8)le.buf[le.len] & 0xC0) == 0x80);
    if ((t.lflag & tio::ECHO) && (t.lflag & tio::ECHOE)) echo.put("\b \b");
    return true;
}
}

// Байты с клавиатуры через дисциплину. deliver - то, что программа прочтёт.
inline InputResult inputProcess(const Termios& t, LineEdit& le, const char* in, int n, Out& deliver, Out& echo) {
    using namespace tio;
    InputResult r;
    for (int i = 0; i < n; ++i) {
        u8 c = (u8)in[i];
        if (c == '\r') {
            if (t.iflag & IGNCR) continue;
            if (t.iflag & ICRNL) c = '\n';
        } else if (c == '\n' && (t.iflag & INLCR)) c = '\r';
        if (t.lflag & ISIG) {
            int sig = c == t.cc[VINTR] ? 2 : c == t.cc[VQUIT] ? 3 : c == t.cc[VSUSP] ? 20 : 0;
            if (sig && c) {
                if (!(t.lflag & NOFLSH)) le.len = 0;
                detail::echoChar(t, c, echo);
                r.signal = sig;
                continue;
            }
        }
        if (!(t.lflag & ICANON)) {
            deliver.put((char)c);
            detail::echoChar(t, c, echo);
            continue;
        }
        if (c == t.cc[VERASE] || c == 0x08) { detail::eraseOne(t, le, echo); continue; }
        if (c == t.cc[VKILL]) { while (detail::eraseOne(t, le, echo)) {} continue; }
        if (c == t.cc[VWERASE] && (t.lflag & IEXTEN)) {
            while (le.len && le.buf[le.len - 1] == ' ') detail::eraseOne(t, le, echo);
            while (le.len && le.buf[le.len - 1] != ' ') detail::eraseOne(t, le, echo);
            continue;
        }
        if (c == t.cc[VEOF] && c) {
            if (!le.len) { r.eof = true; continue; }
            for (int k = 0; k < le.len; ++k) deliver.put(le.buf[k]);
            le.len = 0;
            continue;
        }
        if (c == '\n' || (c == t.cc[VEOL] && c) || (c == t.cc[VEOL2] && c)) {
            for (int k = 0; k < le.len; ++k) deliver.put(le.buf[k]);
            deliver.put((char)c);
            le.len = 0;
            if ((t.lflag & ECHO) || (t.lflag & ECHONL)) echo.put('\n');
            continue;
        }
        if (le.len < LineEdit::CAP - 1) {
            le.buf[le.len++] = (char)c;
            detail::echoChar(t, c, echo);
        }
    }
    return r;
}
}
