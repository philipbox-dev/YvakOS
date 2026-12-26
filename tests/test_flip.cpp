// ЫвакОС - очерёдность переворота кадров, настоящий framebuffer.cpp и придуманная карта.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../kernel/src/framebuffer.hpp"
#include "../kernel/src/limine.h"
#include "../kernel/src/mem/pmm.hpp"
#include "../kernel/src/cpu/pit.hpp"
using namespace yvak;

namespace {
int failures = 0;
u64 clockMs = 1000;
int flips = 0, lastBuffer = -1;
bool cardAnswers = true;

void cardFlip(int, int buffer) { ++flips; lastBuffer = buffer; }
bool cardDone(int) { return cardAnswers; }
const fb::FlipOps OPS = { cardFlip, cardDone };
}
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

namespace yvak::pit { u64 ticks() { return clockMs; } }
namespace yvak::pmm {
u64 allocContiguous(u64 pages) { return (u64)std::aligned_alloc(4096, pages * 4096); }
void* phys2virt(u64 p) { return (void*)p; }
void free(u64) {}
}

static void paint(u32 color) {
    fb::fillRect(0, 0, 8, 8, color);
    fb::presentRect(0, 0, 8, 8);
}

int main() {
    constexpr int W = 64, H = 48;
    static u32 boot[W * H], front[W * H], spare[W * H];
    limine_framebuffer f{};
    f.address = boot; f.width = W; f.height = H; f.pitch = W * 4; f.bpp = 32;
    f.red_mask_size = f.green_mask_size = f.blue_mask_size = 8;
    f.red_mask_shift = 16; f.green_mask_shift = 8;
    limine_framebuffer* list[] = { &f };
    limine_framebuffer_response r{};
    r.framebuffer_count = 1; r.framebuffers = list;
    CHECK(fb::init(&f));
    fb::initOutputs(&r);
    fb::enableDoubleBuffer();
    CHECK(!fb::flipSupported());

    fb::OutputCaps caps;
    caps.spare = reinterpret_cast<volatile u8*>(spare);
    caps.head = 0;
    caps.milliHz = 165000;
    fb::queuePrimaryFrame(reinterpret_cast<volatile u8*>(front), W * 4, W, H, "test", 0, 0, caps);
    CHECK(fb::attachPendingOutput());
    CHECK(fb::output(0)->milliHz == 165000);
    fb::setFlipOps(&OPS);
    CHECK(fb::flipSupported());

    fb::setFlipEnabled(true);
    CHECK(fb::flipEnabled());

    // На экране front, значит пишем в запасной и просим показать его.
    paint(0x111111);
    CHECK(spare[0] == 0x111111 && front[0] != 0x111111);
    fb::frameDone();
    CHECK(flips == 1 && lastBuffer == 1);

    // Пока карта не подтвердила, новый кадр не начинаем.
    cardAnswers = false;
    CHECK(!fb::frameReady());
    cardAnswers = true;
    CHECK(fb::frameReady());

    paint(0x222222);
    CHECK(front[0] == 0x222222 && spare[0] == 0x111111);
    fb::frameDone();
    CHECK(flips == 2 && lastBuffer == 0);

    // Ничего не рисовали: и переворачивать нечего.
    CHECK(fb::frameReady());
    fb::frameDone();
    CHECK(flips == 2);

    // Карта замолчала: через четверть секунды откат, и экран верный при любом исходе.
    paint(0x333333);
    fb::frameDone();
    cardAnswers = false;
    CHECK(!fb::frameReady());
    clockMs += 300;
    CHECK(fb::frameReady());
    CHECK(!fb::flipEnabled());
    paint(0x444444);
    CHECK(front[0] == 0x444444 && spare[0] == 0x444444);
    fb::frameDone();
    CHECK(flips == 3);

    // После отката можно включить снова.
    cardAnswers = true;
    fb::setFlipEnabled(true);
    paint(0x555555);
    fb::frameDone();
    CHECK(flips == 4);

    if (failures) return 1;
    std::puts("тест переворота кадров пройден");
}
