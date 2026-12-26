// ЫвакОС - TLS-клиент (HTTPS) поверх TCP-сокета.
#pragma once
#include "../types.h"

namespace yvak::net::tls {
struct Session;

// retry (если не nullptr) - true, когда сервер оборвал рукопожатие сам: стоит
// попробовать ещё раз с новым соединением.
Session* open(int sock, const char* host, char* err, int errCap, bool* retry = nullptr);
int  write(Session* s, const void* data, int len);
int  read(Session* s, void* buf, int cap, int timeoutMs);
void close(Session* s);
bool available();
// Корень Минцифры (Russian Trusted Root CA) для доменов .ru, .su, .рф. Включён сразу.
void setRussianRoots(bool on);
bool russianRoots();
// Случайные байты для ключей. Тот же пул, что у TLS, каждый блок через SHA-256.
void randomBytes(void* out, int n);
}
