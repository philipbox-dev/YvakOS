// ЫвакОС - VPN через sing-box (VLESS+REALITY, Hysteria2). sing-box запускается слоем
// Linux, ядро скачивает подписки, пишет ему конфиг и, когда он поднялся, включает
// перенаправление TCP (net::tcpSetRedirect): весь трафик системы и программ Linux
// идёт через VPN, кроме локальной сети и самого sing-box. Упал sing-box - перенаправление
// снимается сразу, и сеть работает напрямую, пока он не поднимется снова.
// Файлы: /home/.vpn (подписки, их последние списки, конфиг, состояние). Ключи из
// подписок живут только там.
#pragma once
#include "../types.h"

namespace yvak::vpn {
constexpr int MAX_SUBS = 16, MAX_SERVERS = 128;

enum State { ST_OFF, ST_STARTING, ST_ON, ST_FAILED };

struct SubInfo {
    char name[64];
    char url[512];
    int servers;          // сколько серверов дала в последний раз
    int skipped;          // ссылки, которые мы не поддерживаем
    char status[96];      // "обновлена", "ошибка: ..."
    char traffic[96];     // из subscription-userinfo: "12,3 из 100 ГБ, до 2026-12-31"
};

// Поток службы. Звать после sched::init и монтирования /home.
void start();

int  subCount();
bool subAt(int i, SubInfo& out);
// Добавить подписку и сразу скачать. name может быть пустым: возьмём из ответа или адреса.
bool addSub(const char* url, const char* name);
bool removeSub(int i);
void refresh();                    // скачать все подписки заново

void setEnabled(bool on);
bool enabled();
State state();
const char* stateText();           // "подключено: NL", "sing-box не найден" и т. п.

int  serverCount();
// Имя (как в sing-box), вид ("VLESS", "Hysteria2"), задержка: мс, 0 - не отвечает, -1 - не проверяли.
bool serverAt(int i, char* name, int nameCap, const char** kind, int& delayMs);
// Через какой сервер идёт трафик сейчас ("" - не подключено) и выбран ли он вручную.
void current(char* out, int cap, bool& manual);
// nullptr или "" - автоматически самый быстрый.
void select(const char* name);
void testDelays();                 // проверить все серверы сейчас

// Меняется при любом изменении: интерфейсу пора перерисоваться.
yvak::u64 version();
}
