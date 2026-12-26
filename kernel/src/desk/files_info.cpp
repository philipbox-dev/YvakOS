// ЫвакОС - панель сведений в Файлах (см. files_info.hpp).
#include "files_info.hpp"
#include "files_thumbs.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void row(Painter& p, int x, int& y, int w, const char* key, const char* val) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    p.textIn(Rect(x, y, w, 18), key, F.caption, t.textDim, AL_LEFT | AL_VCENTER);
    y += 18;
    y += p.textWrap(Rect(x, y, w, 60), val, F.small, t.text, 19) + 10;
}
void numText(u64 v, char* out) {
    char t[24]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    int j = 0; while (k) out[j++] = t[--k]; out[j] = 0;
}
}

bool paintFileInfo(Painter& p, Rect r, fs::Node* f) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    p.fill(r, t.sidebar);
    p.fill(Rect(r.x, r.y, 2, r.h), t.ink);
    if (!f) return false;
    Painter::State st = p.save();
    p.clipRect(r);
    int x = r.x + 20, w = r.w - 40, y = r.y + 20;
    bool waiting = false;
    // Превью: миниатюра картинки, иначе большой значок по типу.
    int side = imin(w, 200);
    Rect pv(x + (w - side) / 2, y, side, imin(side, 160));
    const Surface* th = thumbable(f) ? fileThumb(f, side, p.surface().scale) : nullptr;
    if (isImage(f) && !th) waiting = thumbPending();
    if (th) {
        int tw = th->w / imax(1, p.surface().scale), thh = th->h / imax(1, p.surface().scale);
        Rect d(pv.x + (pv.w - tw) / 2, pv.y + (pv.h - thh) / 2, tw, thh);
        p.blitScaledRound(*th, d, RADIUS_S);
        p.strokeRound(d, RADIUS_S, 2, t.ink);
    } else {
        p.iconCentered(fileArt(f), 128, pv);
    }
    y = pv.bottom() + 16;
    y += p.textWrap(Rect(x, y, w, 64), f->name, F.bold, t.text, 22) + 12;
    p.fill(Rect(x, y, w, 1), t.divider);
    y += 12;

    char b[96], c[32];
    row(p, x, y, w, "Тип", fileType(f));
    if (f->isDir) {
        fs::list(f);
        numText((u64)fs::childCount(f), b);
        scat(b, " шт. внутри, ", sizeof(b));
        sizeText(fs::subtreeBytes(f), c);
        scat(b, c, sizeof(b));
    } else sizeText(fs::sizeOf(f), b);
    row(p, x, y, w, "Размер", b);
    dateText(f->mtime, b); row(p, x, y, w, "Изменён", b);
    dateText(f->ctime, b); row(p, x, y, w, "Создан", b);
    char m[11]; fs::modeString(f, m);
    scopy(b, m + 1, sizeof(b));
    scat(b, ", ", sizeof(b));
    scat(b, f->uid == fs::UID_USER ? shell::userLogin() : f->uid == 0 ? "root" : "другой", sizeof(b));
    row(p, x, y, w, "Права и владелец", b);
    char path[256]; fs::pathOf(f->parent ? f->parent : f, path, sizeof(path));
    row(p, x, y, w, "Где лежит", path);
    p.restore(st);
    return waiting;
}
}
