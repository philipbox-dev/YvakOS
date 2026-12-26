// ЫвакОС - печать по образцу для команд терминала: %s %d %u %x %c %%, ширина, '-' и '0',
// '*' вместо ширины, l и ll для длинных чисел. Ширина считается в буквах, а не в байтах.

template <typename Put>
void fmtTo(Put&& put, const char* f, __builtin_va_list ap) {
    for (; *f; ++f) {
        if (*f != '%') { int k = 0; while (f[k] && f[k] != '%') ++k; put(f, k); f += k - 1; continue; }
        ++f;
        bool left = false, zero = false, wide = false;
        for (; *f == '-' || *f == '0'; ++f) (*f == '-' ? left : zero) = true;
        int width = 0;
        if (*f == '*') { width = __builtin_va_arg(ap, int); ++f; if (width < 0) { left = true; width = -width; } }
        else while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l') { wide = true; ++f; }
        char num[24]; const char* s = num; int len = 0; bool neg = false;
        switch (*f) {
            case 's': s = __builtin_va_arg(ap, const char*); if (!s) s = ""; len = (int)strlen(s); break;
            case 'c': num[0] = (char)__builtin_va_arg(ap, int); len = 1; break;
            case 'd': case 'u': case 'x': {
                u64 v;
                if (*f == 'd') { i64 q = wide ? __builtin_va_arg(ap, i64) : __builtin_va_arg(ap, int); neg = q < 0; v = neg ? 0 - (u64)q : (u64)q; }
                else v = wide ? __builtin_va_arg(ap, u64) : __builtin_va_arg(ap, u32);
                u64 base = *f == 'x' ? 16 : 10;
                char t[24]; int q = 0;
                do { t[q++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
                if (neg) t[q++] = '-';
                while (q) num[len++] = t[--q];
                break;
            }
            case 0: return;
            default: num[0] = *f; len = 1;
        }
        int cols = 0;
        for (int i = 0; i < len; ++i) if (((u8)s[i] & 0xC0) != 0x80) ++cols;
        if (!left) for (int i = cols; i < width; ++i) put(zero ? "0" : " ", 1);
        put(s, len);
        if (left) for (int i = cols; i < width; ++i) put(" ", 1);
    }
}

void pf(const char* f, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    fmtTo([](const char* s, int n) { prN(s, (u64)n); }, f, ap);
    __builtin_va_end(ap);
}

int sf(char* out, int cap, const char* f, ...) {
    int k = 0;
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    fmtTo([&](const char* s, int n) { for (int i = 0; i < n && k < cap - 1; ++i) out[k++] = s[i]; }, f, ap);
    __builtin_va_end(ap);
    out[k] = 0;
    return k;
}

// Ошибка команды: "имя: что случилось" в поток ошибок, код возврата code.
void fail(int code, const char* f, ...) {
    char m[512]; int k = sf(m, sizeof(m), "%s: ", g_argv[0]);
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    fmtTo([&](const char* s, int n) { for (int i = 0; i < n && k < (int)sizeof(m) - 2; ++i) m[k++] = s[i]; }, f, ap);
    __builtin_va_end(ap);
    m[k++] = '\n'; m[k] = 0;
    prc(term::C_ERROR, m);
    g_status = code;
}

// Размер как в "ls -h" и "df -h": 512, 4,0K, 118M, 1,8G.
void humanStr(u64 n, char* out, u64 base = 1024) {
    static const char U[] = "BKMGTP";
    int u = 0; u64 v = n, rem = 0;
    while (v >= base && u < 5) { rem = v % base; v /= base; ++u; }
    if (!u) { sf(out, 16, "%lu", v); return; }
    // df и ls округляют вверх.
    u64 tenth = (rem * 10 + base - 1) / base;
    if (tenth == 10) { ++v; tenth = 0; }
    if (v < 10) sf(out, 16, "%lu,%lu%c", v, tenth, U[u]);
    else sf(out, 16, "%lu%c", v + (tenth ? 1 : 0), U[u]);
}
