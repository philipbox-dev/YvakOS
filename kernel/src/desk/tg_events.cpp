// ЫвакОС - Телеграм без окна. События клиента разбираются здесь: чаты и уведомления
// работают и при закрытом окне, а поток сети вообще о нём не знает.
#include "../fs/writeback.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "tg_app.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace tg;
constexpr u64 SPIN_REPAINT_MS = 40, BAR_REPAINT_MS = 500;
constexpr int EVENTS_PER_TICK = 64, RELOAD_SECONDS = 30, STALE_NOTIFY = 120, MAX_SEEK_PAGES = 30;
const char* const SESSION_DIR = ".telegram";
const char* const SESSION_FILE = "session";
const char* const UPDATES_FILE = "updates";

// Когда последний раз искали файл сессии. Искать один раз мало: на Доске и Табло вход
// без экрана, домашняя папка с флешки бывает готова позже первого такта, и клиент без
// открытого окна так и не поднимался - уведомления не приходили до запуска Ывакграма.
u64 g_sessionCheckedAt = 0;
bool g_sessionChecked = false;
constexpr u64 SESSION_RECHECK_MS = 10000;
constexpr int MISSED_SHOWN = 3;
i64 g_notifiedGroup = 0;
bool g_trayQuit = false;
int g_missedShown = 0, g_missedMore = 0;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

fs::Node* sessionDir(bool create) {
    fs::Node* h = homeDir();
    if (!h) return nullptr;
    fs::Node* d = fs::find(h, SESSION_DIR);
    if (!d && create) d = fs::mkdir(h, SESSION_DIR);
    return d;
}

// Откуда догонять пропущенное. В файле сессии этому места нет: его размер проверяется при
// чтении, и новое поле стоило бы человеку входа в аккаунт.
struct UpdatesFile { int pts, qts, date; };

// Номер обновления меняется с каждым сообщением, а запись идёт на флешку прямо из
// потока интерфейса: в живом чате это был фриз на каждую строчку. Потерять при
// сбое можно не больше интервала, догон просто спросит чуть больше.
constexpr u64 UPDATES_SAVE_MS = 20000;
UpdatesFile g_pendingUpdates;
bool g_updatesDirty = false;
u64 g_updatesSaved = 0;

void flushUpdates(bool now) {
    if (!g_updatesDirty) return;
    u64 t = wm::nowMs();
    if (!now && t - g_updatesSaved < UPDATES_SAVE_MS) return;
    fs::Node* dir = sessionDir(true);
    if (!dir) return;
    g_updatesSaved = t;
    g_updatesDirty = false;
    fs::writeLater(fs::createFile(dir, UPDATES_FILE), (const char*)&g_pendingUpdates, sizeof(g_pendingUpdates));
}

void saveUpdates(const Event* e) {
    g_pendingUpdates = UpdatesFile{ e->a, e->b, (int)e->token };
    g_updatesDirty = true;
}

void loadUpdates() {
    fs::Node* d = sessionDir(false);
    fs::Node* f = d ? fs::find(d, UPDATES_FILE) : nullptr;
    if (!f || !fs::load(f) || !f->data || f->size != sizeof(UpdatesFile)) return;
    const UpdatesFile* u = (const UpdatesFile*)f->data;
    setResumeState(u->pts, u->qts, u->date);
}

void saveBlob(const u8* d, u32 n) {
    fs::Node* dir = sessionDir(true);
    if (dir) writeAll(dir, SESSION_FILE, (const char*)d, (int)n);
}

// Закреплённые выше и в порядке сервера, дальше по дате. Вверх или вниз на место,
// список почти отсортирован: сообщение поднимает чат, удаление опускает.
bool above(const TgDialog& a, const TgDialog& b) {
    if (a.d.pinned != b.d.pinned) return a.d.pinned;
    if (a.d.pinned) return a.d.order < b.d.order;
    return a.d.date > b.d.date;
}

void settle(int i) {
    TgDialog t;
    while (i > 0 && above(g_tg.list[i], g_tg.list[i - 1])) {
        t = g_tg.list[i]; g_tg.list[i] = g_tg.list[i - 1]; g_tg.list[i - 1] = t;
        --i;
    }
    while (i + 1 < g_tg.n && above(g_tg.list[i + 1], g_tg.list[i])) {
        t = g_tg.list[i]; g_tg.list[i] = g_tg.list[i + 1]; g_tg.list[i + 1] = t;
        ++i;
    }
    g_tg.listDirty = true;
}

void onDialog(DialogInfo* d) {
    if (!g_tg.list) {
        g_tg.list = (TgDialog*)allocBytes(sizeof(TgDialog) * TG_MAX_DIALOGS);
        if (!g_tg.list) return;
    }
    TgDialog* cur = tgFind(d->peer);
    if (!cur) {
        if (g_tg.n >= TG_MAX_DIALOGS) return;
        cur = &g_tg.list[g_tg.n++];
    } else if (d->muteUntil == MUTE_UNSET) {
        d->muteUntil = cur->d.muteUntil;     // повторная страница не знает о свежей настройке
    }
    cur->d = *d;
    settle((int)(cur - g_tg.list));
}

// Перечитать список значит пройти все страницы заново. Пока первый проход идёт,
// живая группа, которой ещё нет в списке, перезапускала бы его с каждым сообщением.
void reloadList() {
    if (!g_tg.dialogsLoaded || tgNow() - g_tg.reloadAt < RELOAD_SECONDS) return;
    g_tg.reloadAt = tgNow();
    loadDialogs(false);
}

void setPreview(DialogInfo& d, const Msg& m) {
    msgPreview(m, d.preview, PREVIEW_LEN);
    d.previewMedia = !(m.text && m.text[0]) && m.media != M_NONE;
    d.previewFrom[0] = 0;
    if (d.group) scopy(d.previewFrom, m.out ? "Вы" : m.fromName, NAME_LEN);
}

// Отключённый чат молчит, если только в нём не упомянули лично: так же решают
// официальные клиенты, иначе упоминания в шумных группах теряются.
bool wantsNotify(const DialogInfo& d, const Msg& m) {
    if (m.out || m.service || g_trayQuit) return false;
    if (tgMuted(d) && !m.mentioned) return false;
    if (sessionActive()) return false;
    // Альбом приходит десятком сообщений подряд, а человеку хватит одного сигнала.
    if (m.groupId && m.groupId == g_notifiedGroup) return false;
    g_notifiedGroup = m.groupId;
    return true;
}

void showNotify(const DialogInfo& d) {
    int scope = d.channel ? NS_BROADCASTS : d.group ? NS_CHATS : NS_USERS;
    char text[PREVIEW_LEN + NAME_LEN + 4];
    if (!g_tg.scopePreview[scope]) {
        scopy(text, "Новое сообщение", sizeof(text));
    } else if (d.previewFrom[0]) {
        scopy(text, d.previewFrom, NAME_LEN);
        int n = (int)strlen(text);
        text[n++] = ':';
        text[n++] = ' ';
        scopy(text + n, d.preview, (int)sizeof(text) - n);
    } else {
        scopy(text, d.preview, sizeof(text));
    }
    if (!cfgInt("tg.popup", 1)) return;
    if (cfgInt("tg.sound", 1)) notify(d.name, text, "app-telegram");
    else notifyQuiet(d.name, text, "app-telegram");
}

void maybeNotify(const DialogInfo& d, const Msg& m, bool opened) {
    if (opened && telegramFocused() && !cfgInt("tg.notifyOpen", 0)) return;
    // Хвост истории после долгого простоя приходит теми же обновлениями.
    if (tgNow() - m.date > STALE_NOTIFY) return;
    if (wantsNotify(d, m)) showNotify(d);
}

// После простоя сообщений может быть тысяча: первые показываю как обычно, остальные итогом.
void notifyMissed(const TgDialog& t, const Msg& m) {
    if (!wantsNotify(t.d, m)) return;
    if (g_missedShown >= MISSED_SHOWN) { ++g_missedMore; return; }
    ++g_missedShown;
    DialogInfo d = t.d;
    setPreview(d, m);
    showNotify(d);
}

void missedDone() {
    if (g_missedMore) {
        char text[64];
        tgPlural(g_missedMore, "сообщение", "сообщения", "сообщений", text, sizeof(text));
        char line[80];
        scopy(line, "И ещё ", sizeof(line));
        scopy(line + strlen(line), text, 64);
        notifyQuiet("Ывакграм", line, "app-telegram");
    }
    g_missedShown = g_missedMore = 0;
}

void onMessage(Msg* m, int kind) {
    TgDialog* d = tgFind(m->chat);
    bool opened = m->chat == g_tg.open && tgWindow();
    if (kind == MK_MISSED) {
        if (d) notifyMissed(*d, *m);
        else reloadList();
        kind = MK_NEW;
    } else if (kind == MK_NEW && d) {
        // Дыра в номерах и догон могут принести уже показанное: второй раз не считаем.
        if (m->id > d->d.topId) {
            setPreview(d->d, *m);
            d->d.date = m->date;
            d->d.out = m->out;
            d->d.topId = m->id;
            if (!m->out) {
                if (opened && telegramFocused()) markRead(m->chat, m->id);
                else ++d->d.unread;
            }
            settle((int)(d - g_tg.list));
            d = tgFind(m->chat);
            maybeNotify(d->d, *m, opened);
        }
    } else if (kind == MK_NEW) {
        reloadList();
    } else if (kind == MK_EDIT && d && d->d.topId == m->id) {
        setPreview(d->d, *m);
        g_tg.listDirty = true;
    }
    if (m->chat == g_tg.open) {
        // Владение сообщением переходит ленте, она сама освободит.
        g_tg.view.add(m, kind);
    } else {
        if (m->text) freeBytes(m->text);
        freeBytes(m);
    }
}

// Коды сервера человеку ни о чём не говорят, а поле с уже набранным номером
// стирать из-за ошибки нельзя.
void humanError(const char* code, char* out, int cap) {
    struct Map { const char* code; const char* text; };
    static const Map M[] = {
        { "PHONE_NUMBER_INVALID", "Неверный номер телефона." },
        { "PHONE_NUMBER_BANNED", "Этот номер заблокирован в Телеграме." },
        { "PHONE_CODE_INVALID", "Неверный код." },
        { "PHONE_CODE_EXPIRED", "Код устарел, запросите новый." },
        { "PASSWORD_HASH_INVALID", "Неверный пароль." },
        { "API_ID_INVALID", "Telegram не принял api_id и api_hash." },
        { "API_ID_PUBLISHED_FLOOD", "Эти ключи опубликованы и заблокированы." },
        { "CHAT_WRITE_FORBIDDEN", "Писать в этот чат нельзя." },
        { "USER_BANNED_IN_CHANNEL", "Вам запрещено писать здесь." },
        { "MESSAGE_TOO_LONG", "Сообщение слишком длинное." },
        { "USERNAME_NOT_OCCUPIED", "Такого имени в Телеграме нет." },
        { "USERNAME_INVALID", "Такого имени в Телеграме нет." },
        { "INVITE_HASH_EXPIRED", "Приглашение больше не действует." },
        { "INVITE_HASH_INVALID", "Приглашение больше не действует." },
        { "INVITE_REQUEST_SENT", "Заявка отправлена, ждите решения администратора." },
        { "USER_ALREADY_PARTICIPANT", "Вы уже в этом чате." },
        { "CHANNELS_TOO_MUCH", "Слишком много групп и каналов, из какой-нибудь надо выйти." },
        { "MESSAGE_NOT_MODIFIED", "В сообщении ничего не изменилось." },
    };
    for (const Map& m : M) if (!strcmp(code, m.code)) { scopy(out, m.text, cap); return; }
    if (!strncmp(code, "FLOOD_WAIT_", 11)) {
        scopy(out, "Слишком часто, Телеграм просит подождать, секунд: ", cap);
        int n = (int)strlen(out);
        scopy(out + n, code + 11, cap - n);
        return;
    }
    scopy(out, code, cap);
}

void onDeleted(Event* e) {
    const int* ids = (const int*)e->data;
    int n = (int)e->size;
    // Для личек и обычных групп сервер не говорит, откуда удалили: идентификаторы
    // там сквозные на весь аккаунт. Для каналов они свои, путать нельзя.
    bool openIsChannel = g_tg.open.kind == P_CHANNEL;
    if (e->peer.kind == P_NONE ? !openIsChannel : e->peer == g_tg.open) g_tg.view.removeIds(ids, n);
    for (int i = 0; i < g_tg.n; ++i) {
        const DialogInfo& d = g_tg.list[i].d;
        if (e->peer.kind == P_NONE ? d.peer.kind == P_CHANNEL : !(d.peer == e->peer)) continue;
        for (int k = 0; k < n; ++k) if (ids[k] == d.topId) { reloadList(); return; }
    }
}

void onNotify(Event* e) {
    if (e->a == NS_PEER) {
        if (TgDialog* d = tgFind(e->peer)) d->d.muteUntil = e->b;
    } else if (e->a >= NS_USERS && e->a <= NS_BROADCASTS) {
        g_tg.scopeMute[e->a] = e->b;
        g_tg.scopePreview[e->a] = e->token != 0;
        tgSettingsChanged();
    }
    g_tg.listDirty = true;
}

void onFolders(Event* e) {
    // Память события принадлежит потоку сети, держу свою копию.
    if (!g_tg.folders) g_tg.folders = (FolderSet*)allocBytes(sizeof(FolderSet));
    if (g_tg.folders && e->data) memcpy(g_tg.folders, e->data, sizeof(FolderSet));
    g_tg.listDirty = true;
    telegramStateChanged();
}

void onHistoryDone(Event* e) {
    if (!(e->peer == g_tg.open)) return;
    g_tg.historyBusy = false;
    if (g_tg.refreshing) {
        g_tg.refreshing = false;
        g_tg.oldest = g_tg.view.finishRefresh(e->a, e->b);
    } else if (e->a) {
        g_tg.oldest = e->a;
    }
    if (e->b == 0) g_tg.historyEnd = true;
    g_tg.view.requestReplies();
    if (!g_tg.seekId) return;
    if (g_tg.view.scrollToId(g_tg.seekId)) { g_tg.seekId = 0; return; }
    if (g_tg.historyEnd || ++g_tg.seekPages > MAX_SEEK_PAGES) { g_tg.seekId = 0; return; }
    g_tg.historyBusy = true;
    loadHistory(g_tg.open, g_tg.oldest);
}

void handle(Event* e) {
    if (tgProfileEvent(e)) return;
    switch (e->type) {
        case EV_STATE:
            g_tg.auth = e->a;
            g_tg.status[0] = 0;
            if (e->a == AS_NEED_PHONE) tgCacheWipe();
            if (e->a != AS_READY && e->a != AS_CONNECTING) {
                g_tg.n = 0;
                g_tg.open = {};
                g_tg.view.reset({});
                g_tg.listDirty = true;
            }
            telegramStateChanged();
            break;
        case EV_ERROR:
            humanError(e->text, g_tg.status, sizeof(g_tg.status));
            if (g_tg.auth == AS_READY) notify("Ывакграм", g_tg.status, "app-telegram", N_WARN);
            repaintTelegram();
            break;
        case EV_DIALOG: onDialog(e->dialog); break;
        case EV_DIALOGS_DONE: if (e->text[0]) g_tg.dialogsLoaded = true; break;
        case EV_MESSAGE:
            onMessage(e->msg, e->a);
            e->msg = nullptr;
            break;
        case EV_HISTORY_DONE: onHistoryDone(e); break;
        case EV_OPEN_PEER: if (e->dialog) tgOpenLinked(*e->dialog, e->a); break;
        case EV_INVITE: if (e->data) tgAskInvite(e->text, e->a, e->b != 0, (const char*)e->data); break;
        case EV_READ:
            if (TgDialog* d = tgFind(e->peer)) { d->d.unread = e->b; g_tg.listDirty = true; }
            break;
        case EV_READ_OUT:
            if (TgDialog* d = tgFind(e->peer)) d->d.readOutbox = imax(d->d.readOutbox, e->a);
            break;
        case EV_DELETED: onDeleted(e); break;
        case EV_REACTIONS:
            if (e->msg && e->msg->chat == g_tg.open) g_tg.view.applyReactions(*e->msg);
            break;
        case EV_FOLDERS: onFolders(e); break;
        case EV_NOTIFY: onNotify(e); break;
        case EV_STATUS:
            if (TgDialog* d = tgFind(e->peer)) { d->d.status = (u8)e->a; d->d.statusDate = e->b; }
            break;
        case EV_PINNED:
            if (e->peer == g_tg.open) {
                g_tg.pinId = e->a;
                scopy(g_tg.pinText, e->text, sizeof(g_tg.pinText));
                telegramStateChanged();
            }
            break;
        case EV_PIN_CHANGED:
            if (e->peer == g_tg.open) loadPinned(e->peer);
            break;
        case EV_READ_DATE: tgMenuReadDate(e->token, e->a); break;
        case EV_PROFILE:
            if (e->data) { g_tg.profile = *(const Profile*)e->data; g_tg.haveProfile = true; }
            break;
        case EV_SENT: g_tg.view.confirmSent(e->peer, e->a, e->b); break;
        case EV_SAVE: saveBlob(e->data, e->size); break;
        case EV_UPDATES_STATE: saveUpdates(e); break;
        case EV_CATCHUP_DONE: missedDone(); break;
        case EV_FILE:
            if (tgPlayerFile(e->token, e->data, e->size, e->a)) { e->data = nullptr; break; }
            if (tgProfileFile(e->token, e->data, e->size, e->a)) { e->data = nullptr; break; }
            if (!tgAvatarDone(e) && !tgPhotoFile(e->token, e->data, e->size, e->a) && !g_tg.view.fileDone(e->token, e->data, e->size, e->a)) break;
            e->data = nullptr;
            break;
        case EV_UPLOAD:
            if (e->size == UP_RUNNING) { tgUploadProgress(e->token, e->a, e->b); break; }
            tgUploadGone(e->token);
            if (e->size == UP_FAILED) {
                char why[160];
                humanError(e->text, why, sizeof(why));
                notify("Ывакграм", why, "app-telegram", N_WARN);
            }
            break;
        case EV_PROGRESS: g_tg.view.progress(e->token, e->a, e->b); tgPhotoProgress(e->token, e->a, e->b); break;
        default: break;
    }
}

}

static void startClient() {
    g_tg.started = true;
    g_tg.view.reset({});
    loadUpdates();
    fs::Node* d = sessionDir(false);
    fs::Node* f = d ? fs::find(d, SESSION_FILE) : nullptr;
    if (f && fs::load(f) && f->data) start((const u8*)f->data, (u32)f->size);
    else start(nullptr, 0);
}

// "Закрыть" в меню значка: поток клиента не останавливаем, у него нет обратного
// пути к чистому состоянию, просто система перестаёт показывать Телеграм до запуска.
static bool g_trayShown = false;
void tgSetQuit(bool q) { g_trayQuit = q; }
bool telegramRunning() { return g_tg.started; }
bool telegramInTray() { return g_tg.started && !g_trayQuit; }
int telegramUnread() {
    int n = 0;
    for (int i = 0; i < g_tg.n; ++i) if (!tgMuted(g_tg.list[i].d) && g_tg.list[i].d.folder == 0) n += g_tg.list[i].d.unread;
    return n;
}
void telegramQuit() {
    g_trayQuit = true;
    if (tgWindow()) tgWindow()->close();
    flushUpdates(true);
    player::stop();
}

void telegramTick() {
    if (telegramInTray() != g_trayShown) { g_trayShown = !g_trayShown; taskbarChanged(); }
    static u64 lastAudio = 0;
    u64 nowAudio = wm::nowMs();
    if (nowAudio - lastAudio >= 250) { lastAudio = nowAudio; if (g_tg.view.audioTick()) tgRepaint(); }
    tgMediaPump();
    tgPlayerTick();
    if (tgVoiceActive()) {
        tgVoicePump();
        static u64 lastVoice = 0;
        if (nowAudio - lastVoice >= 200) { lastVoice = nowAudio; repaintTelegram(); }
        if (!tgVoiceActive()) telegramStateChanged();   // упёрлись в предел и отправили сами
    }
    static u64 lastSpin = 0;
    static bool barShown = false;
    if (barShown != tgPlayerVisible()) { barShown = !barShown; telegramStateChanged(); }
    bool spinning = g_tg.view.downloading() || tgUploadsBusy();
    if ((spinning && nowAudio - lastSpin >= SPIN_REPAINT_MS) || (barShown && nowAudio - lastSpin >= BAR_REPAINT_MS)) {
        lastSpin = nowAudio;
        repaintTelegram();
    }
    flushUpdates(false);
    // Уведомления должны приходить и без открытого окна: если вход уже был, клиент
    // поднимается сам, как только открылся рабочий стол.
    if (!g_tg.started) {
        if (sessionActive()) return;
        u64 now = wm::nowMs();
        if (g_sessionChecked && now - g_sessionCheckedAt < SESSION_RECHECK_MS) return;
        g_sessionChecked = true;
        g_sessionCheckedAt = now;
        fs::Node* d = sessionDir(false);
        if (d && fs::find(d, SESSION_FILE)) startClient();
        return;
    }
    bool any = false;
    for (int i = 0; i < EVENTS_PER_TICK; ++i) {
        Event* e = nextEvent();
        if (!e) break;
        handle(e);
        freeEvent(e);
        any = true;
    }
    if (any || g_tg.view.takeDirty()) repaintTelegram();
}

void tgEnsureClient() { if (!g_tg.started) startClient(); }
}
