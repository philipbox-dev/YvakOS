// ЫвакОС - точное время из интернета (SNTP).
#pragma once
#include "../types.h"

namespace yvak::net::ntp {
void start();                       // поток, который раз в час сверяет часы
void setEnabled(bool on);
bool enabled();
void syncNow();                     // не дожидаясь часа

// Спросить сервер (nullptr - по списку) и, если set, поправить часы. offsetMs - на сколько
// наши часы отставали. Ждёт ответа, поток интерфейса этим не занимать.
const char* query(const char* server, bool set, i64* offsetMs, const char** who);

struct State { bool synced; u64 at; i64 offsetMs; char server[48]; char error[96]; };
State state();                      // at - rtc::epoch() последней удачной сверки
}
