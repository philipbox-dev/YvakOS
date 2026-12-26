// ЫвакОС - дисциплина линии псевдотерминала: строки, правка, эхо, сигналы, сырой режим.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "lx/ldisc.hpp"

using namespace yvak::lx;

struct Run {
    char d[512], e[512];
    Out deliver{d, sizeof(d)}, echo{e, sizeof(e)};
    InputResult r;
    std::string got() const { return std::string(d, deliver.len); }
    std::string shown() const { return std::string(e, echo.len); }
};

static Run input(const Termios& t, LineEdit& le, const char* s) {
    Run x;
    x.r = inputProcess(t, le, s, (int)strlen(s), x.deliver, x.echo);
    return x;
}

static void canonicalDeliversWholeLine() {
    Termios t = defaultTermios(); LineEdit le;
    Run a = input(t, le, "ab");
    assert(a.got().empty() && a.shown() == "ab");
    Run b = input(t, le, "c\r");                  // Enter приходит как \r, ICRNL делает \n
    assert(b.got() == "abc\n" && b.shown() == "c\n");
}

static void backspaceErasesUtf8() {
    Termios t = defaultTermios(); LineEdit le;
    Run a = input(t, le, "x\xd0\x96\x7f\r");
    assert(a.got() == "x\n");
    assert(a.shown() == "x\xd0\x96\b \b\n");
}

static void killAndWordErase() {
    Termios t = defaultTermios(); LineEdit le;
    assert(input(t, le, "one two\x17\r").got() == "one \n");
    assert(input(t, le, "garbage\x15ok\r").got() == "ok\n");
}

static void ctrlCSignalsAndFlushes() {
    Termios t = defaultTermios(); LineEdit le;
    Run a = input(t, le, "half\x03");
    assert(a.r.signal == 2 && a.got().empty() && le.len == 0);
    assert(a.shown() == "half^C");
}

static void ctrlDOnEmptyLineIsEof() {
    Termios t = defaultTermios(); LineEdit le;
    assert(input(t, le, "\x04").r.eof);
    Run b = input(t, le, "ab\x04");               // на непустой - отдать строку без \n
    assert(!b.r.eof && b.got() == "ab");
}

static void rawModePassesBytes() {
    Termios t = defaultTermios(); LineEdit le;
    t.lflag &= ~(tio::ICANON | tio::ECHO | tio::ISIG);
    t.iflag &= ~tio::ICRNL;
    Run a = input(t, le, "q\x03\x1b[A\r");
    assert(a.got() == "q\x03\x1b[A\r" && a.r.signal == 0 && a.shown().empty());
}

static void noEchoStillDelivers() {
    Termios t = defaultTermios(); LineEdit le;
    t.lflag &= ~tio::ECHO;
    Run a = input(t, le, "secret\r");             // пароль: строка есть, эха нет
    assert(a.got() == "secret\n" && a.shown().empty());
}

static void outputAddsCarriageReturn() {
    Termios t = defaultTermios();
    char b[32]; Out o{b, sizeof(b)};
    outputProcess(t, "a\nb", 3, o);
    assert(std::string(b, o.len) == "a\r\nb");
    t.oflag &= ~tio::OPOST;
    Out o2{b, sizeof(b)};
    outputProcess(t, "a\nb", 3, o2);
    assert(std::string(b, o2.len) == "a\nb");
}

static void outRespectsCap() {
    char b[3]; Out o{b, sizeof(b)};
    o.put("abcdef");
    assert(o.len == 3);
}

int main() {
    canonicalDeliversWholeLine();
    backspaceErasesUtf8();
    killAndWordErase();
    ctrlCSignalsAndFlushes();
    ctrlDOnEmptyLineIsEof();
    rawModePassesBytes();
    noEchoStillDelivers();
    outputAddsCarriageReturn();
    outRespectsCap();
    std::puts("test_ldisc: ok");
    return 0;
}
