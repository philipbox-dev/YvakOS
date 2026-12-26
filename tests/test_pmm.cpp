// ЫвакОС - распределитель физической памяти против простой модели: случайные выдачи и
// возвраты, ни одна страница не выдана дважды, большие куски лежат подряд.
#define YVAK_HOST_TEST
#include "../kernel/src/limine.h"
#include "../kernel/src/mem/pmm.cpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace yvak;
#define CHECK(x) do { if (!(x)) { printf("test_pmm: строка %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    constexpr u64 FRAMES = 64 * 130 + 17;
    static u8 ram[FRAMES * 4096 / 64];      // хватает на саму карту, страницы не трогаем
    limine_memmap_entry a{ 4096 * 2, 4096 * 700, LIMINE_MEMMAP_USABLE }, hole{ 4096 * 702, 4096 * 90, LIMINE_MEMMAP_RESERVED },
        b{ 4096 * 792, 4096 * (FRAMES - 792), LIMINE_MEMMAP_USABLE };
    limine_memmap_entry* list[] = { &a, &hole, &b };
    limine_memmap_response mm{};
    mm.entry_count = 3; mm.entries = list;
    pmm::init(reinterpret_cast<u64>(ram), &mm);

    std::vector<bool> used(FRAMES, true);
    for (u64 i = 2; i < FRAMES; ++i) if (i < 702 || i >= 792) used[i] = false;
    used[2] = true;                          // тут карта
    auto left = [&] { u64 n = 0; for (bool u : used) n += !u; return n; };
    CHECK(pmm::freeBytes() == left() * 4096);

    struct Run { u64 start, n; };
    std::vector<Run> held;
    auto take = [&](u64 phys, u64 n) {
        for (u64 k = 0; k < n; ++k) { u64 f = phys / 4096 + k; if (f >= FRAMES || used[f]) return false; used[f] = true; }
        held.push_back({ phys, n });
        return true;
    };
    auto fits = [&](u64 n, u64 last) {
        u64 run = 0;
        for (u64 i = 0; i < last; ++i) { run = used[i] ? 0 : run + 1; if (run >= n) return true; }
        return false;
    };
    srand(7);
    for (int step = 0; step < 200000; ++step) {
        int what = rand() % 10;
        if (what < 3) {
            u64 p = pmm::alloc();
            CHECK(p ? take(p, 1) : left() == 0);
        } else if (what == 3) {
            u64 out[40]; int want = 1 + rand() % 40;
            int got = pmm::allocMany(out, want);
            CHECK(got == want || left() == (u64)got);
            for (int i = 0; i < got; ++i) CHECK(take(out[i], 1));
        } else if (what < 6) {
            u64 n = 1 + (u64)(rand() % 200), last = rand() % 2 ? FRAMES : 1 + (u64)rand() % FRAMES;
            u64 p = last == FRAMES ? pmm::allocContiguous(n) : pmm::allocContiguousBelow(n, last * 4096);
            CHECK((p != 0) == fits(n, last));
            if (p) { CHECK(p / 4096 + n <= last); CHECK(take(p, n)); }
        } else if (!held.empty()) {
            size_t i = (size_t)rand() % held.size();
            Run r = held[i];
            held[i] = held.back(); held.pop_back();
            for (u64 k = 0; k < r.n; ++k) used[r.start / 4096 + k] = false;
            if (rand() % 2) pmm::freeContiguous(r.start, r.n);
            else { std::vector<u64> v; for (u64 k = 0; k < r.n; ++k) v.push_back(r.start + k * 4096); pmm::freeMany(v.data(), (int)v.size()); }
        }
        if (step % 500 == 0) CHECK(pmm::freeBytes() == left() * 4096);
    }
    printf("test_pmm: ok\n");
}
