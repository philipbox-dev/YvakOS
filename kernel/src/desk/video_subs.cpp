// ЫвакОС - субтитры и запомненное место (см. video_subs.hpp).
#include "video_subs.hpp"
#include "../lib/codepage.hpp"
#include "../lib/string.h"
#include "../media/video_marks.hpp"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"
#include "../ui/text.hpp"

namespace yvak::desk {
using namespace yvak::ui;
namespace {
constexpr const char* STORE_DIR = "Видео";
constexpr const char* STORE_FILE = "места.txt";
constexpr int MAX_LINES = 8;

struct Line { const char* s; int len, w; };

// Реплика по строкам: свои переводы строк и перенос по словам, если не влезает.
int breakLines(const char* s, int n, const Face* f, int width, Line* out, int max) {
    int k = 0;
    for (int from = 0; from < n && k < max;) {
        int end = from, good = -1;
        while (end < n && s[end] != '\n') {
            if (s[end] == ' ') {
                if (textWidth(f, s + from, end - from) > width) break;
                good = end;
            }
            ++end;
        }
        bool over = textWidth(f, s + from, end - from) > width;
        if (over && good > from) end = good;
        out[k++] = { s + from, end - from, textWidth(f, s + from, end - from) };
        from = end + 1;
    }
    return k;
}
}

void SubTrack::clear() {
    freeBytes(text_); freeBytes(cues_);
    text_ = nullptr; cues_ = nullptr;
    n_ = shown_ = 0;
}

bool SubTrack::load(fs::Node* f) {
    clear();
    if (!f || f->isDir || fs::sizeOf(f) > (u64)MAX_FILE) return false;
    int n = 0;
    char* raw = readAll(f, &n);
    if (!raw) return false;
    const u8* bytes = reinterpret_cast<const u8*>(raw);
    codepage::Encoding e = codepage::guess(bytes, n);
    int size = codepage::utf8Size(bytes, n, e);
    char* utf = static_cast<char*>(allocBytes((u64)size + 1));
    text_ = static_cast<char*>(allocBytes((u64)size + 1));
    cues_ = static_cast<media::subs::Cue*>(allocBytes(sizeof(media::subs::Cue) * MAX_CUES));
    if (utf && text_ && cues_) {
        size = codepage::toUtf8(bytes, n, e, utf, size);
        n_ = media::subs::Parser(utf, size, text_, cues_, MAX_CUES).run();
    }
    freeBytes(utf); freeBytes(raw);
    if (!n_) clear();
    return n_ > 0;
}

bool SubTrack::at(u64 ms) {
    int now[MAX_SHOWN] = {};
    int k = n_ ? media::subs::active(cues_, n_, (u32)ms, now, MAX_SHOWN) : 0;
    bool same = k == shown_;
    for (int i = 0; same && i < k; ++i) same = now[i] == which_[i];
    if (same) return false;
    shown_ = k;
    for (int i = 0; i < k; ++i) which_[i] = now[i];
    return true;
}

void SubTrack::paint(Painter& p, Rect video) const {
    const Fonts& F = fonts();
    const Face* f = video.h < 380 ? F.sub : video.h < 640 ? F.title : video.h < 900 ? F.header : F.display;
    int lh = lineHeight(f) + 2, bottom = video.bottom() - video.h / 20 - 6;
    // Снизу вверх: первая реплика стоит ниже остальных.
    for (int i = 0; i < shown_; ++i) {
        const media::subs::Cue& c = cues_[which_[i]];
        Line lines[MAX_LINES];
        int k = breakLines(text_ + c.at, c.len, f, video.w * 9 / 10, lines, MAX_LINES), w = 0;
        for (int j = 0; j < k; ++j) w = imax(w, lines[j].w);
        Rect box(video.x + (video.w - w) / 2 - 14, bottom - k * lh - 10, w + 28, k * lh + 10);
        p.fillRound(box, 8, rgba(0x000000, 170));
        for (int j = 0; j < k; ++j)
            p.text(video.x + (video.w - lines[j].w) / 2, box.y + 5 + j * lh, lines[j].s, f, rgb(0xFFFFFF), lines[j].len);
        bottom = box.y - 6;
    }
}

int findSubs(fs::Node* movie, char (*paths)[300], int max) {
    if (!movie || !movie->parent) return 0;
    MutexGuard g(fs::treeLock());
    int k = 0;
    for (fs::Node* f = movie->parent->firstChild; f && k < max; f = f->nextSibling)
        if (!f->isDir && media::subs::matches(movie->name, f->name)) fs::pathOf(f, paths[k++], sizeof(paths[0]));
    return k;
}

u64 videoMark(const char* path) {
    fs::Node* f = fs::find(appDataDir(STORE_DIR), STORE_FILE);
    int n = 0;
    char* b = f ? readAll(f, &n) : nullptr;
    if (!b) return 0;
    u64 ms = media::marks::find(b, n, path);
    freeBytes(b);
    return ms;
}

void setVideoMark(const char* path, u64 ms) {
    fs::Node* dir = appDataDir(STORE_DIR);
    fs::Node* f = fs::find(dir, STORE_FILE);
    int n = 0;
    char* old = f ? readAll(f, &n) : nullptr;
    // Забывать нечего: лишний раз на флешку не пишем.
    if (ms || (old && media::marks::find(old, n, path))) {
        int cap = n + (int)strlen(path) + 32;
        char* b = static_cast<char*>(allocBytes((u64)cap));
        if (b) writeAll(dir, STORE_FILE, b, media::marks::put(old ? old : "", n, path, ms, b, cap));
        freeBytes(b);
    }
    freeBytes(old);
}
}
