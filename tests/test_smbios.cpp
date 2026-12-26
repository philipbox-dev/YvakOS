// ЫвакОС - разбор SMBIOS и опознание панели Мостех.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/smbios.hpp"

using namespace yvak;

static void put(std::vector<u8>& t, std::vector<u8> head, std::vector<const char*> strs) {
    t.insert(t.end(), head.begin(), head.end());
    for (const char* s : strs) { t.insert(t.end(), s, s + strlen(s)); t.push_back(0); }
    if (strs.empty()) t.push_back(0);
    t.push_back(0);
}

int main() {
    std::vector<u8> t;
    put(t, { 0, 0x18, 0, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { "American Megatrends", "OPS.1.07" });
    std::vector<u8> sys(0x1B, 0); sys[0] = 1; sys[1] = 0x1B; sys[4] = 1; sys[5] = 2; sys[6] = 0; sys[0x1A] = 3;
    put(t, sys, { "  MOSTECH  ", "MT-OPS-i5", "Interactive Panel" });
    put(t, { 2, 8, 0, 0, 1, 2, 0, 0 }, { "Default string", "OPS-H610" });
    put(t, { 3, 9, 0, 0, 1, 13, 0, 0, 0 }, {});
    put(t, { 127, 4, 0, 0 }, {});
    smbios::Info i;
    assert(smbios::parse(t.data(), t.size(), i));
    assert(!strcmp(i.sysVendor, "MOSTECH"));
    assert(!strcmp(i.product, "MT-OPS-i5"));
    assert(!strcmp(i.version, ""));
    assert(!strcmp(i.family, "Interactive Panel"));
    assert(!strcmp(i.boardName, "OPS-H610"));
    assert(!strcmp(i.biosVersion, "OPS.1.07"));
    assert(i.chassis == 13);
    assert(smbios::isMostech(i));

    smbios::Info j;
    smbios::clear(j);
    strcpy(j.product, "Панель \xD0\x9C\xD0\xBE\xD1\x81\xD1\x82\xD0\xB5\xD1\x85 86");
    assert(smbios::isMostech(j));
    strcpy(j.product, "ThinkPad X1");
    assert(!smbios::isMostech(j));

    // Точка входа SMBIOS 3.
    u8 e3[24] = { '_', 'S', 'M', '3', '_', 0, 24, 3, 4, 0, 1, 0, 0x34, 0x12, 0, 0, 0x00, 0x10, 0x0F, 0, 0, 0, 0, 0 };
    u64 a, l;
    assert(smbios::entry(e3, a, l) && a == 0x0F1000 && l == 0x1234);
    puts("smbios: ok");
    return 0;
}
