// Тест пакетов .ypk: пакет приходит от чужого человека, разбор обязан выдержать всё.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "desk/pkg.hpp"

using namespace yvak;
using namespace yvak::pkg;

struct F { std::string path, data; };

static void u32le(std::string& o, unsigned v) { for (int i = 0; i < 4; ++i) o.push_back((char)(v >> (i * 8))); }

static std::string packFiles(const std::vector<F>& fs) {
    std::string o = "YPAK";
    u32le(o, (unsigned)fs.size());
    for (const F& f : fs) {
        o.push_back((char)f.path.size()); o.push_back((char)(f.path.size() >> 8));
        o += f.path;
        u32le(o, (unsigned)f.data.size());
        o += f.data;
    }
    return o;
}

static File g_files[MAX_FILES];
static Finding g_find[MAX_FINDINGS];

static Package prep() {
    Package p{};
    p.files = g_files;
    p.findings = g_find;
    return p;
}

static const char* parseS(const std::string& s, Package& p) { return parse((const u8*)s.data(), (u32)s.size(), p); }

static bool hasFinding(const Package& p, const char* what, int level) {
    for (int i = 0; i < p.nfindings; ++i)
        if (strstr(p.findings[i].what, what) && p.findings[i].level == level) return true;
    return false;
}

static const std::string INI = "name=Счётчик\nauthor=Ваня\nversion=1.2\ntype=app\ndescription=Считает\n";

static void test_good_package() {
    Package p = prep();
    std::string s = packFiles({ { "package.ini", INI }, { "main.js", "const w = ui.window('a', 1, 2);\n" } });
    assert(parseS(s, p) == nullptr);
    assert(!strcmp(p.info.name, "Счётчик") && !strcmp(p.info.version, "1.2"));
    assert(p.info.type == T_APP && !p.info.wantsDesk);
    assert(p.nfiles == 2);
    assert(p.files[1].text);
    scan(p);
    assert(p.nfindings == 0 && p.worst == LV_NONE);
}

static void test_broken_archives() {
    Package p = prep();
    assert(parseS("", p));
    assert(parseS("YPAK", p));
    assert(parseS("ZZZZ\0\0\0\0", p));
    std::string s = packFiles({ { "package.ini", INI } });
    for (size_t cut = 0; cut < s.size(); ++cut) assert(parseS(s.substr(0, cut), p));   // обрезанный на любом байте
    std::string huge = "YPAK";
    u32le(huge, 0xFFFFFFFFu);
    assert(parseS(huge, p));
    std::string sz = packFiles({ { "package.ini", INI } });
    sz[8 + 2 + 11] = (char)0xFF; sz[8 + 2 + 11 + 3] = (char)0x7F;   // размер больше архива
    assert(parseS(sz, p));
}

static void test_paths_cannot_escape() {
    Package p = prep();
    const char* bad[] = { "../x", "a/../../x", "/etc/passwd", "a//b", "a\\b", "", ".", "a/.." };
    for (const char* b : bad) assert(parseS(packFiles({ { "package.ini", INI }, { b, "x" } }), p));
    assert(parseS(packFiles({ { "package.ini", INI }, { "a", "1" }, { "a", "2" } }), p));   // дубль
    assert(parseS(packFiles({ { "main.js", "x" } }), p));                                   // нет описания
}

static void test_manifest_validated() {
    Package p = prep();
    assert(parseS(packFiles({ { "package.ini", "author=x\n" } }), p));                 // без имени
    assert(parseS(packFiles({ { "package.ini", "name=../../evil\n" } }), p));          // имя становится папкой
    assert(parseS(packFiles({ { "package.ini", "name=a/b\n" } }), p));
    assert(parseS(packFiles({ { "package.ini", "name=..\n" } }), p));
    assert(parseS(packFiles({ { "package.ini", "name=x\ntype=rootkit\n" } }), p));
    assert(!parseS(packFiles({ { "package.ini", "name=x\ntype=theme\npermissions=desk\n" } }), p));
    assert(p.info.type == T_THEME && p.info.wantsDesk);
}

static void test_scan_flags() {
    Package p = prep();
    std::string js = "// ok\nfs.remove('x');\neval(s);\nfs.read('../../etc/passwd');\ndesk.get('pass');\nconst b = atob('aGk=');\n";
    std::string a = packFiles({ { "package.ini", INI + "permissions=desk\n" }, { "main.js", js } });
    assert(!parseS(a, p));
    scan(p);
    assert(p.worst == LV_DANGER);
    assert(hasFinding(p, "из строки", LV_DANGER));
    assert(hasFinding(p, "своей папки", LV_DANGER));
    assert(hasFinding(p, "Удаляет", LV_WARN));
    assert(hasFinding(p, "система", LV_WARN) || hasFinding(p, "систем", LV_WARN));
    bool lineOk = false;
    for (int i = 0; i < p.nfindings; ++i) if (strstr(p.findings[i].what, "из строки")) lineOk = p.findings[i].line == 3;
    assert(lineOk);
}

static void test_scan_binary_and_long_lines() {
    Package p = prep();
    std::string elf("\x7f" "ELF\0\0\0", 7);
    std::string longLine(5000, 'a');
    std::string a = packFiles({ { "package.ini", INI }, { "a.bin", elf }, { "b.js", longLine } });
    assert(!parseS(a, p));
    scan(p);
    assert(!p.files[1].text && p.files[2].text);
    assert(hasFinding(p, "Исполняемый", LV_DANGER));
    assert(hasFinding(p, "длинная", LV_WARN));
}

static void test_findings_are_capped() {
    Package p = prep();
    std::string js;
    for (int i = 0; i < 1000; ++i) js += "eval(x);\n";
    std::string a = packFiles({ { "package.ini", INI }, { "main.js", js } });
    assert(!parseS(a, p));
    scan(p);
    assert(p.nfindings == MAX_FINDINGS);
}

int main() {
    test_good_package();
    test_broken_archives();
    test_paths_cannot_escape();
    test_manifest_validated();
    test_scan_flags();
    test_scan_binary_and_long_lines();
    test_findings_are_capped();
    puts("pkg: OK");
}
