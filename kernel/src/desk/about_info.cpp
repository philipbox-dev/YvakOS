// ЫвакОС - "О системе": вкладки Ядро, Цифры, Лицензии и общие мелочи.
// Цифры проекта считает сборка (tools/genbuildinfo.py -> build/gen/buildinfo.hpp).
#include "../fs/install.hpp"
#include "../drivers/blk.hpp"
#include "about.hpp"
#include "buildinfo.hpp"
#include "../version.hpp"
#include "../names.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/smp.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"

namespace yvak::desk::about {

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void cat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }

void catNum(char* d, u64 v, int cap) {
    char t[24]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    char r[24]; int j = 0; while (k) r[j++] = t[--k]; r[j] = 0;
    cat(d, r, cap);
}

// 160186 -> "160 186": большие числа читаются по три цифры.
void catGrouped(char* d, u64 v, int cap) {
    char t[32]; int k = 0, g = 0;
    do { if (g && g % 3 == 0) t[k++] = ' '; t[k++] = (char)('0' + v % 10); v /= 10; ++g; } while (v);
    char r[32]; int j = 0; while (k) r[j++] = t[--k]; r[j] = 0;
    cat(d, r, cap);
}

void catSize(char* d, u64 b, int cap) {
    constexpr u64 GIB = 1024ull * 1024 * 1024, MIB = 1024ull * 1024;
    if (b >= GIB) { catNum(d, b / GIB, cap); cat(d, ",", cap); catNum(d, b * 10 / GIB % 10, cap); cat(d, " ГиБ", cap); }
    else if (b >= MIB) { catNum(d, b / MIB, cap); cat(d, " МиБ", cap); }
    else { catNum(d, b / 1024, cap); cat(d, " КиБ", cap); }
}

void catUptime(char* d, int cap) {
    u64 s = pit::ticks() / (pit::hz() ? pit::hz() : 1000);
    if (s >= 86400) { catNum(d, s / 86400, cap); cat(d, " д ", cap); }
    if (s >= 3600) { catNum(d, s / 3600 % 24, cap); cat(d, " ч ", cap); }
    catNum(d, s / 60 % 60, cap); cat(d, " мин ", cap); catNum(d, s % 60, cap); cat(d, " с", cap);
}

int kvCard(Painter& p, int x, int y, int w, const char* title, const char* const* keys, const char* const* vals, int n) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    int h = 52 + n * 32 + 8;
    Rect r(x, y, w, h);
    p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, t.card);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    p.text(x + 18, y + 14, title, F.sub, t.text);
    p.fill(Rect(x, y + 48, w, 2), t.ink);
    int kw = imin(220, w / 3);
    for (int i = 0; i < n; ++i) {
        int yy = y + 58 + i * 32;
        p.textIn(Rect(x + 18, yy, kw - 18, 26), keys[i], F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x + kw, yy, w - kw - 16, 26), vals[i], F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    return h;
}

unsigned blockLines(const char* id) {
    for (const auto& b : buildinfo::BLOCK_LINES) if (!strcmp(b.id, id)) return b.lines;
    return 0;
}

// Откуда загрузились: с диска компьютера (установлена) или с флешки (живая система).
void whereInstalled(char* out, int cap) {
    int d = install::sourceDev();
    if (d < 0) { scopy(out, "в памяти, без диска", cap); return; }
    blk::Info inf = blk::info(d);
    scopy(out, install::runningLive() ? "живая система на флешке " : "установлена на диск ", cap);
    int l = (int)strlen(out);
    scopy(out + l, inf.model[0] ? inf.model : blk::kindName(inf.kind), cap - l);
}

int pageKernel(Painter& p, int x, int y, int w) {
    int y0 = y;
    char v[12][96];
    const char* vv[12];
    for (int i = 0; i < 12; ++i) { v[i][0] = 0; vv[i] = v[i]; }
    static const char* K[] = { "Имя", "Версия", "Система", "Собрано", "Компилятор", "Коммит", "Ядер работает",
                               "Потоков", "Работает", "Файл ядра", "Загрузчик", "Где стоит" };
    scopy(v[0], YDRO_NAME " (" YDRO_LATIN ")", 96);
    scopy(v[1], YDRO_VERSION, 96);
    scopy(v[2], YVAK_VERSION_FULL, 96);
    scopy(v[3], YB_DATE, 96);
    scopy(v[4], YB_COMPILER, 96);
    scopy(v[5], YB_COMMIT, 96);
    catNum(v[6], (u64)smp::count(), 96);
    catNum(v[7], (u64)sched::threadCount(), 96);
    catUptime(v[8], 96);
    scopy(v[9], "/boot/ydro.elf", 96);
    scopy(v[10], "Limine, UEFI и BIOS", 96);
    whereInstalled(v[11], 96);
    y += kvCard(p, x, y, w, "Ыдро", K, vv, 12) + 24;

    static const char* K2[] = { "Режим", "Многозадачность", "Память", "Программы", "Слой Linux", "Файлы",
                                "Графика", "Сеть", "Языки", "Модель", "Сборки" };
    static const char* V2[] = { "long mode, higher-half, своя GDT и IDT",
                                "вытесняющая, все ядра процессора, таймер APIC",
                                "PMM на битовой карте, куча, свои таблицы страниц",
                                "кольцо 3, int 0x80, своё адресное пространство",
                                "Ывакс: Debian, WebKit, Claude Code, VPN",
                                "дерево в ОЗУ, снимки A/B, FAT и exFAT, журнал на флешке",
                                "свой композитор, NVIDIA через GSP, несколько мониторов",
                                "свой TCP/IP, HTTPS на BearSSL, Wi-Fi, Ывакграм",
                                "Ыскрипт, ЫвакСС, Ыпитон, Ывак-JS",
                                "Ывак-Разум: Llama прямо в ядре, свой формат .ykm",
                                "одно ядро, девять образов: от текста до Доски" };
    y += kvCard(p, x, y, w, "Как устроено", K2, V2, 11) + 24;
    return y - y0;
}

namespace {
// Плитка с большим числом: "160 186" и подпись под ним.
void numTile(Painter& p, Rect r, u64 n, const char* label, Color c) {
    const Theme& t = theme();
    p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, c);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    char s[32] = {};
    catGrouped(s, n, 32);
    p.textIn(Rect(r.x + 16, r.y + 12, r.w - 32, 44), s, font(34, 800), rgb(0x161B26), AL_LEFT | AL_VCENTER);
    p.textIn(Rect(r.x + 16, r.y + 58, r.w - 32, 22), label, fonts().bodyMed, rgb(0x161B26), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

// Полоса: подпись, число и доля от самого большого.
int bar(Painter& p, int x, int y, int w, const char* label, u64 n, u64 max, Color c) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    int lw = imin(180, w / 3), nw = 90;
    p.textIn(Rect(x, y, lw - 8, 26), label, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    int bw = w - lw - nw;
    int fw = max ? (int)((u64)bw * n / max) : 0;
    Rect track(x + lw, y + 4, bw, 18);
    p.fillRound(track, 4, t.hover);
    if (fw > 0) p.fillRound(Rect(track.x, track.y, imax(fw, 6), track.h), 4, c);
    p.strokeRound(track, 4, 1.5f, t.ink);
    char s[32] = {};
    catGrouped(s, n, 32);
    p.textIn(Rect(x + w - nw + 8, y, nw - 8, 26), s, F.bodyMed, t.textDim, AL_RIGHT | AL_VCENTER);
    return 32;
}

constexpr Color TILE[] = { rgb(0xF2B229), rgb(0x22AFC4), rgb(0x3DBE7E), rgb(0xF07A5A), rgb(0xA98BF0), rgb(0xFBF7EE) };
}

int pageNumbers(Painter& p, int x, int y, int w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    int y0 = y;
    u64 total = 0, maxLang = 0;
    for (const auto& l : buildinfo::LANGS) { total += l.lines; if (l.lines > maxLang) maxLang = l.lines; }

    struct { u64 n; const char* label; } tiles[] = {
        { total, "строк своего кода" },
        { YB_FILES, "файлов в проекте" },
        { (u64)names::COUNT, "блоков с именами" },
        { YB_APPS + YB_USERLAND, "программ в системе" },
        { YB_TESTS, "наборов тестов" },
        { YB_COMMITS, "коммитов с 1.8" },
    };
    constexpr int NT = sizeof(tiles) / sizeof(tiles[0]);
    int cols = w >= 640 ? 3 : 2, gap = 16;
    int tw = (w - gap * (cols - 1)) / cols;
    for (int i = 0; i < NT; ++i) {
        Rect r(x + (i % cols) * (tw + gap), y + (i / cols) * (96 + gap), tw, 92);
        numTile(p, r, tiles[i].n, tiles[i].label, TILE[i % 6]);
    }
    y += ((NT + cols - 1) / cols) * (96 + gap) + 16;

    p.text(x, y, "Строки по языкам", F.sub, t.text);
    y += 40;
    int i = 0;
    for (const auto& l : buildinfo::LANGS) y += bar(p, x, y, w, l.name, l.lines, maxLang, TILE[i++ % 5]);
    y += 24;

    // Блоки по размеру: Ыдро не берём, оно и так всё ядро целиком.
    p.text(x, y, "Самые большие блоки", F.sub, t.text);
    y += 40;
    int order[names::COUNT];
    int n = 0;
    for (int k = 1; k < names::COUNT; ++k) order[n++] = k;
    for (int a = 1; a < n; ++a)
        for (int b = a; b > 0 && blockLines(names::BLOCKS[order[b]].id) > blockLines(names::BLOCKS[order[b - 1]].id); --b) {
            int s = order[b]; order[b] = order[b - 1]; order[b - 1] = s;
        }
    u64 maxB = blockLines(names::BLOCKS[order[0]].id);
    for (int k = 0; k < 10 && k < n; ++k) {
        const names::Block& b = names::BLOCKS[order[k]];
        y += bar(p, x, y, w, b.name, blockLines(b.id), maxB, TILE[k % 5]);
    }
    y += 16;
    p.textWrap(Rect(x, y, w, 60), "Считает сборка по исходникам в git. Чужой код (third_party) не входит, "
               "порт MicroPython входит: его писали сами.", F.small, t.textDim, 20);
    y += 60;
    return y - y0;
}

int pageLicenses(Painter& p, int x, int y, int w) {
    int y0 = y;
    static const char* K[] = { "Загрузчик Limine", "Шрифт Inter", "JetBrains Mono", "Шрифт Hack", "GNU Unifont", "Эмодзи Noto",
                               "Значки Lucide", "Значки Breeze", "Звуки freedesktop" };
    static const char* V[] = { "BSD-2-Clause", "SIL Open Font License 1.1", "SIL Open Font License 1.1", "MIT",
                               "SIL OFL 1.1 и GPL 2+ с исключением для шрифтов", "SIL Open Font License 1.1", "ISC", "LGPL 3",
                               "CC-BY-SA 3.0, CC-BY 3.0, GPL 2+" };
    y += kvCard(p, x, y, w, "Загрузчик, шрифты, значки, звуки", K, V, 9) + 24;
    static const char* K2[] = { "MicroPython", "QuickJS-ng", "BearSSL", "Корни Mozilla", "libopus", "FDK AAC", "OpenH264", "pl_mpeg",
                                "minimp4", "simplewebp", "musl (математика)", "Таблицы ath9k", "Realtek r8125, r8168",
                                "Прошивки Wi-Fi", "Схема Telegram (TDLib)", "uACPI (AML)" };
    static const char* V2[] = { "MIT", "MIT", "MIT", "MPL 2.0", "BSD-3-Clause", "лицензия Fraunhofer FDK AAC", "BSD-2-Clause", "MIT",
                                "CC0", "BSD-3-Clause", "MIT", "ISC", "GPL 2 (по образцу драйвера)",
                                "лицензии Intel и Ralink, без изменений", "Boost Software License 1.0", "MIT" };
    y += kvCard(p, x, y, w, "Внутри Ыдро", K2, V2, 16) + 24;
    static const char* K3[] = { "Debian", "WebKit (WPE)", "Claude Code", "Модель Разума" };
    static const char* V3[] = { "свободные лицензии пакетов (DFSG)", "LGPL 2 и BSD-2-Clause", "лицензия Anthropic, ставится отдельно",
                                "Llama 3, Llama Community License" };
    y += kvCard(p, x, y, w, "Слой Linux и модель", K3, V3, 4) + 24;
    return y - y0;
}

}
