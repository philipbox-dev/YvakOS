// Полный проход клиента на тестовых серверах Telegram: вход с фиктивным номером,
// диалоги, отправка себе, загрузка файла и скачивание его обратно с проверкой
// байтов. Настоящий аккаунт не нужен. Ключи только из окружения:
//   TG_API_ID=... TG_API_HASH=... ./build/tests/tg_e2e [файл сессии]
// Собирается с -DTG_TEST_DC, в make test не входит: нужна сеть.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>
#include "tg/client.hpp"
#include "tg/io.hpp"

using namespace yvak;
using namespace yvak::tg;
namespace yvak::tg { i64 testSelfId(); }

namespace {
constexpr u64 TIMEOUT_MS = 180000;
constexpr u32 FILE_SIZE = 300 * 1024;
constexpr u64 TOKEN = 77;

enum Step { WAIT_LOGIN, WAIT_DIALOGS, WAIT_ECHO, WAIT_UPLOAD, WAIT_HISTORY, WAIT_DOWNLOAD, DONE };
Step g_step = WAIT_LOGIN;
int g_fails = 0;
std::vector<u8> g_payload;
const char* const FILE_NAME = "probe.bin";
const char* const TEXT = "проверка ЫвакОС";

void check(bool ok, const char* what) { printf("%s: %s\n", ok ? "да " : "НЕТ", what); if (!ok) ++g_fails; }

// По описанию код фиктивного номера - цифра ДЦ, повторённая пять раз. Сейчас сервер
// доходит до запроса кода, но 22222 отвергает с PHONE_CODE_INVALID, причину не нашёл.
const char* const CODES[] = { "22222", "11111", "33333", "222222" };
int g_code = 0;
u64 g_retryAt = 0;
void tryNextCode() { if (g_code < 4) sendCode(CODES[g_code++]); }

void onState(int a, const char* phone) {
    printf("состояние %d\n", a);
    if (a == AS_NEED_PHONE) sendPhone(phone);
    else if (a == AS_NEED_CODE) tryNextCode();
    else if (a == AS_NEED_NAME) sendName("Проба", "ЫвакОС");
    else if (a == AS_READY && g_step == WAIT_LOGIN) { g_step = WAIT_DIALOGS; loadDialogs(false); }
}

void onMessage(const Event* e, PeerKey self) {
    const Msg* m = e->msg;
    printf("сообщение %d a=%d чат %lld media=%d '%s' %s\n", m->id, e->a, (long long)m->chat.id, m->media, m->text ? m->text : "", m->fileName);
    if (g_step == WAIT_ECHO && m->text && !strcmp(m->text, TEXT)) {
        check(true, "сообщение вернулось");
        g_step = WAIT_UPLOAD;
        u8* copy = (u8*)io::alloc(FILE_SIZE);
        memcpy(copy, g_payload.data(), FILE_SIZE);
        upload(self, FILE_NAME, "application/octet-stream", copy, FILE_SIZE, false, "файл");
    }
    if (g_step == WAIT_UPLOAD && !strcmp(m->fileName, FILE_NAME)) {
        check(true, "файл загружен");
        check(m->file.size == FILE_SIZE, "размер совпал");
        g_step = WAIT_DOWNLOAD;
        download(TOKEN, m->file);
    }
}

void onFile(const Event* e) {
    if (e->token != TOKEN) return;
    check(e->a && e->size == FILE_SIZE && !memcmp(e->data, g_payload.data(), FILE_SIZE), "скачанный файл совпал по байтам");
    g_step = DONE;
}
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char* id = getenv("TG_API_ID");
    const char* hash = getenv("TG_API_HASH");
    if (!id || !hash) { puts("нужны TG_API_ID и TG_API_HASH"); return 2; }
    FILE* f = fopen("kernel/assets/tl.bin", "rb");
    if (!f) return 2;
    static u8 tl[1 << 20];
    size_t n = fread(tl, 1, sizeof(tl), f);
    fclose(f);
    if (!tlInit(tl, n)) return 1;

    std::vector<u8> session;
    const char* sessionPath = argc > 1 ? argv[1] : nullptr;
    if (FILE* sf = sessionPath ? fopen(sessionPath, "rb") : nullptr) {
        session.resize(1 << 20);
        session.resize(fread(session.data(), 1, session.size(), sf));
        fclose(sf);
    }
    std::random_device rd;
    g_payload.resize(FILE_SIZE);
    for (u8& b : g_payload) b = (u8)rd();
    char phone[16];
    snprintf(phone, sizeof(phone), "999662%04u", rd() % 10000);
    printf("номер %s\n", phone);

    workerInit(session.empty() ? nullptr : session.data(), (u32)session.size());
    if (session.empty()) setKeys(atoi(id), hash);
    u64 stop = io::nowMs() + TIMEOUT_MS;
    PeerKey self;
    while (g_step != DONE && io::nowMs() < stop) {
        workerStep();
        if (g_retryAt && io::nowMs() > g_retryAt) { g_retryAt = 0; tryNextCode(); }
        while (Event* e = nextEvent()) {
            switch (e->type) {
            case EV_STATE: onState(e->a, phone); break;
            case EV_ERROR:
                printf("ошибка: %s (%d)\n", e->text, e->a);
                if (strstr(e->text, "PHONE_CODE_INVALID")) tryNextCode();
                if (strstr(e->text, "FLOOD_WAIT")) { --g_code; g_retryAt = io::nowMs() + 9000; }
                break;
            case EV_DIALOG: printf("диалог '%s' непрочитано %d\n", e->dialog->name, e->dialog->unread); break;
            case EV_DIALOGS_DONE:
                if (g_step == WAIT_DIALOGS) {
                    check(true, "список диалогов пришёл");
                    self = PeerKey{ P_USER, testSelfId() };
                    check(self.id != 0, "свой id известен");
                    g_step = WAIT_ECHO;
                    sendText(self, TEXT, 0);
                }
                break;
            case EV_MESSAGE: onMessage(e, self); break;
            case EV_FILE: onFile(e); break;
            case EV_SAVE:
                if (FILE* sf = sessionPath ? fopen(sessionPath, "wb") : nullptr) { fwrite(e->data, 1, e->size, sf); fclose(sf); }
                break;
            default: break;
            }
            freeEvent(e);
        }
    }
    if (g_step != DONE) { printf("застряли на шаге %d\n", g_step); return 1; }
    puts(g_fails ? "tg e2e: ОШИБКИ" : "tg e2e: OK");
    return g_fails ? 1 : 0;
}
