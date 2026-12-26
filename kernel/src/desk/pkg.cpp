// ЫвакОС - разбор и проверка пакетов. Проверка не обещает поймать вирус: JavaScript
// можно спрятать как угодно. Её задача показать человеку, куда смотреть в
// исходниках, и поэтому находки всегда идут с файлом и строкой.
#include "pkg.hpp"

namespace yvak::pkg {
namespace {
constexpr u32 TEXT_PROBE = 4096;
constexpr int LONG_LINE = 2000;

int slen(const char* s) { int n = 0; while (s[n]) ++n; return n; }
bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
void put(char* d, int cap, const char* s, int n) {
    int k = 0;
    for (; k < n && k < cap - 1; ++k) d[k] = s[k];
    d[k] = 0;
}
u32 rd32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

// Простой путь внутри пакета: никаких выходов наверх, абсолютных путей и пустых
// частей. Именно отсюда пакет иначе перезаписал бы чужие файлы при распаковке.
bool safePath(const char* p, int n) {
    if (n <= 0 || p[0] == '/') return false;
    int part = 0;
    for (int i = 0; i <= n; ++i) {
        char c = i < n ? p[i] : '/';
        if (c == 0 || c == '\\') return false;
        if (c != '/') continue;
        int len = i - part;
        if (!len) return false;
        if (p[part] == '.' && (len == 1 || (len == 2 && p[part + 1] == '.'))) return false;
        part = i + 1;
    }
    return true;
}

bool safeName(const char* s) {
    if (!s[0] || (s[0] == '.' && (!s[1] || s[1] == '.'))) return false;
    for (; *s; ++s) if (*s == '/' || *s == '\\') return false;
    return true;
}

bool looksText(const u8* d, u32 n) {
    u32 m = n < TEXT_PROBE ? n : TEXT_PROBE;
    for (u32 i = 0; i < m; ++i) {
        if (!d[i]) return false;
        if (d[i] < 8) return false;
    }
    return true;
}

bool isImage(const char* p) {
    int n = slen(p);
    const char* const EXT[] = { ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".qoi" };
    for (const char* e : EXT) {
        int m = slen(e);
        if (n > m && same(p + n - m, e)) return true;
    }
    return false;
}

int typeFrom(const char* v) {
    for (int i = 0; i < T_COUNT; ++i) if (same(v, typeKey(i))) return i;
    return -1;
}

const char* readManifest(const char* s, u32 n, Info& in) {
    in.type = T_APP;
    in.wantsDesk = false;
    in.name[0] = in.author[0] = in.version[0] = in.desc[0] = 0;
    for (u32 i = 0; i < n;) {
        u32 e = i;
        while (e < n && s[e] != '\n') ++e;
        u32 eq = i;
        while (eq < e && s[eq] != '=') ++eq;
        if (eq < e && s[i] != '#') {
            u32 ke = eq, vs = eq + 1, ve = e;
            while (ke > i && s[ke - 1] == ' ') --ke;
            while (vs < ve && s[vs] == ' ') ++vs;
            while (ve > vs && (s[ve - 1] == ' ' || s[ve - 1] == '\r')) --ve;
            char k[24], v[200];
            put(k, sizeof(k), s + i, (int)(ke - i));
            put(v, sizeof(v), s + vs, (int)(ve - vs));
            if (same(k, "name")) put(in.name, sizeof(in.name), v, 200);
            else if (same(k, "author")) put(in.author, sizeof(in.author), v, 200);
            else if (same(k, "version")) put(in.version, sizeof(in.version), v, 200);
            else if (same(k, "description")) put(in.desc, sizeof(in.desc), v, 200);
            else if (same(k, "type")) { in.type = typeFrom(v); if (in.type < 0) return "В пакете неизвестный тип."; }
            else if (same(k, "permissions")) {
                for (char* p = v; *p; ++p) if (p[0] == 'd' && p[1] == 'e' && p[2] == 's' && p[3] == 'k') in.wantsDesk = true;
            }
        }
        i = e + 1;
    }
    if (!in.name[0]) return "В пакете нет названия.";
    if (!safeName(in.name)) return "Название пакета пытается быть путём к файлу.";
    return nullptr;
}

struct Rule { const char* needle; int level; const char* what; };
const Rule RULES[] = {
    { "eval(",            LV_DANGER, "Выполняет код, собранный из строки" },
    { "Function(",        LV_DANGER, "Выполняет код, собранный из строки" },
    { "../",              LV_DANGER, "Лезет за пределы своей папки" },
    { "Автозапуск",       LV_DANGER, "Обращается к папке автозапуска" },
    { ".ывак",            LV_DANGER, "Обращается к системным настройкам" },
    { "/etc/",            LV_DANGER, "Обращается к системным файлам" },
    { "/boot",            LV_DANGER, "Обращается к загрузочным файлам" },
    { "'pass'",           LV_DANGER, "Обращается к паролю пользователя" },
    { "\"pass\"",         LV_DANGER, "Обращается к паролю пользователя" },
    { "desk.",            LV_WARN,   "Меняет настройки системы" },
    { "fs.remove",        LV_WARN,   "Удаляет файлы" },
    { "fetch(",           LV_WARN,   "Ходит в сеть" },
    { "XMLHttpRequest",   LV_WARN,   "Ходит в сеть" },
    { "WebSocket",        LV_WARN,   "Ходит в сеть" },
    { "atob(",            LV_WARN,   "Раскодирует скрытый текст" },
    { "fromCharCode",     LV_WARN,   "Собирает текст из кодов символов, так часто прячут строки" },
    { "fs.write",         LV_INFO,   "Записывает файлы" },
};

void note(Package& p, int file, int line, int level, const char* what) {
    if (level > p.worst) p.worst = level;
    if (p.nfindings >= MAX_FINDINGS) return;
    Finding& f = p.findings[p.nfindings++];
    f.file = file; f.line = line; f.level = level;
    put(f.what, WHAT_LEN, what, slen(what));
}

bool matchAt(const char* s, const char* e, const char* w) {
    for (; *w; ++w, ++s) if (s >= e || *s != *w) return false;
    return true;
}

void scanLine(Package& p, int file, int line, const char* s, const char* e) {
    if (e - s > LONG_LINE) note(p, file, line, LV_WARN, "Очень длинная строка, так прячут код от чтения");
    for (const Rule& r : RULES) {
        for (const char* c = s; c < e; ++c) {
            if (!matchAt(c, e, r.needle)) continue;
            note(p, file, line, r.level, r.what);
            break;
        }
    }
}

void scanFile(Package& p, int i) {
    const File& f = p.files[i];
    const u8* d = p.data + f.off;
    if (!f.text) {
        if (f.size >= 4 && d[0] == 0x7F && d[1] == 'E' && d[2] == 'L' && d[3] == 'F') note(p, i, 0, LV_DANGER, "Исполняемый файл: его содержимое не прочитать");
        else if (!isImage(f.path)) note(p, i, 0, LV_WARN, "Двоичный файл: содержимое не проверено");
        return;
    }
    const char* s = (const char*)d;
    const char* end = s + f.size;
    int line = 1;
    while (s < end) {
        const char* e = s;
        while (e < end && *e != '\n') ++e;
        scanLine(p, i, line, s, e);
        s = e + 1;
        ++line;
    }
}
}

const char* typeKey(int t) {
    static const char* const K[T_COUNT] = { "app", "theme", "widget", "script" };
    return K[t >= 0 && t < T_COUNT ? t : 0];
}
const char* typeName(int t) {
    static const char* const K[T_COUNT] = { "Приложение", "Тема", "Виджет", "Скрипт" };
    return K[t >= 0 && t < T_COUNT ? t : 0];
}

const char* parse(const u8* d, u32 size, Package& p) {
    p.data = d; p.size = size; p.nfiles = 0; p.nfindings = 0; p.worst = LV_NONE;
    if (size < 8 || size > MAX_SIZE || d[0] != 'Y' || d[1] != 'P' || d[2] != 'A' || d[3] != 'K') return "Это не пакет ЫвакОС.";
    u32 n = rd32(d + 4);
    if (n == 0 || n > (u32)MAX_FILES) return "В пакете слишком много файлов.";
    u32 at = 8;
    int manifest = -1;
    for (u32 i = 0; i < n; ++i) {
        if (size - at < 2) return "Пакет обрезан.";
        u32 pl = (u32)d[at] | (u32)d[at + 1] << 8;
        at += 2;
        if (pl >= (u32)PATH_LEN) return "В пакете слишком длинный путь.";
        if (size - at < pl + 4) return "Пакет обрезан.";
        const char* path = (const char*)d + at;
        if (!safePath(path, (int)pl)) return "В пакете опасный путь к файлу.";
        File& f = p.files[p.nfiles];
        put(f.path, PATH_LEN, path, (int)pl);
        at += pl;
        f.size = rd32(d + at);
        at += 4;
        if (f.size > size - at) return "Пакет обрезан.";
        f.off = at;
        at += f.size;
        f.text = looksText(d + f.off, f.size);
        for (int k = 0; k < p.nfiles; ++k) if (same(p.files[k].path, f.path)) return "В пакете два файла с одним именем.";
        if (same(f.path, "package.ini")) manifest = p.nfiles;
        ++p.nfiles;
    }
    if (manifest < 0) return "В пакете нет описания package.ini.";
    return readManifest((const char*)d + p.files[manifest].off, p.files[manifest].size, p.info);
}

void scan(Package& p) {
    p.nfindings = 0;
    p.worst = LV_NONE;
    if (p.info.wantsDesk) note(p, 0, 0, LV_WARN, "Просит право менять настройки системы");
    if (p.info.type == T_WIDGET || p.info.type == T_SCRIPT) note(p, 0, 0, LV_WARN, "Будет запускаться сам при каждом входе и менять настройки системы");
    for (int i = 0; i < p.nfiles; ++i) scanFile(p, i);
}
}
