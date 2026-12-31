// Клавиатуры, мыши и мультимедиа по описанию отчётов (drivers/hidinput.hpp). Описания настоящие.
#include "drivers/hidinput.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace yvak;
using namespace yvak::hidinput;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static std::vector<u8> hex(const char* s) {
    std::vector<u8> v;
    for (; s[0] && s[1]; s += 2) { char t[3] = { s[0], s[1], 0 }; v.push_back((u8)strtoul(t, nullptr, 16)); }
    return v;
}
// Точный размер в куче: чтение за край поймает проверка памяти.
static Keys keys(const Map& m, const char* report) { auto v = hex(report); return decode(m, v.data(), (int)v.size()); }
static Map map(const char* desc) { auto v = hex(desc); Map m; parse(v.data(), (int)v.size(), m); return m; }
static bool boot(const Keys& k, const char* want) { auto w = hex(want); return k.keys && !memcmp(k.boot, w.data(), 8); }

int main() {
    // Logitech G700s и приёмники Lightspeed: клавиши в отчёте 1, громкость в 3, HID++ в 10 и 11.
    Map g = map("05010906a10185019508750115002501050719e029e7810295067508150026ff00050719002aff008100c0050c0901a101850395027510150126ff0219012aff028100c00600ff0901a101851095067508150026ff000901810009019100c00600ff0902a101851195137508150026ff000902810009029100c0");
    CHECK(g.ids && g.keys && g.media && g.needsReports() && !g.mouse.mouseLayout);
    CHECK(boot(keys(g, "0102040500000000"), "0200040500000000"));
    CHECK(boot(keys(g, "0100000000000000"), "0000000000000000"));
    Keys k = keys(g, "03e9000000");
    CHECK(k.media && !k.keys && k.use[0] == 0xE9 && mediaCode(k.use[0]) == 0x30);
    k = keys(g, "0300000000");
    CHECK(k.media && !k.use[0]);
    k = keys(g, "1001000000000000");                     // HID++: не наше
    CHECK(!k.media && !k.keys);
    // Мышь G700s: без номеров, 16 кнопок, координаты по 16 бит.
    Map m = map("05010902a1010901a100951075011500250105091901291081029502751016018026ff7f0501093009318106950175081581257f093881069501050c0a38028106c0c0");
    CHECK(m.mouse.mouseLayout && !m.ids && m.mouse.xBit == 16 && m.mouse.xSize == 16 && m.mouse.yBit == 32 && m.mouse.wBit == 48 && m.mouse.wSize == 8 && m.mouse.btnBit == 0);
    // Приёмник Unifying: мышь в отчёте 2 по 12 бит, громкость в 3, питание в 4.
    Map u = map("05010902a10185020901a1000509190129101500250195107501810205011601f826ff07750c950209300931810615812"
                "57f75089501093881" "06050c0a380295018106c0c0050c0901a10185037510950215012" "68c0219012a8c028100c005010980a1018504750295011501250309820981098381607506810" "3c006bcff0988a101850819012" "9ff150126ff00750895018100c0");
    CHECK(u.mouse.mouseLayout && u.mouse.reportId == 2 && u.mouse.xBit == 16 && u.mouse.xSize == 12 && u.mouse.yBit == 28 && u.mouse.wBit == 40 && u.mouse.btnBit == 0 && u.media && !u.keys);
    auto r = hex("0201000510000100");
    CHECK(isMouse(u, r.data(), (int)r.size()));
    r[0] = 3;
    CHECK(!isMouse(u, r.data(), (int)r.size()));
    k = keys(u, "03cd000000");
    CHECK(k.media && k.use[0] == 0xCD && mediaCode(0xCD) == 0x22);
    // Беспроводная клавиатура MonsGeek: в одном интерфейсе громкость (3), питание (2), клавиши битами (1), мышь (6).
    Map n = map("050c0901a101850319002a3c031500263c03950175108100c005010980a101850205011981298315002501950375018102950175058101c005010906a101850105071500250119002977957875018102c005010902a10185060901a1000509150025011901290575019505810295038101050116018026ff7f093009317510950281061581257f0938750895018106050c0a380295018106c0c006ffff0901a10185050901150026ff00750895038102c0");
    CHECK(n.ids && n.keys && n.media && n.mouse.mouseLayout && n.mouse.reportId == 6 && n.mouse.xBit == 8 && n.mouse.btnBit == 0);
    CHECK(boot(keys(n, "01100000000000000000000000000000"), "0000040000000000"));       // бит 4 - клавиша A
    CHECK(boot(keys(n, "01f0ff000000000000000000000000000"), "0000040506070809"));      // больше шести: первые шесть
    // Обычная клавиатура: описание стандартное, хватает загрузочного режима.
    Map b = map("05010906a1010508150025011901290575019505910295039101050719e029e775019508810295088101150026ff0019002aff00750895068100c0");
    CHECK(!b.ids && b.keys && !b.needsReports());
    CHECK(boot(keys(b, "2200040000000000"), "2200040000000000"));
    CHECK(!keys(b, "0000010101010101").keys);            // "слишком много клавиш": прежнее состояние остаётся
    CHECK(!keys(b, "22").keys || keys(b, "22").boot[0] == 0x22);
    // Громкость битами (звуковая карта Burr-Brown) и кнопки микрофона.
    Map a = map("050c0901a1011500250109e909ea75019502810209e2090095028106050c09b709b509b609cd9504810626ff000900750895038102090095049102c0");
    CHECK(a.media && !a.keys);
    CHECK(keys(a, "02000000").use[0] == 0xEA && keys(a, "80000000").use[0] == 0xCD);
    // Тачпад Precision рядом с мышью: его координаты не должны стать точкой экрана.
    hidtouch::Layout l;
    auto pad = hex("050d0905a10185010922a10215002501094209477501950281029506810305010930093126ff0f7510950281020" "9c0c0");
    CHECK(!hidtouch::parse(pad.data(), (int)pad.size(), l));
    // Мусор.
    srand(7);
    for (int i = 0; i < 200000; ++i) {
        std::vector<u8> d((size_t)(rand() % 60)), q((size_t)(1 + rand() % 16));
        for (u8& x : d) x = (u8)rand();
        for (u8& x : q) x = (u8)rand();
        Map x; parse(d.data(), (int)d.size(), x);
        decode(x, q.data(), (int)q.size()); isMouse(x, q.data(), (int)q.size());
    }
    puts(fails ? "ввод USB: ПРОВАЛ" : "ввод USB: ok");
    return fails != 0;
}
