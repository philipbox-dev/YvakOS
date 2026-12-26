// ЫвакОС - журнал соединений Телеграма. Каждое соединение получает номер, и в журнал
// ядра идут его шаги: к какому дата-центру и адресу, за сколько поднялся TCP, когда
// пришёл первый ответ, сколько байт прошло и почему всё кончилось. Отдельно копится
// сводка по адресам: так видно, какие адреса провайдер пропускает, а какие нет.
// Сам модуль ничего не знает о ядре: строки уходят в io::log.
#pragma once
#include "../types.h"

namespace yvak::tg::netlog {
// Шаги одного соединения. Нули значат "ещё не было".
struct Trace {
    u32 id = 0, ip = 0;
    int dc = 0;
    u64 startAt = 0, upAt = 0, firstRxAt = 0, lastRxAt = 0, lastTxAt = 0;
    u64 bytesIn = 0, bytesOut = 0;
    u64 silenceNoted = 0;        // о какой длине тишины уже написали
    bool open = false;
};

struct PeerStats {
    u32 ip = 0;
    int dc = 0;
    u32 tries = 0, tcpUp = 0, answered = 0, ended = 0;
    u64 bytesIn = 0, bytesOut = 0;
    u64 longestMs = 0;           // самое долгое соединение
    u64 lastAt = 0;
    char lastWhy[48] = {};
};

constexpr int MAX_PEERS = 24;

// Начало попытки: номер и запись "соединяюсь".
void begin(Trace& t, u32 ip, int dc, u64 now);
// TCP поднялся (для нашего сокета или для принятого чужого).
void tcpUp(Trace& t, u64 now);
// Байты по проводу. Первый принятый пакет отмечается в журнале.
void sent(Trace& t, u32 n, u64 now);
void received(Trace& t, u32 n, u64 now);
// Зовётся, когда ждали и ничего не пришло. Пишет о тишине на 30, 60, 120 с и дальше
// вдвое: при заморозке провайдером TCP жив, но байты не идут.
void idle(Trace& t, u64 now);
// Событие внутри соединения ("ключ выработан", "сессия готова").
void note(const Trace& t, const char* what, u64 now);
// Конец: причина, сколько жило, байты и сколько молчал сервер перед концом.
void end(Trace& t, const char* why, u64 now);

int peers(PeerStats* out, int cap);
// Сводка для терминала, строки с \n. Возвращает длину.
int summary(char* out, int cap, u64 now);
void reset();

// Для тестов и сводки: "149.154.167.51".
int formatIp(char* out, int cap, u32 ip);
}
