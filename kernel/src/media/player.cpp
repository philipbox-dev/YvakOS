// ЫвакОС - выбор проигрывателя по имени файла (см. player.hpp).
#include "player.hpp"
#include "mpeg.hpp"
#include "mp4.hpp"

namespace yvak::media {

bool isVideoName(const char* name) { return mpeg::isName(name) || mp4::isName(name); }

namespace { bool g_quiet = false; }
bool quietOpen() { return g_quiet; }

Player* openVideoFrames(Source* src, const char* name) {
    if (!src) return nullptr;
    g_quiet = true;
    Player* p = nullptr;
    if (mp4::isName(name)) p = mp4::open(src);
    else if (mpeg::isName(name)) p = mpeg::Movie::open(src);
    else delete src;
    g_quiet = false;
    if (p) p->pause(true);
    return p;
}

Player* openVideo(Source* src, const char* name) {
    if (!src) return nullptr;
    if (mp4::isName(name)) return threaded(mp4::open(src));
    if (mpeg::isName(name)) return threaded(mpeg::Movie::open(src));
    delete src;
    return nullptr;
}
}
