// ЫвакОС - пасхалки: картинка с подписью в маленьком окне. Картинки едут в пакете
// документации (/usr/share/yvakos/.pashalki), поэтому в ядре их нет и в сборке без
// документации (LITE=1) пасхалки просто молчат.
#include "applist.hpp"
#include "../fs/ramfs.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
namespace {
bool readPicture(fs::Node* n, Surface& out) {
    if (n->data) return decodeImage((const u8*)n->data, n->size, out);
    u64 len = fs::sizeOf(n);
    if (!len || len > (8ull << 20)) return false;
    u8* buf = static_cast<u8*>(allocBytes(len));
    if (!buf) return false;
    bool ok = fs::readAt(n, 0, buf, len) == (i64)len && decodeImage(buf, len, out);
    freeBytes(buf);
    return ok;
}

struct Egg { const char* id; const char* file; const char* title; const char* caption; };
const Egg EGGS[] = {
    { "dumay",    "/usr/share/yvakos/.pashalki/dumay.png",    "Думай лучше", "Думай лучше" },
    { "kotletka", "/usr/share/yvakos/.pashalki/kotletka.png", "Котлетка",    "Котлетка. Без неё ядро не собиралось бы" },
    { "tux",      "/usr/share/yvakos/.pashalki/tux.png",      "Тукс",        "Сосед по слою Linux передаёт привет" },
};

class EggWin : public Window {
public:
    EggWin(const Egg& e) : Window(e.title, 480, 520, WF_NORMAL), egg_(e) {
        setIcon("star");
        fs::Node* n = fs::lookup(e.file, nullptr);
        ok_ = n && readPicture(n, pic_);
    }
    ~EggWin() override { pic_.release(); }
    void paint(Painter& p) override {
        const Theme& t = theme();
        int W = clientW(), H = clientH();
        Rect area(20, 16, W - 40, H - 90);
        if (ok_ && pic_.w > 0 && pic_.h > 0) {
            // Вписываю с сохранением пропорций.
            int dw = area.w, dh = area.w * pic_.h / pic_.w;
            if (dh > area.h) { dh = area.h; dw = area.h * pic_.w / pic_.h; }
            p.blitScaled(pic_, Rect(area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh));
        } else {
            p.textIn(area, "Картинка куда-то делась", fonts().sub, t.textDim, AL_CENTER | AL_VCENTER);
        }
        p.textIn(Rect(16, H - 70, W - 32, 56), egg_.caption, font(19, BOLD), t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    }
private:
    const Egg& egg_;
    Surface pic_;
    bool ok_ = false;
};
}

bool pashalka(const char* id) {
    for (const Egg& e : EGGS) {
        const char* a = e.id; const char* b = id;
        while (*a && *a == *b) { ++a; ++b; }
        if (*a || *b) continue;
        EggWin* w = new EggWin(e);
        w->centerOn(nullptr);
        wm::add(w, true);
        return true;
    }
    return false;
}
}
