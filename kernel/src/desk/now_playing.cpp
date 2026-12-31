// ЫвакОС - что сейчас играет (см. now_playing.hpp).
#include "now_playing.hpp"
#include "music_cache.hpp"
#include "player.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk {
using namespace yvak::ui;
namespace {
constexpr int ART = 224;                         // вдвое крупнее, чем рисует самый большой виджет
enum { FREE, ASKED, DONE };
struct Job { volatile int state = FREE; fs::Node* node = nullptr; bool known = false, ok = false; musiccache::Entry e; Surface art; };
Job g_job;
NowPlaying g_now;
fs::Node* g_node = nullptr;                      // чей ответ в g_now
int g_playerGen = -1, g_gen = 0;
bool g_asked = false, g_thread = false;

[[noreturn]] void worker() {
    for (;;) {
        Job& j = g_job;
        if (__atomic_load_n(&j.state, __ATOMIC_ACQUIRE) != ASKED) { sched::nap(50); continue; }
        j.known = !fs::gone(j.node) && musiccache::look(j.node, j.e);
        j.ok = !fs::gone(j.node) && trackCover(j.node, j.art, ART);
        __atomic_store_n(&j.state, DONE, __ATOMIC_RELEASE);
    }
}

void name(const char* title, const char* artist) {
    int i = 0;
    for (; title[i] && i < (int)sizeof(g_now.title) - 1; ++i) g_now.title[i] = title[i];
    while (i > 0 && ((u8)title[i] & 0xC0) == 0x80) --i;                  // букву пополам не резать
    g_now.title[i] = 0;
    for (i = 0; artist[i] && i < (int)sizeof(g_now.artist) - 1; ++i) g_now.artist[i] = artist[i];
    g_now.artist[i] = 0;
}

void take() {
    Job& j = g_job;
    if (__atomic_load_n(&j.state, __ATOMIC_ACQUIRE) != DONE) return;
    if (j.node == g_node) {
        if (j.known) name(j.e.title, j.e.artist);
        g_now.art.release();
        if (j.ok) { g_now.art = j.art; j.art = Surface(); }
        ++g_gen;
    }
    j.art.release();
    j.state = FREE;
}
}

const NowPlaying& nowPlaying() {
    take();
    if (player::gen() != g_playerGen) {
        g_playerGen = player::gen();
        fs::Node* cur = player::current();
        if (cur != g_node) {
            g_node = cur; g_asked = !cur;
            g_now.art.release();
            name(cur ? cur->name : "", "");
        }
    }
    if (!g_asked && g_job.state == FREE) {
        if (!g_thread) {
            const int id = sched::create(worker, 256 * 1024);
            if (id < 0) return g_now;
            sched::setName(id, "Обложка плеера");
            sched::setAnyCpu(id);
            g_thread = true;
        }
        g_asked = true;
        g_job.node = g_node;
        __atomic_store_n(&g_job.state, ASKED, __ATOMIC_RELEASE);
    }
    return g_now;
}

int nowPlayingGen() { take(); return g_gen; }
}
