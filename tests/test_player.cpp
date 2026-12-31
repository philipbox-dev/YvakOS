// Проверка очереди плеера: чужой звук не тянет за собой трек из прошлой очереди,
// музыка после голосового возвращается, кнопки листает тот, кто запустил.
#include <cstdio>
#include <cstring>
#include "../kernel/src/desk/player.cpp"
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("провал: %d %s\n", __LINE__, #x); ++bad; } } while (0)
using namespace yvak;

static u32 g_queued = 0; static bool g_paused = false; static u64 g_now = 0;
namespace yvak::audio {
bool streamOpen() { return true; }
u32 streamSpace() { return RATE - g_queued; }
u32 streamQueued() { return g_queued; }
u32 streamWrite(const i16*, u32 n) { if (n > streamSpace()) n = streamSpace(); g_queued += n; return n; }
void streamFlush() { g_queued = 0; }
void streamPause(bool p) { g_paused = p; }
bool streamPaused() { return g_paused; }
}
namespace yvak::pit { u64 ticks() { return g_now; } u32 hz() { return 1000; } }
namespace yvak::fs { bool gone(Node*) { return false; } }
namespace yvak::media {
void Resampler::reset(u32 a, u32 b) { from_ = a; to_ = b; }
int Resampler::process(const i16* in, int n, i16* out, int) { for (int i = 0; i < n * 2; ++i) out[i] = in[i]; return n; }
struct Fake : Decoder {
    u64 at = 0;
    Fake(u64 n) { rate = 48000; channels = 2; totalFrames = n; format = "тест"; }
    int decode(i16*, int max) override { u64 n = totalFrames - at; if (n > (u64)max) n = (u64)max; at += n; return (int)n; }
    bool seek(u64 f) override { at = f; return true; }
};
struct Blank : Source { i64 readAt(u64, void*, u64) override { return 0; } u64 size() override { return 0; } };
Decoder* open(Source*, const char* name) { return new Fake(name[0] == 'v' ? 48000 * 2 : 48000 * 60); }
namespace fsrc { Source* openNode(void*) { return new Blank; } }
}

using namespace yvak::desk;
static void run(int ms) {
    for (int i = 0; i < ms; i += 10) {
        player::pump();
        const u32 played = 480;
        if (!g_paused) g_queued = g_queued > played ? g_queued - played : 0;
        g_now += 10;
    }
}
static int g_stepped = 0;
static void music(int d) { g_stepped += d; }
static void chat(int) {}

int main() {
    static fs::Node a, b, v;
strcpy(a.name, "a.mp3"); strcpy(b.name, "b.mp3"); strcpy(v.name, "v.ogg");
    CHECK(player::play(&a)); player::setStep(music); player::setNext(&b);
    CHECK(player::step(1) && g_stepped == 1);
    run(5000);
    CHECK(player::current() == &a);
    const u64 was = player::posMs();
    CHECK(was > 4000 && was < 6000);

    player::hold();                                          // голосовое поверх музыки
    CHECK(player::play(&v)); player::setStep(chat);
    run(1000);
    CHECK(player::current() == &v);
    run(3000);
    CHECK(!player::active() && player::takeFinished());      // раньше здесь начинал играть b.mp3
    CHECK(player::resume());
    CHECK(player::current() == &a && player::stepper() == music);
    CHECK(player::posMs() + 50 >= was && player::posMs() <= was + 50);
    CHECK(!player::resume());

    player::setNext(&b);                                     // своя очередь по-прежнему без паузы
    run(62000);
    CHECK(player::current() == &b && player::stepper() == music);
    player::pause(true); player::hold();
    CHECK(player::play(&v)); CHECK(!player::resume());       // стояло на паузе - не включаем
    printf(bad ? "очередь плеера: провалов %d\n" : "очередь плеера: ок\n", bad);
    return bad != 0;
}
