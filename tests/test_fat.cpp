// Тест записи FAT и exFAT: test_fat образ.img масштаб. Потом проверить образ fsck.
#include "../kernel/src/fs/vol.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern int g_fd;
extern long g_writes;
using namespace yvak;

static vol::Volume* v;

struct Find { const char* name; vol::Entry e; bool ok; };
static bool cb(void* c, const vol::Entry& e) {
    Find* f = (Find*)c;
    if (!strcmp(e.name, f->name)) { f->e = e; f->ok = true; return false; }
    return true;
}
static bool find(const vol::Dir& d, const char* name, vol::Entry& out) {
    Find f{ name, {}, false };
    v->list(d.loc, d.size, cb, &f);
    out = f.e;
    return f.ok;
}
static int cnt;
static bool countCb(void*, const vol::Entry&) { ++cnt; return true; }

static bool mkdirIn(vol::Dir& parent, const char* name, vol::Dir& out, u32* slotOut = nullptr) {
    u64 loc, size; u32 slot;
    if (!v->create(parent, name, true, loc, size, slot)) return false;
    out = vol::Dir{};
    out.loc = loc; out.size = size; out.root = false;
    out.parentLoc = parent.loc; out.parentSize = parent.size; out.slot = slot;
    if (slotOut) *slotOut = slot;
    return true;
}
static void refreshChild(vol::Dir& parent, vol::Dir& child) { child.parentLoc = parent.loc; child.parentSize = parent.size; }
static bool putFile(vol::Dir& d, const char* name, const void* data, u64 len, u32* slotOut = nullptr) {
    u64 loc, size; u32 slot;
    if (!v->create(d, name, false, loc, size, slot)) return false;
    if (slotOut) *slotOut = slot;
    return v->writeFile(d, slot, loc, data, len);
}

#define CHECK(x) do { if (!(x)) { printf("ОШИБКА: %s (строка %d)\n", #x, __LINE__); return 1; } } while (0)

int main(int argc, char** argv) {
    g_fd = open(argv[1], O_RDWR);
    struct stat st; fstat(g_fd, &st);
    int scale = argc > 2 ? atoi(argv[2]) : 1;
    v = vol::open(0, 0, (u64)st.st_size / 512);
    CHECK(v && v->writable());
    printf("%s, кластер %llu, свободно %llu КБ\n", vol::fsName(v->type), (unsigned long long)v->clusterBytes, (unsigned long long)(v->freeBytes() / 1024));
    vol::Dir root; root.loc = v->rootLoc(); root.size = v->rootSize(); root.root = true;
    u64 loc, size; u32 slot;

    vol::Dir music, photo, tmp;
    CHECK(mkdirIn(root, "Музыка", music));
    CHECK(mkdirIn(root, "Фото", photo));
    CHECK(!mkdirIn(root, "музыка", tmp));
    CHECK(!v->create(root, "плохое:имя", false, loc, size, slot));

    const char* hello = "Привет, ЫвакОС!\n";
    u32 hs;
    CHECK(putFile(root, "привет.txt", hello, strlen(hello), &hs));

    u64 bigLen = (u64)scale * 3 * 1024 * 1024 / 4 + 12345;
    unsigned char* big = (unsigned char*)malloc(bigLen);
    for (u64 i = 0; i < bigLen; ++i) big[i] = (unsigned char)(i * 2654435761u >> 13);
    CHECK(putFile(music, "большой файл.bin", big, bigLen));

    u32 ns;
    CHECK(v->rename(root, hs, root, "Привет мир с очень длинным именем файла.txt", ns));

    int many = 60 * scale;
    u32 slots[400];
    for (int i = 0; i < many; ++i) {
        char nm[64]; snprintf(nm, sizeof nm, "снимок %03d.jpg", i);
        char data[64]; int n = snprintf(data, sizeof data, "картинка номер %d\n", i);
        CHECK(putFile(photo, nm, data, (u64)n, &slots[i]));
    }
    refreshChild(root, photo);
    for (int i = 0; i < many; i += 3) CHECK(v->remove(photo, slots[i]));

    vol::Entry e;
    CHECK(find(music, "большой файл.bin", e));
    u32 movedSlot;
    CHECK(v->rename(music, e.slot, root, "перенесён.bin", movedSlot));
    CHECK(find(root, "перенесён.bin", e));
    unsigned char* back = (unsigned char*)malloc(bigLen);
    CHECK(v->read(e.loc, e.size, 0, back, bigLen, nullptr) == (i64)bigLen && !memcmp(back, big, bigLen));

    // Чтение мелкими кусками берёт кластер из кэша. После записи кэш обязан обновиться.
    {
        char was[64] = "", now[64] = "";
        const char *one = "первая версия", *two = "вторая версия";
        CHECK(putFile(root, "кэш.txt", one, strlen(one)));
        CHECK(find(root, "кэш.txt", e));
        CHECK(v->read(e.loc, e.size, 0, was, 4, nullptr) == 4 && !memcmp(was, one, 4));
        CHECK(v->writeFile(root, e.slot, loc, two, strlen(two)));
        CHECK(find(root, "кэш.txt", e));
        CHECK(v->read(e.loc, e.size, 0, now, sizeof now, nullptr) == (i64)strlen(two) && !memcmp(now, two, strlen(two)));
        CHECK(v->remove(root, e.slot));
        CHECK(putFile(root, "кэш2.txt", one, strlen(one)));                 // место то же, файл другой
        CHECK(find(root, "кэш2.txt", e));
        memset(now, 0, sizeof now);
        CHECK(v->read(e.loc, e.size, 0, now, sizeof now, nullptr) == (i64)strlen(one) && !memcmp(now, one, strlen(one)));
        // Кусками и целиком - одно и то же, на любом смещении.
        CHECK(find(root, "перенесён.bin", e));
        vol::Cursor cur;
        for (u64 at = 0, step = 1; at < bigLen; at += step, step = step * 3 + 7) {
            if (step > 700000) step = 333;
            const u64 n = bigLen - at < step ? bigLen - at : step;
            CHECK(v->read(e.loc, e.size, at, back, n, &cur) == (i64)n && !memcmp(back, big + at, n));
        }
        CHECK(v->read(e.loc, e.size, bigLen - 10, back, 100, nullptr) == 10);
    }

    vol::Dir sub, sub2;
    u32 delSlot;
    CHECK(mkdirIn(root, "Удалить", sub, &delSlot));
    CHECK(mkdirIn(sub, "внутри", sub2));
    CHECK(putFile(sub2, "файл.txt", big, 70000));
    CHECK(v->remove(root, delSlot));

    vol::Dir keep;
    u32 kd;
    CHECK(mkdirIn(root, "Папка с переносом", keep, &kd));
    CHECK(putFile(keep, "лежит.txt", "ok\n", 3));
    refreshChild(root, music);
    u32 kd2; CHECK(v->rename(root, kd, music, "Папка с переносом", kd2));

    CHECK(find(root, "перенесён.bin", e));
    CHECK(v->writeFile(root, e.slot, loc, "маленький\n", strlen("маленький\n")));
    CHECK(putFile(root, "копия.bin", big, bigLen));
    CHECK(find(root, "копия.bin", e));
    CHECK(v->read(e.loc, e.size, 0, back, bigLen, nullptr) == (i64)bigLen && !memcmp(back, big, bigLen));
    FILE* rf = fopen(argc > 3 ? argv[3] : "/dev/null", "wb"); if (rf) { fwrite(big, 1, bigLen, rf); fclose(rf); }

    {
        vol::Dir fr;
        CHECK(mkdirIn(root, "фрагменты", fr));
        u64 piece = v->clusterBytes * 16;
        u64 fill = v->freeBytes() * 99 / 100 / piece;
        if (fill > 2000) fill = 2000;
        static u32 ps[2000];
        unsigned char* pz = (unsigned char*)calloc(1, piece);
        for (u64 i = 0; i < fill; ++i) { char nm[32]; snprintf(nm, sizeof nm, "кусок %03d", (int)i); memset(pz, (int)i, piece); CHECK(putFile(fr, nm, pz, piece, &ps[i])); }
        refreshChild(root, fr);
        for (u64 i = 0; i < fill; i += 2) CHECK(v->remove(fr, ps[i]));
        u64 fragLen = v->freeBytes() / 2;
        if (fragLen > piece * 40) fragLen = piece * 40;
        unsigned char* fz = (unsigned char*)malloc(fragLen);
        for (u64 i = 0; i < fragLen; ++i) fz[i] = (unsigned char)(i * 7 + 3);
        u32 fs;
        CHECK(putFile(root, "рваный.bin", fz, fragLen, &fs));
        CHECK(find(root, "рваный.bin", e));
        unsigned char* fb = (unsigned char*)malloc(fragLen);
        CHECK(v->read(e.loc, e.size, 0, fb, fragLen, nullptr) == (i64)fragLen && !memcmp(fb, fz, fragLen));
        printf("фрагменты: %llu кусков, рваный файл %llu КБ, %s\n", (unsigned long long)fill, (unsigned long long)(fragLen / 1024), (e.loc >> 63) ? "одним куском" : "цепочкой");
    }
    {
        struct Gen { static bool fn(void* c, u64 off, void* buf, u64 n) { (void)c; unsigned char* b = (unsigned char*)buf; for (u64 i = 0; i < n; ++i) b[i] = (unsigned char)((off + i) * 31 + 7); return true; } };
        u64 sl = 5 * 1024 * 1024 + 777;
        if (sl > v->freeBytes() / 3) sl = v->freeBytes() / 3 + 777;
        u64 l2, s2; u32 ss;
        CHECK(v->create(root, "поток.bin", false, l2, s2, ss));
        CHECK(v->writeStream(root, ss, l2, sl, Gen::fn, nullptr));
        CHECK(find(root, "поток.bin", e));
        unsigned char* chk = (unsigned char*)malloc(sl);
        CHECK(v->read(e.loc, e.size, 0, chk, sl, nullptr) == (i64)sl);
        for (u64 i = 0; i < sl; ++i) if (chk[i] != (unsigned char)(i * 31 + 7)) { printf("поток: байт %llu\n", (unsigned long long)i); return 1; }
        struct Same { vol::Entry src; static bool fn(void* c, u64 off, void* buf, u64 n) { Same* s = (Same*)c; return v->read(s->src.loc, s->src.size, off, buf, n, nullptr) == (i64)n; } };
        Same sm{ e };
        CHECK(v->create(root, "копия потока.bin", false, l2, s2, ss));
        CHECK(v->writeStream(root, ss, l2, sl, Same::fn, &sm));
        vol::Entry e2;
        CHECK(find(root, "копия потока.bin", e2));
        unsigned char* chk2 = (unsigned char*)malloc(sl);
        CHECK(v->read(e2.loc, e2.size, 0, chk2, sl, nullptr) == (i64)sl && !memcmp(chk, chk2, sl));
        free(chk); free(chk2);
    }
    if (v->type == vol::FS_EXFAT) {
        // Копирование в фоне: место сразу, данные кусками по кластерам, запись в каталоге в конце.
        u64 bl = v->clusterBytes * 37 + 123;
        unsigned char* src = (unsigned char*)malloc(bl);
        for (u64 i = 0; i < bl; ++i) src[i] = (unsigned char)(i * 13 + 5);
        u64 l3, s3; u32 sl3;
        CHECK(v->create(root, "кусками.bin", false, l3, s3, sl3));
        u64 freeBefore = v->freeBytes(), loc = 0;
        CHECK(v->reserve(bl, loc));
        CHECK(v->freeBytes() < freeBefore);
        u64 seg = v->clusterBytes * 8;
        for (u64 off = 0; off < bl; off += seg) CHECK(v->writePart(loc, off, src + off, bl - off < seg ? bl - off : seg));
        CHECK(!v->writePart(loc, 1, src, 1));
        CHECK(v->commit(root, sl3, loc, bl) && v->settle());
        vol::Entry e3;
        CHECK(find(root, "кусками.bin", e3) && e3.size == bl);
        unsigned char* got = (unsigned char*)malloc(bl);
        CHECK(v->read(e3.loc, e3.size, 0, got, bl, nullptr) == (i64)bl && !memcmp(got, src, bl));
        // Брошенная копия отдаёт место.
        u64 before = v->freeBytes(), l4 = 0;
        CHECK(v->reserve(bl, l4));
        v->unreserve(l4, bl);
        CHECK(v->freeBytes() == before);
        printf("exFAT кусками: ok\n");
        free(src); free(got);
    }
    cnt = 0; v->list(photo.loc, photo.size, countCb, nullptr);
    CHECK(cnt == many - (many + 2) / 3);
    printf("ok, записей на диск: %ld, свободно %llu КБ\n", g_writes, (unsigned long long)(v->freeBytes() / 1024));
    delete v;
    return 0;
}
