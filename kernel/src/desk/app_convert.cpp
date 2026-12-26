// ЫвакОС - Конвертер: единицы измерения и системы счисления. Слева раздел, справа
// поле ввода с единицей и сразу все пересчёты списком; щелчок по строке - в буфер.
#include "applist.hpp"
#include "../ui/widgets.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
// Единица: множитель к базовой единице раздела. Температура - отдельно, там сдвиг.
struct Unit { const char* name; const char* sym; double k; };
struct Category { const char* name; const char* icon; const Unit* units; int n; };

constexpr Unit LEN[] = {
    { "миллиметр", "мм", 0.001 }, { "сантиметр", "см", 0.01 }, { "метр", "м", 1 }, { "километр", "км", 1000 },
    { "дюйм", "in", 0.0254 }, { "фут", "ft", 0.3048 }, { "ярд", "yd", 0.9144 }, { "миля", "mi", 1609.344 },
    { "морская миля", "nmi", 1852 }, { "вершок", "вершок", 0.04445 }, { "аршин", "аршин", 0.7112 }, { "верста", "верста", 1066.8 },
};
constexpr Unit MASS[] = {
    { "миллиграмм", "мг", 1e-6 }, { "грамм", "г", 0.001 }, { "килограмм", "кг", 1 }, { "центнер", "ц", 100 },
    { "тонна", "т", 1000 }, { "унция", "oz", 0.028349523125 }, { "фунт", "lb", 0.45359237 }, { "пуд", "пуд", 16.380496 },
    { "карат", "кар", 0.0002 },
};
constexpr Unit TEMP[] = { { "Цельсий", "°C", 0 }, { "Фаренгейт", "°F", 1 }, { "Кельвин", "K", 2 } };
constexpr Unit VOL[] = {
    { "миллилитр", "мл", 0.001 }, { "литр", "л", 1 }, { "кубометр", "м³", 1000 }, { "чайная ложка", "ч. л.", 0.005 },
    { "столовая ложка", "ст. л.", 0.015 }, { "стакан", "стакан", 0.25 }, { "галлон США", "gal", 3.785411784 },
    { "пинта США", "pt", 0.473176473 }, { "баррель", "bbl", 158.987294928 }, { "ведро", "ведро", 12.29941 },
};
constexpr Unit AREA[] = {
    { "кв. сантиметр", "см²", 1e-4 }, { "кв. метр", "м²", 1 }, { "сотка", "сотка", 100 }, { "гектар", "га", 1e4 },
    { "кв. километр", "км²", 1e6 }, { "кв. фут", "ft²", 0.09290304 }, { "акр", "акр", 4046.8564224 },
};
constexpr Unit SPEED[] = {
    { "метров в секунду", "м/с", 1 }, { "километров в час", "км/ч", 1 / 3.6 }, { "миль в час", "mph", 0.44704 },
    { "узел", "уз", 1852.0 / 3600 }, { "скорость звука", "Мах", 343 },
};
constexpr Unit DATA[] = {
    { "бит", "бит", 0.125 }, { "байт", "Б", 1 }, { "килобайт", "КБ", 1024 }, { "мегабайт", "МБ", 1048576 },
    { "гигабайт", "ГБ", 1073741824.0 }, { "терабайт", "ТБ", 1099511627776.0 }, { "килобайт (1000)", "kB", 1000 },
    { "мегабайт (1000)", "MB", 1e6 }, { "гигабайт (1000)", "GB", 1e9 },
};
constexpr Unit TIME[] = {
    { "миллисекунда", "мс", 0.001 }, { "секунда", "с", 1 }, { "минута", "мин", 60 }, { "час", "ч", 3600 },
    { "сутки", "сут", 86400 }, { "неделя", "нед", 604800 }, { "год", "год", 31557600 },
};
constexpr Unit PRESS[] = {
    { "паскаль", "Па", 1 }, { "килопаскаль", "кПа", 1000 }, { "бар", "бар", 1e5 }, { "атмосфера", "атм", 101325 },
    { "мм рт. ст.", "мм рт. ст.", 133.322387415 }, { "psi", "psi", 6894.757293168 },
};
constexpr Unit ENERGY[] = {
    { "джоуль", "Дж", 1 }, { "килоджоуль", "кДж", 1000 }, { "калория", "кал", 4.184 }, { "килокалория", "ккал", 4184 },
    { "ватт-час", "Вт·ч", 3600 }, { "киловатт-час", "кВт·ч", 3.6e6 }, { "электронвольт", "эВ", 1.602176634e-19 },
};

#define CAT(a, n, i) { n, i, a, (int)(sizeof(a) / sizeof(a[0])) }
const Category CATS[] = {
    CAT(LEN, "Длина", "scaling"), CAT(MASS, "Масса", "layers"), CAT(TEMP, "Температура", "sun"),
    CAT(VOL, "Объём", "paint-bucket"), CAT(AREA, "Площадь", "square-dashed"), CAT(SPEED, "Скорость", "gauge"),
    CAT(DATA, "Данные", "memory-stick"), CAT(TIME, "Время", "clock"), CAT(PRESS, "Давление", "gauge"),
    CAT(ENERGY, "Энергия", "activity"),
};
constexpr int NCAT = sizeof(CATS) / sizeof(CATS[0]);
constexpr int BASES_CAT = NCAT;           // последний пункт - системы счисления
constexpr int BASES[] = { 2, 8, 10, 16, 36 };
constexpr const char* BASE_NAMES[] = { "двоичная", "восьмеричная", "десятичная", "шестнадцатеричная", "тридцатишестеричная" };

double toBase(int cat, int u, double v) {
    if (cat != 2) return v * CATS[cat].units[u].k;
    return u == 0 ? v : u == 1 ? (v - 32) * 5 / 9 : v - 273.15;        // всё в градусы Цельсия
}
double fromBase(int cat, int u, double v) {
    if (cat != 2) return v / CATS[cat].units[u].k;
    return u == 0 ? v : u == 1 ? v * 9 / 5 + 32 : v + 273.15;
}

double dabs(double v) { return v < 0 ? -v : v; }

// Число в строку: до 10 значащих цифр, пробелы между тысячами, крайние - с порядком.
void fmt(double v, char* out, int cap) {
    int o = 0;
    auto put = [&](char c) { if (o < cap - 1) out[o++] = c; };
    auto puts_ = [&](const char* s) { while (*s) put(*s++); };
    if (v != v) { puts_("не число"); out[o] = 0; return; }
    if (v < 0) { put('-'); v = -v; }
    int e = 0;
    if (v != 0 && (v >= 1e15 || v < 1e-6)) {
        while (v >= 10) { v /= 10; ++e; }
        while (v < 1) { v *= 10; --e; }
    }
    int id = 1; { double m = v; while (m >= 10) { m /= 10; ++id; } }
    int fd = 10 - id; if (fd < 0) fd = 0;
    double half = 0.5; for (int i = 0; i < fd; ++i) half /= 10;
    v += half;
    u64 ip = (u64)v;
    char t[24]; int n = 0;
    do { t[n++] = (char)('0' + ip % 10); ip /= 10; } while (ip && n < 22);
    for (int i = n - 1; i >= 0; --i) { put(t[i]); if (i && i % 3 == 0) put(' '); }
    double fr = v - (double)(u64)v;
    if (fd > 0) {
        char f[24]; int k = 0;
        for (int i = 0; i < fd && i < 20; ++i) { fr *= 10; int d = (int)fr; f[k++] = (char)('0' + d); fr -= d; }
        while (k && f[k - 1] == '0') --k;
        if (k) { put(','); for (int i = 0; i < k; ++i) put(f[i]); }
    }
    if (e) { puts_(" × 10^"); if (e < 0) { put('-'); e = -e; } char q[8]; int m = 0; do { q[m++] = (char)('0' + e % 10); e /= 10; } while (e); while (m) put(q[--m]); }
    out[o] = 0;
}

// Ввод: цифры, запятая или точка, минус, пробелы и порядок "e".
bool parse(const char* s, double& out) {
    double v = 0, scale = 0; bool neg = false, any = false;
    while (*s == ' ') ++s;
    if (*s == '-') { neg = true; ++s; }
    for (; *s && *s != 'e' && *s != 'E'; ++s) {
        if (*s == ' ' || (u8)*s == 0xC2 || (u8)*s == 0xA0) continue;
        if (*s == ',' || *s == '.') { if (scale) return false; scale = 1; continue; }
        if (*s < '0' || *s > '9') return false;
        v = v * 10 + (*s - '0'); any = true;
        if (scale) scale *= 10;
    }
    if (*s == 'e' || *s == 'E') {
        ++s; int en = 0; bool eneg = false;
        if (*s == '-') { eneg = true; ++s; } else if (*s == '+') ++s;
        for (; *s >= '0' && *s <= '9'; ++s) en = en * 10 + (*s - '0');
        for (int i = 0; i < en && i < 300; ++i) v = eneg ? v / 10 : v * 10;
    }
    if (scale) v /= scale;
    out = neg ? -v : v;
    return any;
}

// Целое из строки в системе base. false - не число в ней.
bool parseInt(const char* s, int base, u64& out) {
    u64 v = 0; bool any = false;
    for (; *s; ++s) {
        char c = *s;
        if (c == ' ' || c == '_') continue;
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99;
        if (d >= base) return false;
        v = v * (u64)base + (u64)d; any = true;
    }
    out = v;
    return any;
}
void fmtInt(u64 v, int base, char* out) {
    char t[72]; int n = 0;
    do { int d = (int)(v % (u64)base); t[n++] = (char)(d < 10 ? '0' + d : 'A' + d - 10); v /= (u64)base; } while (v);
    // Двоичную и шестнадцатеричную - группами по 4 знака, так читается легче.
    int o = 0;
    for (int i = n - 1; i >= 0; --i) { out[o++] = t[i]; if (i && i % 4 == 0 && (base == 2 || base == 16)) out[o++] = ' '; }
    out[o] = 0;
}

class Converter : public Form {
public:
    NavList* nav;
    TextField* input;
    Dropdown* unit;
    ListView* list;
    Label* note;
    int cat = 0;
    char rows[24][96];
    char rowSym[24][24];
    int nrows = 0;
    bool ok = true;

    Converter() : Form("Конвертер", 820, 560) {
        minW = 600; minH = 400;
        Converter* self = this;
        nav = add(new NavList());
        for (int i = 0; i < NCAT; ++i) nav->add(CATS[i].name, CATS[i].icon);
        nav->add("Системы счисления", "binary");
        nav->onSelect = [self](int i) { self->setCat(i); };
        input = add(new TextField("Число"));
        input->setText("1");
        input->onChange = [self]() { self->recalc(); };
        unit = add(new Dropdown());
        unit->onChange = [self](int) { self->recalc(); };
        list = add(new ListView());
        list->rowH = 44;
        list->count = [self]() { return self->nrows; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintRow(p, i, r, sel, hov); };
        list->onActivate = [self](int i) { self->copy(i); };
        list->onSelect = [self](int i) { self->copy(i); };
        note = add(new Label("Щелчок по строке - число в буфер обмена.", nullptr));
        note->role = 1;
        setCat(0);
        layout();
        setFocus(input);
    }

    void setCat(int c) {
        cat = c;
        unit->n = 0; unit->selected = 0;
        if (cat == BASES_CAT) for (int i = 0; i < 5; ++i) unit->add(BASE_NAMES[i]);
        else for (int i = 0; i < CATS[cat].n; ++i) unit->add(CATS[cat].units[i].name);
        if (cat == BASES_CAT) unit->selected = 2;
        else if (cat == 0 || cat == 3 || cat == 4) unit->selected = cat == 0 ? 2 : 1;   // метр, литр, кв. метр
        else if (cat == 1) unit->selected = 2;                                      // килограмм
        else if (cat == 6) unit->selected = 3;                                      // мегабайт
        else if (cat == 7) unit->selected = 2;                                      // минута
        unit->invalidate();
        list->reset();
        recalc();
    }

    void recalc() {
        nrows = 0;
        ok = true;
        if (cat == BASES_CAT) {
            u64 v;
            ok = parseInt(input->value(), BASES[unit->selected], v);
            for (int i = 0; i < 5 && ok; ++i) {
                fmtInt(v, BASES[i], rows[nrows]);
                scopy(rowSym[nrows], BASE_NAMES[i], sizeof(rowSym[0]));
                ++nrows;
            }
        } else {
            double v;
            ok = parse(input->value(), v);
            const Category& C = CATS[cat];
            double base = ok ? toBase(cat, unit->selected, v) : 0;
            for (int i = 0; i < C.n && ok; ++i) {
                if (i == unit->selected) continue;
                fmt(fromBase(cat, i, base), rows[nrows], sizeof(rows[0]));
                scopy(rowSym[nrows], C.units[i].sym, sizeof(rowSym[0]));
                ++nrows;
            }
        }
        note->setText(ok ? "Щелчок по строке - число в буфер обмена." : "Не похоже на число в этой системе.");
        list->invalidate();
        invalidate();
    }

    static void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void copy(int i) {
        if (i < 0 || i >= nrows) return;
        // В буфер без пробелов-разделителей: так число вставится куда угодно.
        char t[96]; int o = 0;
        for (const char* s = rows[i]; *s && o < 95; ++s) if (*s != ' ' || cat == BASES_CAT) { if (*s != ' ') t[o++] = *s; }
        t[o] = 0;
        clipboard::set(t, o);
        note->setText("Скопировано.");
    }

    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel || hov) p.fillRound(Rect(r.x + 4, r.y + 2, r.w - 8, r.h - 4), 8, sel ? t.selected : t.hover);
        p.textIn(Rect(r.x + 16, r.y, r.w - 200, r.h), rows[i], fonts().header, t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(r.right() - 190, r.y, 174, r.h), rowSym[i], fonts().body, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    void layout() override {
        int w = clientW(), h = clientH();
        nav->r = Rect(12, 12, 220, h - 24);
        int x = 248, rw = w - x - 16;
        input->r = Rect(x, 16, rw - 236, 44);
        unit->r = Rect(x + rw - 224, 16, 224, 44);
        list->r = Rect(x, 76, rw, h - 76 - 44);
        note->r = Rect(x, h - 38, rw, 28);
        invalidate();
    }
};
}

Window* launchConverter(const char*) {
    Converter* c = new Converter();
    c->centerOn(nullptr);
    wm::add(c, true);
    return c;
}
}
