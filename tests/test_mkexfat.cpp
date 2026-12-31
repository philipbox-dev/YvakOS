// Создание exFAT: форматируем файл-образ и проверяем настоящим fsck.exfat (exfatprogs),
// если он есть на машине сборки. Размеры: 300 МБ (кластер 32 КБ) и 40 ГБ разреженный (128 КБ).
#include "fs/mkexfat.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <fcntl.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool writeFile(void* ctx, yvak::u64 lba, const void* buf, yvak::u32 count) {
    int fd = *static_cast<int*>(ctx);
    return pwrite(fd, buf, (size_t)count * 512, (off_t)(lba * 512)) == (ssize_t)count * 512;
}

static bool pattern(void* ctx, yvak::u64 off, void* buf, yvak::u32 n) {
    for (yvak::u32 i = 0; i < n; ++i) static_cast<unsigned char*>(buf)[i] = (unsigned char)((off + i) * 7 + *static_cast<int*>(ctx));
    return true;
}
static int S1 = 1, S2 = 2, S3 = 3;
static const yvak::mkexfat::Seed SEEDS[] = {
    { nullptr, "ustanovka.txt", 77, pattern, &S1 }, { "linux", "root.ylx", 5000001, pattern, &S2 },
    { "linux", "root.version", 1, pattern, &S3 }, { "linux", "a-very-long-file-name.txt", 0, pattern, &S3 },
};

static void one(const char* path, unsigned long long mb, int nseeds = 0) {
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK(ftruncate(fd, (off_t)(mb << 20)) == 0);
    yvak::mkexfat::Params p;
    p.sectors = (mb << 20) / 512;
    p.partitionOffset = 2457568;
    p.seeds = SEEDS; p.nseeds = nseeds;
    CHECK(yvak::mkexfat::format(p, writeFile, &fd));
    close(fd);
    if (system("command -v fsck.exfat >/dev/null 2>&1") != 0) { printf("mkexfat: fsck.exfat нет, проверил только запись\n"); return; }
    std::string cmd = std::string("fsck.exfat -n ") + path + " >build/tests/mkexfat_fsck.txt 2>&1";
    int rc = system(cmd.c_str());
    if (rc != 0) { system("cat build/tests/mkexfat_fsck.txt"); }
    CHECK(rc == 0);
}

int main() {
    CHECK(yvak::mkexfat::clusterSectors(200ull * 2048) == 8);
    CHECK(yvak::mkexfat::clusterSectors(300ull * 2048) == 64);
    CHECK(yvak::mkexfat::clusterSectors(40ull * 1024 * 2048) == 256);
    one("build/tests/mkexfat_small.img", 300);
    one("build/tests/mkexfat_big.img", 40ull * 1024);
    one("build/tests/mkexfat_small.img", 300, 4);
    one("build/tests/mkexfat_big.img", 40ull * 1024, 4);
    {                                                      // не влезает - отказ, а не порча
        int fd = -1;
        yvak::mkexfat::Params p;
        yvak::mkexfat::Seed s{ nullptr, "big", 400ull << 20, pattern, &S1 };
        p.sectors = 300ull * 2048; p.seeds = &s; p.nseeds = 1;
        CHECK(!yvak::mkexfat::format(p, writeFile, &fd));
    }
    if (getenv("KEEP_EXFAT")) return fails;                // посмотреть глазами
    unlink("build/tests/mkexfat_small.img");
    unlink("build/tests/mkexfat_big.img");
    if (!fails) printf("mkexfat: ok\n");
    return fails ? 1 : 0;
}
