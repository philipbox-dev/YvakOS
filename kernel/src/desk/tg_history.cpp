// ЫвакОС - лента Телеграма на диске. Сохраняются только чаты, которые человек открывал,
// и только то, что он пролистал: остальное без него не нужно и съело бы флешку зря.
// При открытии лента сразу встаёт с диска, а сервер потом обновляет верхнюю страницу.
#include "applist.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../tg/msgstore.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr u32 MAX_FILE = 64u << 20;
constexpr u64 AUTOSAVE_MS = 30000;
u64 g_lastSave = 0;

void historyName(PeerKey p, char* out) {
    static const char HEX[] = "0123456789abcdef";
    out[0] = (char)('0' + p.kind);
    u64 v = (u64)p.id;
    for (int i = 0; i < 16; ++i) out[i + 1] = HEX[(v >> (60 - i * 4)) & 15];
    out[17] = 0;
}

void addStored(const Msg& raw, const char* text, u32 bytes) {
    Msg* m = (Msg*)allocBytes(sizeof(Msg));
    if (!m) return;
    memcpy(m, &raw, sizeof(Msg));
    m->text = nullptr;
    storeSeal(*m);
    if (bytes) {
        m->text = (char*)allocBytes(bytes);
        if (!m->text) { freeBytes(m); return; }
        memcpy(m->text, text, bytes);
    }
    g_tg.view.addStored(m);
}
}

void tgHistorySave() {
    PeerKey p = g_tg.open;
    if (p.kind == P_NONE || !g_tg.view.unsaved()) return;
    // Лента живёт только в потоке интерфейса, а на стеке 600 указателей ни к чему.
    static Msg* list[TG_MAX_BUBBLES];
    int n = g_tg.view.snapshot(list, TG_MAX_BUBBLES);
    if (!n) return;
    u32 size = storeSize(list, n, TGV_LOCAL_ID);
    u8* data = (u8*)allocBytes(size);
    if (!data) return;
    storeWrite(list, n, TGV_LOCAL_ID, data);
    char name[20];
    historyName(p, name);
    // Очередь забирает data себе и пишет на диск в своём темпе.
    if (tgQueueHistory(name, data, size)) g_tg.view.markSaved();
    g_lastSave = wm::nowMs();
}

void tgHistoryAutosave() {
    if (wm::nowMs() - g_lastSave < AUTOSAVE_MS) return;
    tgHistorySave();
}

bool tgHistoryLoad(PeerKey p) {
    char name[20];
    historyName(p, name);
    fs::Node* dir = tgHistoryDir(false);
    fs::Node* f = dir ? fs::find(dir, name) : nullptr;
    if (!f) return false;
    u64 len = fs::sizeOf(f);
    if (!len || len > MAX_FILE) return false;
    u8* data = (u8*)allocBytes(len);
    if (!data) return false;
    int got = 0;
    if (fs::readAt(f, 0, data, len) == (i64)len) got = storeRead(data, (u32)len, p, TGV_LOCAL_ID, addStored);
    freeBytes(data);
    return got > 0;
}
}
