// Содержимое сейфа: туда и обратно, обрезанное, чужие имена.
#include "../kernel/src/lib/bundle.hpp"
#include <cstdio>
#include <cstring>
#include <vector>
using namespace yvak;
using namespace yvak::bundle;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("test_bundle: строка %d: %s\n", __LINE__, #x); ++bad; } } while (0)

static u64 fill(Writer& w) {
    w.put(IS_DIR, "Документы", 0755, 100, 0);
    if (u8* p = w.put(IS_FILE, "Документы/паспорт.txt", 0600, 200, 5)) memcpy(p, "12345", 5);
    w.put(IS_FILE, "пусто", 0644, 300, 0);
    w.end();
    return w.at;
}
static Step walk(const u8* d, u64 n) {
    Reader r(d, n);
    Entry e;
    Step s;
    while ((s = r.next(e)) == ITEM) {}
    return s;
}
int main() {
    Writer count(nullptr, 0);
    u64 n = fill(count);
    std::vector<u8> b(n);
    Writer w(b.data(), n);
    CHECK(fill(w) == n && !w.full);
    std::vector<u8> small(n - 1);
    Writer s(small.data(), n - 1);
    fill(s);
    CHECK(s.full);

    Reader r(b.data(), n);
    Entry e;
    CHECK(r.next(e) == ITEM && e.kind == IS_DIR && !strcmp(e.path, "Документы") && e.mode == 0755);
    CHECK(r.next(e) == ITEM && e.kind == IS_FILE && e.size == 5 && !memcmp(e.data, "12345", 5) && e.mtime == 200);
    CHECK(r.next(e) == ITEM && e.size == 0);
    CHECK(r.next(e) == DONE);
    // Обрезанный где угодно файл не читается за своим концом и не считается целым.
    for (u64 k = 0; k < n; ++k) { std::vector<u8> c(b.begin(), b.begin() + (long)k); CHECK(walk(c.data(), k) == BROKEN); }

    const char* evil[] = { "..", "a/../b", "/etc/x", "a//b", "a/", ".", "a/.", "a\nb" };
    for (const char* p : evil) {
        std::vector<u8> c(256);
        Writer x(c.data(), c.size());
        x.put(IS_FILE, p, 0644, 0, 0); x.end();
        CHECK(walk(c.data(), x.at) == BROKEN);
    }
    CHECK(goodPath("...", 3) && goodPath("a/..b", 5));
    u64 huge = ~0ull - 4;                                 // длина, с которой сумма переполнится
    std::vector<u8> c(b);
    memcpy(c.data() + MAGIC + HEAD + strlen("Документы") + 9, &huge, 8);
    CHECK(walk(c.data(), n) == BROKEN);
    if (!bad) printf("test_bundle: ok\n");
    return bad != 0;
}
