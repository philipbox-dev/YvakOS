// ЫвакОС - командный интерпретатор терминала (работает поверх RAMFS и консоли).
#pragma once
#include "../types.h"

namespace yvak::shell {
void init();
void onChar(yvak::u32 cp);

void onKey(yvak::u32 cp, yvak::u16 key, yvak::u8 mods);

const char* prompt();
void input(char* out, int cap);
int  inputCaret();
bool inputActive();
bool jobActive();
void cancelJob();
void render();
void feed(const char* s, yvak::u64 n);
void scriptFinished();

bool hasUser();

// Сессии для вкладок терминала: экран (через буфер вывода), строка ввода, папка,
// история и root у каждой свои, учётная запись общая. Переключать можно, только пока
// не идёт команда: поток задания в оболочке один.
// here: новая сессия начинает в той же папке, что и текущая, а не дома.
void* newSession(bool here = false);
// Папка сессии целиком (nullptr - загруженная сейчас).
void  sessionPath(const void* s, char* out, int cap);
void  freeSession(void* s);
void  saveSession(void* s);
void  loadSession(const void* s);
// Имя текущей папки сессии (nullptr - текущая сессия) для заголовка вкладки.
const char* sessionDirName(const void* s);

// Запускает GSP, если он ещё не работает, и включает тёмный выход. Вернёт текст ошибки или
// nullptr. Из любого потока: в терминал ничего не пишет.
const char* enableSecondMonitor();
// Проверить копировщик карты и пустить через него вывод кадра. nullptr - получилось.
const char* enableCopyEngine();

void createProfile(const char* fullname, const char* login, const char* avatar);

const char* userName();
void setFullName(const char* name);
bool renameUser(const char* from, const char* to);
const char* userLogin();
const char* userAvatar();
void setAvatar(const char* av);
const char* userHome();

// Несколько пользователей: каждая папка в /home (на флешке это корень YVAKDATA) -
// свой пользователь. Экран входа даёт выбрать, кем войти.
// Команды оболочки для поиска рабочего стола.
int  commandCount();
bool commandInfo(int i, const char** name, const char** alias, const char** args, const char** desc);

// Строка, пришедшая по сети (desk/sshd.cpp). Оболочка в системе одна, поэтому выполняется,
// когда свободна, в своей папке, без прав root. Вывод уходит в out, на экран не попадает.
enum RemoteState : int { R_IDLE, R_QUEUED, R_RUNNING, R_DONE };
struct Remote {
    char line[1024] = {}, cwd[512] = {};
    void (*out)(void* ctx, const char* s, yvak::u64 n, bool err) = nullptr;
    void* ctx = nullptr;
    volatile int state = R_IDLE;
    volatile bool cancel = false;
    volatile bool ownThread = false;             // идёт не в потоке интерфейса: out может ждать
    int status = 0;
};
void remoteQueue(Remote* r);                     // звать, пока state не станет R_RUNNING
bool remoteNotice();                              // оболочку занял вход по сети: сказать об этом в Терминале
void remoteTick();                               // поток интерфейса

constexpr int USERS_MAX = 8;
constexpr int USER_LOGIN_MAX = 32;
int listUsers(char (*out)[USER_LOGIN_MAX], int max);
bool switchUser(const char* login);
void lockOtherHomes();
}
