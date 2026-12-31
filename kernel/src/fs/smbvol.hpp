// ЫвакОС - сетевые папки (SMB) как том в /media. Протокол в net/smb.hpp, поиск в net/smb_find.hpp.
//
// Соединение держит поток "Сетевые папки": он же восстанавливает его после обрыва. Сами
// обращения к файлам никогда не подключаются заново: пока связи нет, они сразу дают отказ, и
// стол не ждёт пропавший сервер.
#pragma once
#include "../types.h"

namespace yvak::smbvol {
struct Place {
    char host[96], share[96], user[96], domain[64], pass[128];
    yvak::u16 port;
};
struct Share { char name[96], note[96]; };
struct Computer { char name[64], host[96]; };
struct Row { char name[64], host[96], share[96]; bool alive; const char* why; };

constexpr int MAX_VOLUMES = 8;

// Все эти вызовы ждут сеть, из потока интерфейса их не звать. why - причина отказа.
int  shares(const Place& p, Share* out, int cap, const char*& why);        // -1 - отказ
bool attach(const Place& p, char* mountName, int cap, const char*& why);
int  discover(Computer* out, int cap, int ms);

int  rows(Row* out, int cap);          // что подключено сейчас
bool attached(const Place& p);
void detachAll();                      // выход пользователя
}
