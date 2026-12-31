// ЫвакОС - расширенный набор команд шелла.

void prN(const char* s, u64 n) {
    // В конвейер и файл байты идут как есть, вместе с нулями: через pr() они обрывались.
    if (g_out && !g_errLine && !g_prMuted) { sinkAdd(g_out, s, n); return; }
    char tmp[257];
    while (n) {
        u64 k = n > 256 ? 256 : n;
        for (u64 i = 0; i < k; ++i) tmp[i] = s[i];
        tmp[k] = 0;
        pr(tmp);
        s += k; n -= k;
    }
}

int colsOf(const char* s) {
    int n = 0;
    for (const u8* p = (const u8*)s; *p; ++p) if ((*p & 0xC0) != 0x80) ++n;
    return n;
}

void prPad(const char* s, int width) {
    pr(s);
    for (int i = colsOf(s); i < width; ++i) pr(" ");
}

void prPadc(u8 color, const char* s, int width) {
    prc(color, s);
    for (int i = colsOf(s); i < width; ++i) pr(" ");
}

void prI64(i64 v) { if (v < 0) { pr("-"); prU64((u64)-v); } else prU64((u64)v); }

void prNum2(int v) { char b[3] = { (char)('0' + v / 10 % 10), (char)('0' + v % 10), 0 }; pr(b); }

void prDate(u32 epoch) {
    rtc::DateTime d = rtc::localFromEpoch(epoch);
    prNum2(d.day); pr("."); prNum2(d.month); pr("."); prNum2(d.year % 100); pr(" ");
    prNum2(d.hour); pr(":"); prNum2(d.minute);
}

void sizeStr(u64 n, char* out) {
    int k = 0;
    auto num = [&](u64 v) { char t[24]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) out[k++] = t[--q]; };
    if (n >= 1024ull * 1024 * 1024) { num(n / (1024ull * 1024 * 1024)); out[k++] = ','; num(n * 10 / (1024ull * 1024 * 1024) % 10); const char* s = " Г"; for (; *s; ++s) out[k++] = *s; }
    else if (n >= 1024ull * 1024) { num(n / (1024ull * 1024)); out[k++] = ','; num(n * 10 / (1024ull * 1024) % 10); const char* s = " М"; for (; *s; ++s) out[k++] = *s; }
    else if (n >= 1024) { num(n / 1024); const char* s = " К"; for (; *s; ++s) out[k++] = *s; }
    else { num(n); const char* s = " б"; for (; *s; ++s) out[k++] = *s; }
    out[k] = 0;
}

bool hasFlag(const char* f) {
    for (int i = 1; i < g_argc; ++i) if (streq(g_argv[i], f)) return true;
    return false;
}

const char* argN(int n) {
    int k = 0;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-n") || streq(g_argv[i], "-name") || streq(g_argv[i], "-type")) {
            if (i + 1 < g_argc && (g_argv[i + 1][0] >= '0' && g_argv[i + 1][0] <= '9')) { ++i; continue; }
            if (!streq(g_argv[i], "-n")) { ++i; continue; }
            continue;
        }
        if (g_argv[i][0] == '-' && g_argv[i][1] && !(g_argv[i][1] >= '0' && g_argv[i][1] <= '9')) continue;
        if (k++ == n) return g_argv[i];
    }
    return nullptr;
}

int toInt(const char* s, int def) {
    if (!s || !*s) return def;
    int sign = 1, v = 0;
    if (*s == '-') { sign = -1; ++s; }
    if (!(*s >= '0' && *s <= '9')) return def;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v * sign;
}

int flagInt(const char* f, int def) {
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], f) && i + 1 < g_argc) return toInt(g_argv[i + 1], def);
        int k = 0; while (f[k] && g_argv[i][k] == f[k]) ++k;
        if (!f[k] && g_argv[i][k] >= '0' && g_argv[i][k] <= '9') return toInt(g_argv[i] + k, def);
    }
    return def;
}

int u8Len(unsigned char c) { if (c < 0x80) return 1; if ((c >> 5) == 6) return 2; if ((c >> 4) == 14) return 3; return 4; }

int dec8(const char* s, u32& cp);

bool globMatch(const char* p, const char* s) {
    if (!*p) return !*s;
    if (*p == '*') { for (;;) { if (globMatch(p + 1, s)) return true; if (!*s) return false; ++s; } }
    if (!*s) return false;
    if (*p == '[') {                             // [abc], [a-z], [!0-9]
        const char* q = p + 1; bool no = *q == '!' || *q == '^', in = false; if (no) ++q;
        u32 c; int n = dec8(s, c);
        const char* first = q;
        while (*q && (*q != ']' || q == first)) {
            u32 a, b; q += dec8(q, a); b = a;
            if (*q == '-' && q[1] && q[1] != ']') { ++q; q += dec8(q, b); }
            if (c >= a && c <= b) in = true;
        }
        if (*q == ']') return in != no && globMatch(q + 1, s + n);
    }
    if (*p == '?') { int n = u8Len((u8)*s); return globMatch(p + 1, s + n); }
    return *p == *s && globMatch(p + 1, s + 1);
}

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}

int dec8(const char* s, u32& cp) {
    const u8* p = (const u8*)s;
    if (p[0] < 0x80) { cp = p[0]; return 1; }
    if ((p[0] >> 5) == 6) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); return 2; }
    if ((p[0] >> 4) == 14) { cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); return 3; }
    cp = p[0]; return 1;
}

int findCi(const char* hay, int hl, const char* nd, bool ci) {
    int nl = 0; while (nd[nl]) ++nl;
    if (!nl) return 0;
    for (int i = 0; i + nl <= hl + 8 && i < hl; ++i) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = dec8(hay + a, ca), nb = dec8(nd + b, cb);
            if (ci ? lowerCp(ca) != lowerCp(cb) : ca != cb) break;
            a += na; b += nb;
        }
        if (b >= nl) return i;
    }
    return -1;
}

u16 curUid();
const char* ownerName(u16 id);
bool canRead(fs::Node* f, const char* who, const char* a);

const char* g_stdin = nullptr;
u64 g_stdinLen = 0;

template <typename Fn>
bool forInputs(int skip, Fn&& fn) {
    bool any = false;
    for (int n = skip;; ++n) {
        const char* a = argN(n);
        if (!a) break;
        fs::Node* f = fs::resolve(a, g_cwd);
        if (!f) { prc(term::C_ERROR, "нет такого файла: "); pr(a); pr("\n"); any = true; continue; }
        if (f->isDir) { prc(term::C_ERROR, "это папка: "); pr(a); pr("\n"); any = true; continue; }
        if (!canRead(f, g_argv[0], a)) { any = true; continue; }
        fn(f->data ? f->data : "", f->size);
        any = true;
    }
    if (!any && g_stdin) { fn(g_stdin, g_stdinLen); any = true; }
    return any;
}

template <typename Fn>
void forLines(const char* d, u64 n, Fn&& fn) {
    u64 i = 0;
    while (i < n) {
        u64 e = i;
        while (e < n && d[e] != '\n') ++e;
        fn(d + i, (int)(e - i));
        i = e + 1;
    }
}

u8 nameColor(fs::Node* c) {
    if (c->isDir) return term::C_INFO;
    int n = 0; while (c->name[n]) ++n;
    auto ends = [&](const char* e) { int m = 0; while (e[m]) ++m; if (m > n) return false; for (int i = 0; i < m; ++i) if (c->name[n - m + i] != e[i]) return false; return true; };
    if (ends(".ys") || ends(".c") || ends(".bin")) return term::C_OK;
    if (ends(".ykt") || ends(".qoi") || ends(".png")) return term::C_WARN;
    if ((c->mode & fs::M_TYPE) == fs::M_CHR || (c->mode & fs::M_TYPE) == fs::M_BLK) return term::C_WARN;
    if (c->mode & 0111) return term::C_OK;
    if (c->flags & fs::NF_SYSTEM) return term::C_DIM;
    return 0;
}

void treeRec(fs::Node* d, char* prefix, int plen, int depth, int& nd, int& nf) {
    if (depth > 12) return;
    fs::Node* kids[256]; int n = 0;
    fs::list(d);
    for (fs::Node* c = d->firstChild; c && n < 256; c = c->nextSibling) if (!(c->flags & fs::NF_HIDDEN) && c->name[0] != '.') kids[n++] = c;
    for (int i = 0; i < n; ++i) {
        bool last = i == n - 1;
        pr(prefix);
        pr(last ? "└── " : "├── ");
        prc(nameColor(kids[i]), kids[i]->name);
        pr("\n");
        if (kids[i]->isDir) {
            ++nd;
            const char* add = last ? "    " : "│   ";
            int al = 0; while (add[al]) ++al;
            if (plen + al < 250) {
                for (int k = 0; k <= al; ++k) prefix[plen + k] = add[k];
                treeRec(kids[i], prefix, plen + al, depth + 1, nd, nf);
                prefix[plen] = 0;
            }
        } else ++nf;
    }
}

void xTree() {
    const char* a = argN(0);
    fs::Node* d = a ? fs::resolve(a, g_cwd) : g_cwd;
    if (!d || !d->isDir) { prc(term::C_ERROR, "tree: нет такой папки\n"); return; }
    char path[128]; fs::pathOf(d, path, sizeof(path));
    prc(term::C_INFO, path); pr("\n");
    char prefix[256]; prefix[0] = 0;
    int nd = 0, nf = 0;
    treeRec(d, prefix, 0, 0, nd, nf);
    pr("\n"); prU64((u64)nd); pr(" папок, "); prU64((u64)nf); pr(" файлов\n");
}

bool splitPath(const char* a, fs::Node*& parent, const char*& name) {
    int len = 0, slash = -1; while (a[len]) { if (a[len] == '/') slash = len; ++len; }
    parent = g_cwd; name = a;
    if (slash >= 0) {
        static char dir[256];
        for (int i = 0; i < slash && i < 255; ++i) dir[i] = a[i];
        dir[slash < 255 ? slash : 255] = 0;
        parent = fs::resolve(slash == 0 ? "/" : dir, g_cwd);
        name = a + slash + 1;
    }
    return parent && parent->isDir && name[0];
}

void xStat() {
    const char* a = argN(0);
    fs::Node* f = a ? fs::resolve(a, g_cwd) : g_cwd;
    if (!f) { prc(term::C_ERROR, "stat: не удалось выполнить stat для '"); prc(term::C_ERROR, a); prc(term::C_ERROR, "': Нет такого файла или каталога\n"); return; }
    char p[256]; fs::pathOf(f, p, sizeof(p));
    char m[11]; fs::modeString(f, m);
    u16 t = f->mode & fs::M_TYPE;
    pr("  Файл: "); pr(p); pr("\n");
    pr("  Размер: "); prU64(f->isDir ? 4096 : fs::sizeOf(f));
    pr("\t"); pr(f->isDir ? "каталог" : t == fs::M_CHR ? "символьное устройство" : t == fs::M_BLK ? "блочное устройство" : fs::sizeOf(f) ? "обычный файл" : "обычный пустой файл");
    if (f->flags & fs::NF_VOLATILE) pr(", только в памяти");
    if (f->flags & fs::NF_EXTERNAL) pr(", на внешнем диске");
    pr("\n");
    char o[8]; int k = 0; u16 pm = f->mode & 07777;
    for (int sh = 9; sh >= 0; sh -= 3) o[k++] = (char)('0' + ((pm >> sh) & 7));
    o[k] = 0;
    pr("Доступ: ("); pr(o); pr("/"); pr(m); pr(")  Uid: ("); prU64(f->uid); pr("/"); pr(ownerName(f->uid));
    pr(")  Gid: ("); prU64(f->gid); pr("/"); pr(ownerName(f->gid)); pr(")\n");
    pr("Изменён: "); prDate(f->mtime); pr("\n");
    pr(" Создан: "); prDate(f->ctime); pr("\n");
}

void findRec(fs::Node* d, const char* pat, bool dirsOnly, bool filesOnly, int& n) {
    fs::list(d);
    for (fs::Node* c = d->firstChild; c && n < 500; c = c->nextSibling) {
        if (c->flags & fs::NF_HIDDEN) continue;
        bool ok = (!pat || globMatch(pat, c->name)) && !(dirsOnly && !c->isDir) && !(filesOnly && c->isDir);
        if (ok) { char p[256]; fs::pathOf(c, p, sizeof(p)); prc(nameColor(c), p); pr("\n"); ++n; }
        if (c->isDir) findRec(c, pat, dirsOnly, filesOnly, n);
    }
}

void xFind() {
    const char* start = nullptr; const char* pat = nullptr;
    bool dirs = false, files = false;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-name") && i + 1 < g_argc) pat = g_argv[++i];
        else if (streq(g_argv[i], "-type") && i + 1 < g_argc) { ++i; dirs = g_argv[i][0] == 'd'; files = g_argv[i][0] == 'f'; }
        else if (!start) start = g_argv[i];
        else if (!pat) pat = g_argv[i];
    }
    fs::Node* d = start ? fs::resolve(start, g_cwd) : g_cwd;
    if (!d || !d->isDir) { prc(term::C_ERROR, "find: нет такой папки\n"); return; }
    int n = 0;
    findRec(d, pat, dirs, files, n);
    if (!n) prc(term::C_DIM, "ничего не найдено\n");
}

void xOpen() {
    const char* a = argN(0);
    if (!a) { pr("open <файл|папка>\n"); return; }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (!f) { prc(term::C_ERROR, "нет такого: "); pr(a); pr("\n"); return; }
    char p[256]; fs::pathOf(f, p, sizeof(p));
    if (!deskapi::openPath(p)) prc(term::C_ERROR, "не получилось открыть\n");
}

void xEdit() {
    const char* a = argN(0);
    if (!a) { deskapi::launch("notepad"); return; }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (!f) {
        fs::Node* parent; const char* name;
        if (!splitPath(a, parent, name) || !(f = fs::createFile(parent, name))) { prc(term::C_ERROR, "не получилось создать файл\n"); return; }
    }
    char p[256]; fs::pathOf(f, p, sizeof(p));
    deskapi::launch("notepad", p);
}

void xCat() {
    bool num = hasFlag("-n");
    int ln = 1;
    bool ok = forInputs(0, [&](const char* d, u64 n) {
        if (!num) { prN(d, n); if (n && d[n - 1] != '\n') pr("\n"); return; }
        forLines(d, n, [&](const char* s, int l) { char b[8]; int k = 0, v = ln++; char t[8]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); for (int i = q; i < 5; ++i) b[k++] = ' '; while (q) b[k++] = t[--q]; b[k] = 0; prc(term::C_DIM, b); pr("  "); prN(s, (u64)l); pr("\n"); });
    });
    if (!ok) pr("cat <файл>...  (или: команда | cat)\n");
}

void xHexdump() {
    const char hx[] = "0123456789abcdef";
    u64 limit = (u64)flagInt("-n", 512);
    forInputs(0, [&](const char* d, u64 n) {
        if (n > limit) n = limit;
        for (u64 off = 0; off < n; off += 16) {
            char line[100]; int k = 0;
            for (int s = 28; s >= 0; s -= 4) line[k++] = hx[(off >> s) & 15];
            line[k] = 0;
            prc(term::C_DIM, line); pr("  ");
            k = 0;
            for (u64 i = 0; i < 16; ++i) {
                if (off + i < n) { u8 c = (u8)d[off + i]; line[k++] = hx[c >> 4]; line[k++] = hx[c & 15]; }
                else { line[k++] = ' '; line[k++] = ' '; }
                line[k++] = ' ';
                if (i == 7) line[k++] = ' ';
            }
            line[k] = 0; pr(line); pr(" ");
            k = 0;
            for (u64 i = 0; i < 16 && off + i < n; ++i) { u8 c = (u8)d[off + i]; line[k++] = (c >= 32 && c < 127) ? (char)c : '.'; }
            line[k] = 0; prc(term::C_INFO, line); pr("\n");
        }
    });
}

void xNl() {
    int ln = 1;
    forInputs(0, [&](const char* d, u64 n) {
        forLines(d, n, [&](const char* s, int l) {
            char b[8]; int k = 0, v = ln++; char t[8]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v);
            for (int i = q; i < 5; ++i) b[k++] = ' '; while (q) b[k++] = t[--q]; b[k] = 0;
            prc(term::C_DIM, b); pr("  "); prN(s, (u64)l); pr("\n");
        });
    });
}

void xTee() {
    const char* a = argN(0);
    if (!a || !g_stdin) { pr("команда | tee <файл>\n"); return; }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (!f) { fs::Node* parent; const char* name; if (splitPath(a, parent, name)) f = fs::createFile(parent, name); }
    if (f && !f->isDir) fs::write(f, g_stdin, g_stdinLen, hasFlag("-a"));
    prN(g_stdin, g_stdinLen);
}

void xDate() {
    rtc::DateTime d = rtc::local();
    pr(rtc::weekdayName(d.weekday)); pr(", ");
    prU64((u64)d.day); pr(" "); pr(rtc::monthName(d.month)); pr(" "); prU64((u64)d.year); pr(", ");
    prNum2(d.hour); pr(":"); prNum2(d.minute); pr(":"); prNum2(d.second);
    int tz = deskapi::tzMinutes();
    pr("  (UTC"); pr(tz >= 0 ? "+" : "-"); prU64((u64)(tz < 0 ? -tz : tz) / 60); if ((tz < 0 ? -tz : tz) % 60) { pr(":"); prNum2((tz < 0 ? -tz : tz) % 60); } pr(")\n");
}

// ntpdate [-q] [сервер]: сверить часы. -q только показать разницу.
void xNtpdate() {
    const char* server = nullptr;
    bool set = true;
    for (int i = 1; i < g_argc; ++i) if (streq(g_argv[i], "-q")) set = false; else server = g_argv[i];
    i64 off = 0;
    const char* who = "";
    if (const char* why = net::ntp::query(server, set, &off, &who)) { prc(term::C_ERROR, "ntpdate: "); prc(term::C_ERROR, why); pr("\n"); g_status = 1; return; }
    u64 a = (u64)(off < 0 ? -off : off);
    pr(who); pr(off < 0 ? ": часы спешили на " : ": часы отставали на ");
    prU64(a / 1000); pr("."); prNum2((int)(a % 1000 / 10)); pr(set ? " с, поправлено\n" : " с\n");
}

void xCal() {
    rtc::DateTime now = rtc::local();
    int m = toInt(argN(0), now.month), y = toInt(argN(1), now.year);
    if (m < 1 || m > 12) m = now.month;
    char hdr[64]; int k = 0;
    const char* mn = rtc::monthNameNom(m);
    for (const char* c = mn; *c; ++c) hdr[k++] = *c;
    hdr[k++] = ' ';
    char yb[8]; int q = 0, yy = y; do { yb[q++] = (char)('0' + yy % 10); yy /= 10; } while (yy); while (q) hdr[k++] = yb[--q];
    hdr[k] = 0;
    int pad = (20 - colsOf(hdr)) / 2; for (int i = 0; i < pad; ++i) pr(" ");
    prc(term::C_BOLD, hdr); pr("\n");
    prc(term::C_DIM, "пн вт ср чт пт "); prc(term::C_ACCENT, "сб вс"); pr("\n");
    int first = (rtc::weekdayOf(y, m, 1) + 6) % 7, days = rtc::daysInMonth(y, m);
    for (int i = 0; i < first; ++i) pr("   ");
    for (int d = 1; d <= days; ++d) {
        int col = (first + d - 1) % 7;
        char b[4] = { (char)(d < 10 ? ' ' : '0' + d / 10), (char)('0' + d % 10), 0, 0 };
        bool today = d == now.day && m == now.month && y == now.year;
        if (today) prc(term::C_ACCENT, b); else if (col >= 5) prc(term::C_WARN, b); else pr(b);
        pr(col == 6 ? "\n" : " ");
    }
    if ((first + days) % 7) pr("\n");
}

void prUptime() {
    u64 s = pit::ticks() / (pit::hz() ? pit::hz() : 1000);
    if (s >= 86400) { prU64(s / 86400); pr(" дн "); }
    if (s >= 3600) { prU64(s / 3600 % 24); pr(" ч "); }
    prU64(s / 60 % 60); pr(" мин "); prU64(s % 60); pr(" с");
}

// uname в нашей оболочке называет Ыдро. Программам Linux Ывакс по-прежнему говорит
// "Linux" (lx/sys.cpp), иначе половина из них решит, что попала не туда.
// Скорость чтения флешек: 16 МБ кусками 64 КБ и 1 МБ. Отчёт о загрузке показал 1 МБ/с на
// флешке USB 3.0, а с неё грузится весь корень Linux.
void xUsbSpeed() {
    constexpr u32 TOTAL = 32768;                         // 16 МБ в секторах
    static const u32 PIECES[] = { 128, 2048 };
    u8* buf = static_cast<u8*>(heap::kmalloc(2048 * 512));
    if (!buf) { pr("нет памяти\n"); return; }
    for (int i = 0; i < yvak::xhci::usbMaxDisks(); ++i) {
        if (!yvak::xhci::usbDiskAt(i) || yvak::xhci::usbDiskBlocks(i) < TOTAL) continue;
        pr(yvak::xhci::usbDiskVendor(i)); pr(" "); pr(yvak::xhci::usbDiskProduct(i)); pr(":\n");
        for (u32 piece : PIECES) {
            u64 t0 = yvak::ui::wm::nowMs();
            bool ok = true;
            for (u32 lba = 0; lba < TOTAL && ok; lba += piece) ok = yvak::xhci::usbDiskRead(i, lba, buf, piece);
            u64 ms = yvak::ui::wm::nowMs() - t0;
            pr("  кусками "); prU64(piece / 2); pr(" КБ: ");
            if (!ok) { pr("ошибка чтения\n"); continue; }
            prU64(ms); pr(" мс, "); prU64(ms ? 16000 / ms : 0); pr(" МБ/с\n");
        }
    }
    heap::kfree(buf);
}

// ЫВАК-667: портит картинку на экране, через 40 секунд она собирается обратно. Esc - сразу.
void xPrank() {
    if (yvak::desk::startPrank()) pr("ЫВАК-667 запущен.\n");
    else pr("ЫВАК-667 уже работает.\n");
}

// Ночной свет из терминала: night [0..100|off]. Удобно проверять без Настроек, и на стенде.
void xNight() {
    if (g_argc > 1) {
        if (streq(g_argv[1], "off") || streq(g_argv[1], "0")) yvak::desk::setCfgInt("display.night", 0);
        else {
            int w = 0;
            for (const char* c = g_argv[1]; *c >= '0' && *c <= '9'; ++c) w = w * 10 + (*c - '0');
            yvak::desk::setCfgInt("display.night", 1);
            yvak::desk::setCfgInt("display.warmth", w > 100 ? 100 : w);
        }
        yvak::desk::applyDisplayPrefs();
    }
    pr("Ночной свет: ");
    if (yvak::desk::cfgInt("display.night", 0)) { pr("тепло "); prU64((u64)yvak::desk::cfgInt("display.warmth", 50)); pr("\n"); }
    else pr("выключен\n");
}

// Раскладка окон: wm [float|tile|monocle|grid]. Выбор сохраняется, как из Настроек.
void xWm() {
    namespace pol = yvak::ui::wmpolicy;
    if (g_argc > 1) {
        pol::Kind k = pol::byId(g_argv[1]);
        if (k == pol::FLOAT && !streq(g_argv[1], "float")) { pr("Не знаю такой раскладки. Есть: float, tile, monocle, grid\n"); return; }
        yvak::ui::wm::setPolicy(k);
        yvak::desk::setCfgInt("wm.policy", (int)k);
    }
    pr("Раскладка окон: "); pr(pol::id(yvak::ui::wm::policy())); pr(" ("); pr(pol::title(yvak::ui::wm::policy())); pr(")\n");
    pr("Есть: float, tile, monocle, grid. Сочетания: Win+Shift+Пробел, Win+F, Win+Enter\n");
}

// Раскладка последнего bench по фазам, в десятых мс на кадр. Ожидание - это флип: карта
// показывает прошлый кадр не раньше гашения луча.
void benchSplitLine(int frames) {
    yvak::ui::wm::BenchSplit b = yvak::ui::wm::benchSplit();
    u64 hz = hw::cpu().tscHz;
    if (!hz || frames < 1) return;
    auto part = [&](const char* name, u64 t) {
        pr(name); u64 d = t * 10000 / hz / (u64)frames; prU64(d / 10); pr(","); prU64(d % 10); pr(" мс");
    };
    pr("На кадр: "); part("ожидание ", b.wait); part(", сборка ", b.compose); part(", вывод ", b.output);
    pr(b.flip ? " (флип включён)\n" : "\n");
    static const char* const PATHS[] = { "", "копировщик карты", "строки целиком", "строки с ночным светом",
                                         "вдвое меньше", "по точке (поворот)", "масштаб по строкам" };
    for (int i = 0; i < yvak::fb::outputCount(); ++i) {
        yvak::fb::PresentStat st = b.outputs[i];
        const yvak::fb::Output* o = yvak::fb::output(i);
        if (!st.calls || !o) continue;
        pr("  экран "); prU64((u64)i + 1); pr(" "); pr(o->name); pr(" ");
        prU64((u64)o->config.width); pr("x"); prU64((u64)o->config.height);
        pr(": "); pr(st.path < 7 ? PATHS[st.path] : "?"); pr(", ");
        part("", st.tsc); pr(" работы всех ядер\n");
    }
}

// Имя процессора без шума производителя: "AMD Ryzen 9 5950X 16-Core Processor" -> "AMD Ryzen 9 5950X",
// "Intel(R) Core(TM) i7-3770K CPU @ 3.50GHz" -> "Intel Core i7-3770K".
void cpuShort(const char* in, char* out, int cap) {
    static const char* const DROP[] = { "(R)", "(TM)", "(tm)", " CPU", " Processor", nullptr };
    int o = 0;
    for (const char* c = in; *c && o < cap - 1;) {
        if (*c == '@') break;
        bool skip = false;
        for (int k = 0; DROP[k]; ++k) {
            int n = (int)strlen(DROP[k]);
            if (!strncmp(c, DROP[k], (u64)n)) { c += n; skip = true; break; }
        }
        if (skip) continue;
        // "16-Core" и подобное убираем словом целиком
        if (*c >= '0' && *c <= '9') {
            const char* e = c; while (*e >= '0' && *e <= '9') ++e;
            if (!strncmp(e, "-Core", 5)) { c = e + 5; continue; }
        }
        if (*c == ' ' && (o == 0 || out[o - 1] == ' ')) { ++c; continue; }
        out[o++] = *c++;
    }
    while (o > 0 && out[o - 1] == ' ') --o;
    out[o] = 0;
}

#include "fetch_art.inc"

// Строка знака: # красным, остальное синим; цвет меняем только на стыках.
void fetchArtRow(const char* row, int width, int split, bool byChar) {
    char run[160]; int n = 0; u8 cur = 0xFF;
    auto flush = [&]() { if (n) { run[n] = 0; pr(run); n = 0; } };
    int k = 0;
    for (; row[k] && k < width; ++k) {
        u8 c = row[k] == ' ' ? cur : byChar ? (row[k] == '#' ? term::C_RED : term::C_BLUE)
                                          : (k < split ? term::C_BLUE : term::C_RED);
        if (c != cur) { flush(); setCol(c); cur = c; }
        run[n++] = row[k];
        if (n == (int)sizeof(run) - 1) flush();
    }
    for (; k < width; ++k) { run[n++] = ' '; if (n == (int)sizeof(run) - 1) flush(); }
    flush();
    setCol(term::C_NORMAL);
}

constexpr int FETCH_INFO_ROWS = 11;
constexpr int FETCH_INFO_W = 46;   // сколько колонок нужно сведениям справа от знака

void fetchInfo(int i) {
    char who[96];
    { int o = 0; for (const char* c = g_login; *c && o < 60; ++c) who[o++] = *c; who[o++] = '@';
      for (const char* h = "ывак"; *h; ++h) who[o++] = *h; who[o] = 0; }
    // Ключи красным знака, а не цветом ошибки: иначе neofetch "падал" с кодом 1.
    auto key = [](const char* k) { prc(term::C_RED, k); pr("  "); };
    auto mib = [](u64 b) { prU64(b / (1024 * 1024)); pr(" МиБ"); };
    switch (i) {
        case 0: prc(term::C_BOLD, who); break;
        case 1: key("ОС     "); pr(YVAK_VERSION_FULL); break;
        case 2: key("Сборка "); pr(yvak::profile::info().name); break;
        case 3: key("Ядро   "); pr(YDRO_VERSION_FULL ", x86-64"); break;
        case 4: key("Работа "); prUptime(); break;
        case 5: {
            key("ЦП     "); const hw::Cpu& c = hw::cpu();
            char nm[64]; cpuShort(c.brand[0] ? c.brand : "x86-64", nm, sizeof(nm)); pr(nm);
            if (c.threads > 1) { pr(" x"); prU64((u64)c.threads); }
            break;
        }
        case 6: {
            key("Видео  "); const hw::Gpu& g = hw::gpu();
            if (g.found && g.vendorName) pr(g.vendorName); else pr("кадровый буфер UEFI");
            pr(", "); prU64((u64)deskapi::screenW()); pr("x"); prU64((u64)deskapi::screenH());
            break;
        }
        case 7: key("Звук   "); pr(audio::deviceName()); break;
        case 8: {
            key("Память "); u64 used = meminfo::used(), tot = pmm::totalBytes();
            int fill = tot ? (int)(used * 10 / tot) : 0;
            for (int k = 0; k < 10; ++k) prc(k < fill ? term::C_ACCENT : term::C_DIM, k < fill ? "■" : "□");
            pr(" "); mib(used); pr(" из "); mib(tot);
            break;
        }
        case 9: {
            key("Диск   ");
            if (fs::mounted()) { pr("YVAK на "); pr(blk::kind()); }
            else pr("нет, файлы только в памяти");
            break;
        }
        case 10: {
            static const u8 PAL[] = { term::C_NORMAL, term::C_ACCENT, term::C_DIM, term::C_OK, term::C_WARN,
                                      term::C_INFO, term::C_BOLD, term::C_RED, term::C_BLUE };
            for (u8 c : PAL) { setCol(c); pr("▄▄▄"); }
            setCol(term::C_NORMAL);
            break;
        }
    }
}

// neofetch: слева знак Ы с шестерёнкой символами, справа сведения. Узкое окно -
// знак сверху, сведения под ним. neofetch -w (или "надпись") - большая надпись ЫвакОС.
void xFetch() {
    bool word = g_argc > 1 && (streq(g_argv[1], "-w") || streq(g_argv[1], "надпись"));
    int cols = term::cols();
    pr("\n");
    if (word) {
        if (cols < FETCH_WORD_W + 2) {
            prc(term::C_DIM, "Надпись шириной "); prU64(FETCH_WORD_W);
            prc(term::C_DIM, " колонок, в окне сейчас "); prU64((u64)cols); prc(term::C_DIM, ". Разверните окно или уменьшите шрифт (Ctrl+-).\n\n");
        } else {
            for (int r = 0; r < FETCH_WORD_H; ++r) { pr("  "); fetchArtRow(FETCH_WORD[r], FETCH_WORD_W, FETCH_WORD_SPLIT, false); pr("\n"); }
            pr("\n");
        }
        for (int i = 0; i < FETCH_INFO_ROWS; ++i) { pr("  "); fetchInfo(i); pr("\n"); }
        pr("\n");
        return;
    }
    bool side = cols >= 2 + FETCH_MARK_W + 3 + FETCH_INFO_W;
    if (side) {
        int top = (FETCH_MARK_H - FETCH_INFO_ROWS) / 2;
        for (int r = 0; r < FETCH_MARK_H; ++r) {
            pr("  "); fetchArtRow(FETCH_MARK[r], FETCH_MARK_W, 0, true); pr("   ");
            if (r >= top && r < top + FETCH_INFO_ROWS) fetchInfo(r - top);
            pr("\n");
        }
    } else {
        if (cols >= FETCH_MARK_W + 2)
            for (int r = 0; r < FETCH_MARK_H; ++r) { pr("  "); fetchArtRow(FETCH_MARK[r], FETCH_MARK_W, 0, true); pr("\n"); }
        pr("\n");
        for (int i = 0; i < FETCH_INFO_ROWS; ++i) { pr("  "); fetchInfo(i); pr("\n"); }
    }
    pr("\n");
}

void xCpuinfo() {
    const hw::Cpu& c = hw::cpu();
    prc(term::C_BOLD, "Модель:     "); pr(c.brand[0] ? c.brand : "?"); pr("\n");
    prc(term::C_BOLD, "Вендор:     "); pr(c.vendor); pr("\n");
    prc(term::C_BOLD, "Ядер/потоков: "); prU64((u64)c.cores); pr(" / "); prU64((u64)c.threads); pr("\n");
    prc(term::C_BOLD, "Семейство:  "); prU64(c.family); pr(", модель "); prU64(c.model); pr(", степпинг "); prU64(c.stepping); pr("\n");
    prc(term::C_BOLD, "TSC:        "); prU64(c.tscHz / 1000000); pr(" МГц"); if (c.invariantTsc) pr(" (инвариантный)"); pr("\n");
    prc(term::C_BOLD, "Кэш:        L1d "); prU64(c.l1d); pr(" К, L1i "); prU64(c.l1i); pr(" К, L2 "); prU64(c.l2); pr(" К, L3 "); prU64(c.l3); pr(" К\n");
    prc(term::C_BOLD, "Флаги:      ");
    struct F { bool on; const char* n; } fl[] = { { c.sse, "sse" }, { c.sse2, "sse2" }, { c.sse42, "sse4.2" }, { c.avx, "avx" }, { c.avx2, "avx2" },
        { c.avx512, "avx512" }, { c.aes, "aes" }, { c.sha, "sha" }, { c.rdrand, "rdrand" }, { c.htt, "htt" }, { c.hypervisor, "hypervisor" } };
    for (auto& f : fl) if (f.on) { pr(f.n); pr(" "); }
    pr("\n");
    if (c.hypervisor) { prc(term::C_BOLD, "Гипервизор: "); pr(c.hvVendor); pr("\n"); }
}

void xSensors() {
    hw::sample();
    const hw::Live& l = hw::live();
    prc(term::C_BOLD, "Загрузка ЦП:  "); prU64(l.loadPct); pr(" %\n");
    prc(term::C_BOLD, "Частота:      "); if (l.effHz) { prU64(l.effHz / 1000000); pr(" МГц\n"); } else pr("недоступна\n");
    prc(term::C_BOLD, "Температура:  "); if (l.tempC > -273) { prI64(l.tempC); pr(" °C\n"); } else pr("недоступна (нужен AMD 17h+ на железе)\n");
    prc(term::C_BOLD, "IPC:          "); prU64(l.ipcX100 / 100); pr("."); prNum2((int)(l.ipcX100 % 100)); pr("\n");
}

const char* pciClass(u8 c, u8 s) {
    switch (c) {
        case 0x01: return s == 0x06 ? "SATA (AHCI)" : s == 0x08 ? "NVMe" : s == 0x01 ? "IDE" : "накопитель";
        case 0x02: return "сеть";
        case 0x03: return "видео";
        case 0x04: return s == 0x03 ? "звук (HDA)" : "мультимедиа";
        case 0x06: return s == 0x00 ? "хост-мост" : s == 0x01 ? "ISA-мост" : s == 0x04 ? "PCI-мост" : "мост";
        case 0x0C: return s == 0x03 ? "USB" : s == 0x05 ? "SMBus" : "шина";
        case 0x08: return "системное";
        default: return "прочее";
    }
}

void prHex(u64 v, int digits) {
    const char hx[] = "0123456789abcdef";
    char b[20];
    for (int i = 0; i < digits; ++i) b[i] = hx[(v >> ((digits - 1 - i) * 4)) & 15];
    b[digits] = 0;
    pr(b);
}

void gpuCard(const nvidia::Info& c) {
    prHex(c.pci.bus, 2); pr(":"); prHex(c.pci.slot, 2); pr("."); prHex(c.pci.func, 1);
    pr("  "); prHex(c.pci.vendor, 4); pr(":"); prHex(c.pci.device, 4); pr("\n");
    pr("  BAR0 "); prHex(c.bar0, 12); pr("  BAR1 "); prHex(c.bar1, 12); pr("  BAR3 "); prHex(c.bar3, 12); pr("\n");
    if (!c.memoryDecode) { pr("  память карты закрыта, регистры не читаю\n"); return; }
    pr("  BOOT_0 "); prHex(c.boot0, 8); pr("  BOOT_42 "); prHex(c.boot42, 8); pr("\n");
    if (!c.mmioOk) { pr("  карта не отвечает на чтение регистров\n"); return; }
    const char* chip = nvidia::chipName(c.chip.chipset);
    const char* family = nvidia::familyName(c.chip.chipset);
    pr("  чип "); pr(chip ? chip : "неизвестный");
    if (family) { pr(", "); pr(family); }
    pr(", ревизия "); prHex(c.chip.revision, 2); pr("\n");
    pr("  VBIOS: ");
    if (c.rom.valid) { prHex(c.rom.vendor, 4); pr(":"); prHex(c.rom.device, 4); pr(", образ 0x"); prHex(c.rom.imageBytes, 6); pr(" байт\n"); }
    else pr("заголовок не прочитан\n");
    pr(nvidia::needsGsp(c.chip.chipset) ? "  дисплей ведёт прошивка GSP, её загрузка следующий шаг\n" : "  карта старше GSP\n");
}

void gpuFwsec(const u8* rom, u32 len, const nvidia::RomLayout& layout) {
    nvidia::FwsecInfo f = nvidia::findFwsec(rom, len, layout);
    if (!f.found) { pr("  FWSEC: "); pr(f.problem); pr("\n"); return; }
    pr("  FWSEC: дескриптор v"); prHex(f.descriptorVersion, 1); pr(", размер 0x"); prHex(f.descriptorSize, 4);
    pr(", адрес 0x"); prHex(f.ucodeOffset, 6); pr("\n");
    pr("  IMEM 0x"); prHex(f.imemSize, 6); pr("  DMEM 0x"); prHex(f.dmemSize, 6);
    pr("  образ 0x"); prHex(f.storedSize, 6); pr("\n");
    pr("  ucode 0x"); prHex(f.ucodeId, 2); pr(", подписей 0x"); prHex(f.signatureCount, 2); pr("\n");
}

// Журнал карты сразу на диск. Дом на разделе данных пишется в том напрямую, а fs::sync
// перезаписывает весь снимок YVAK: на каждую строку журнала FWSEC это было 40 полных
// записей снимка за три секунды загрузки через тот же поток USB.
void syncUnlessOnVolume(fs::Node* n) {
    if (!n || !(n->flags & fs::NF_EXTERNAL)) fs::sync();
}

void gpuSaveRom(const u8* rom, u32 len) {
    char path[128];
    int k = 0;
    for (const char* c = shell::userHome(); *c && k < 100; ++c) path[k++] = *c;
    for (const char* c = "/vbios.rom"; *c; ++c) path[k++] = *c;
    path[k] = 0;
    const char* data = reinterpret_cast<const char*>(rom);
    fs::Node* old = fs::resolve(path, nullptr);
    fs::Node* saved = old ? (fs::write(old, data, len, false) ? old : nullptr) : fs::writePath(path, data, len);
    bool ok = saved != nullptr;
    if (ok) syncUnlessOnVolume(saved);
    pr(ok ? "  сохранено: " : "  не удалось сохранить: "); pr(path); pr("\n");
}

void gpuPlan(const nvidia::Info& card) {
    constexpr u32 ROM_CAP = 0x100000;
    constexpr u32 ENGINE_GSP = 0x400;
    u8* rom = static_cast<u8*>(heap::kmalloc(ROM_CAP));
    if (!rom) { pr("  не хватило памяти под VBIOS\n"); return; }
    nvidia::RomLayout layout;
    u32 len = nvidia::readVbios(card, rom, ROM_CAP, layout);
    nvidia::FwsecInfo f = nvidia::findFwsec(rom, len, layout);
    nvidia::CardState s = nvidia::decodeState(nvidia::readState(card));
    u32 fuse = f.found ? nvidia::readGspFuse(card, f.ucodeId) : 0;
    pr("  сухой прогон, в карту ничего не пишется\n");
    pr("  движок 0x"); prHex(f.engineMask, 4); pr(f.engineMask == ENGINE_GSP ? " (GSP)" : " (не GSP)");
    pr(", версии подписей 0x"); prHex(f.signatureVersions, 4); pr("\n");
    pr("  предохранитель "); prHex(fuse, 8); pr("\n");
    u64 fbBytes = nvidia::usableFbBytes(card.chip.chipset, s);
    nvidia::FwsecPlan p = nvidia::planFwsec(rom, len, f, fuse, fbBytes, nvidia::vgaWorkspaceBase(fbBytes, s));
    heap::kfree(rom);
    if (!p.ok) { pr("  план не сложился: "); pr(p.problem); pr("\n"); return; }
    pr("  версия "); prHex(p.fuseVersion, 1); pr(", подпись "); prHex(p.signatureIndex, 1);
    pr(" в ROM 0x"); prHex(p.signatureRomOffset, 6); pr(", вставить в код 0x"); prHex(p.signaturePatch, 6); pr("\n");
    pr("  DMAP 0x"); prHex(p.mapperOffset, 6); pr(", команда 0x"); prHex(p.commandOffset, 6);
    pr(", буфер 0x"); prHex(p.commandSize, 4); pr("\n");
    pr("  память от верха 0x"); prHex(nvidia::usableFbBytes(card.chip.chipset, s), 10); pr("\n");
    pr("  VGA 0x"); prHex(p.vgaBase, 10); pr(", FRTS 0x"); prHex(p.frtsAddr, 10);
    pr(", размер 0x"); prHex(p.frtsSize, 6); pr("\n");
    pr(s.gfwDone && !s.wpr2Set ? "  карта готова к запуску FWSEC\n" : "  карта НЕ готова: GFW или WPR2\n");
}

// Журнал пишется на диск сразу: если карта зависнет, он прочитается после выключения.
constexpr int FWSEC_LOG_CAP = 16384;
char g_fwsecLog[FWSEC_LOG_CAP];
int g_fwsecLogLen = 0;
// Куда пишет журнал: у таблицы движков свой файл, чтобы не затирать журнал второго монитора.
const char* g_fwsecLogName = "/fwsec.log";

void fwsecLog(const char* line) {
    pr("  "); pr(line); pr("\n");
    // И в журнал ядра: оттуда строка попадёт в постоянный журнал загрузки.
    klog::f("gpu: %s\n", line);
    for (const char* c = line; *c && g_fwsecLogLen < FWSEC_LOG_CAP - 2; ++c) g_fwsecLog[g_fwsecLogLen++] = *c;
    if (g_fwsecLogLen < FWSEC_LOG_CAP) g_fwsecLog[g_fwsecLogLen++] = '\n';
    // До входа дома ещё нет, и файл ложился в корень: каждая строка переписывала весь
    // снимок системы (200 записей за загрузку). Тогда пишу к постоянному журналу на
    // разделе данных. Снимок тут не сбрасываю: строки уже в журнале ядра.
    const char* home = shell::userHome();
    if (!home[0]) home = "/home/.journal";
    char path[128];
    int k = 0;
    for (const char* c = home; *c && k < 100; ++c) path[k++] = *c;
    for (const char* c = g_fwsecLogName; *c && k < 126; ++c) path[k++] = *c;
    path[k] = 0;
    fs::Node* old = fs::resolve(path, nullptr);
    if (old) fs::write(old, g_fwsecLog, (u64)g_fwsecLogLen, false);
    else fs::writePath(path, g_fwsecLog, (u64)g_fwsecLogLen);
}

void gpuFwsecReport(const nvidia::FwsecRun& r) {
    pr("  MBOX "); prHex(r.mailbox0, 8); pr(" "); prHex(r.mailbox1, 8); pr(", CPUCTL "); prHex(r.cpuctl, 8);
    pr(", FRTS до запуска "); prHex(r.frtsErrorBefore, 4); pr(", после "); prHex(r.frtsError, 4); pr("\n");
    pr("  WPR2 "); prHex(r.wpr2Lo, 8); pr(" "); prHex(r.wpr2Hi, 8); pr("\n");
    fwsecLog(r.ok ? "итог: FWSEC отработал, WPR2 создана" : "итог: ошибка");
    if (r.problem) fwsecLog(r.problem);
}

void gpuFwsec(const nvidia::Info& card) {
    constexpr u32 ROM_CAP = 0x100000;
    u8* rom = static_cast<u8*>(heap::kmalloc(ROM_CAP));
    if (!rom) { pr("  не хватило памяти под VBIOS\n"); return; }
    nvidia::RomLayout layout;
    u32 len = nvidia::readVbios(card, rom, ROM_CAP, layout);
    nvidia::FwsecInfo f = nvidia::findFwsec(rom, len, layout);
    nvidia::CardState s = nvidia::decodeState(nvidia::readState(card));
    u64 fbBytes = nvidia::usableFbBytes(card.chip.chipset, s);
    nvidia::FwsecPlan p = nvidia::planFwsec(rom, len, f, f.found ? nvidia::readGspFuse(card, f.ucodeId) : 0, fbBytes, nvidia::vgaWorkspaceBase(fbBytes, s));
    if (!p.ok) { pr("  план не сложился: "); pr(p.problem); pr("\n"); heap::kfree(rom); return; }
    u32 total = f.imemSize + f.dmemSize;
    u8* image = static_cast<u8*>(heap::kmalloc(total));
    if (!image) { pr("  не хватило памяти под код\n"); heap::kfree(rom); return; }
    nvidia::buildFwsecImage(rom, f, p, image);
    heap::kfree(rom);
    fwsecLog("FWSEC: начало");
    nvidia::FwsecRun r = nvidia::runFwsec(card, f, p, image, fwsecLog);
    heap::kfree(image);
    gpuFwsecReport(r);
}

// Своя копия в ~/nvidia важнее (для проверки других версий), иначе - прошивка с раздела
// EFI, её кладёт сборка (tools/nvfw.sh): общий GSP и загрузчики под каждый чип.
u16 g_fwChipset = 0;   // для какой карты искать загрузчики
const u8* gpuFwFromEsp(const char* name, u64& size) {
    struct Cached { char path[64]; const u8* data; u64 size; };
    static Cached cache[4];
    char path[64];
    int k = 0;
    auto add = [&](const char* s) { while (*s && k < 62) path[k++] = *s++; };
    add("firmware/nvidia/");
    if (!strncmp(name, "gsp-", 4)) add(name);
    else {
        const char* chip = nvidia::chipName(g_fwChipset);
        if (!chip) { pr(": чип неизвестен, прошивки нет\n"); return nullptr; }
        for (const char* c = chip; *c && k < 62; ++c) path[k++] = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
        add("/"); add(name);
    }
    path[k] = 0;
    for (const Cached& c : cache)
        if (c.data && !strcmp(c.path, path)) { size = c.size; pr(": с раздела EFI\n"); return c.data; }
    u8* d = mount::loadBootEsp(path, size);
    if (!d) { pr(": нет ни в ~/nvidia, ни на разделе EFI\n"); return nullptr; }
    for (Cached& c : cache) {
        if (c.data) continue;
        memcpy(c.path, path, (u64)k + 1); c.data = d; c.size = size;
        break;
    }
    pr(": с раздела EFI, 0x"); prHex(size, 8); pr(" байт\n");
    return d;
}

const u8* gpuFwFile(const char* name, u64& size) {
    char path[160];
    int k = 0;
    for (const char* c = shell::userHome(); *c && k < 100; ++c) path[k++] = *c;
    for (const char* c = "/nvidia/"; *c; ++c) path[k++] = *c;
    for (const char* c = name; *c && k < 150; ++c) path[k++] = *c;
    path[k] = 0;
    pr("  "); pr(name);
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f) return gpuFwFromEsp(name, size);
    if (!f->data && f->ext) fs::load(f);
    if (!f->data) { pr(": не прочитался\n"); return nullptr; }
    size = f->size;
    pr(": 0x"); prHex(size, 8); pr(" байт\n");
    return reinterpret_cast<const u8*>(f->data);
}

void gpuFwBooter(const nvidia::Info& card) {
    g_fwChipset = card.chip.chipset;
    u64 size = 0;
    const u8* d = gpuFwFile("booter_load-570.144.bin", size);
    if (!d) return;
    nvidia::BooterInfo b = nvidia::parseBooter(d, size);
    if (b.problem) { pr("    "); pr(b.problem); pr("\n"); return; }
    u32 fuse = nvidia::readSec2Fuse(card, (u8)b.ucodeId);
    u32 version = nvidia::fuseVersionOf(fuse);
    int index = nvidia::booterSignatureIndex(b, version);
    pr("    IMEM 0x"); prHex(b.imemSize, 6); pr(", DMEM 0x"); prHex(b.dmemSize, 6);
    pr(", подписей "); prHex(b.signatureCount, 1); pr("\n");
    pr("    предохранитель SEC2 "); prHex(fuse, 8); pr(", версия "); prHex(version, 1);
    if (index < 0) pr(", подписи нет\n");
    else { pr(", подпись "); prHex((u32)index, 1); pr("\n"); }
}

void gpuFwGsp() {
    u64 size = 0;
    const u8* d = gpuFwFile("gsp-570.144.bin", size);
    if (!d) return;
    nvidia::ElfSection image = nvidia::findElfSection(d, size, ".fwimage");
    nvidia::ElfSection sig = nvidia::findElfSection(d, size, ".fwsignature_ad10x");
    pr(image.found ? "    образ 0x" : "    нет .fwimage "); prHex(image.size, 8);
    pr(sig.found ? ", подпись 0x" : ", нет подписи Ada "); prHex(sig.size, 4); pr("\n");
}

void gpuFw(const nvidia::Info& card) {
    g_fwChipset = card.chip.chipset;
    pr("  прошивка 570.144 из ~/nvidia или с раздела EFI, карта не трогается\n");
    gpuFwBooter(card);
    u64 size = 0;
    const u8* d = gpuFwFile("bootloader-570.144.bin", size);
    if (d) {
        nvidia::RiscvInfo v = nvidia::parseBootloader(d, size);
        if (v.problem) { pr("    "); pr(v.problem); pr("\n"); }
        else { pr("    версия 0x"); prHex(v.appVersion, 8); pr(", код монитора 0x"); prHex(v.monitorCodeSize, 6); pr("\n"); }
    }
    gpuFwGsp();
}

void gpuRange(const char* name, const nvidia::FbRange& r) {
    pr("    "); pr(name); pr(" 0x"); prHex(r.start, 10); pr(" - 0x"); prHex(r.end, 10); pr("\n");
}

void gpuSaveLog(const char* name, const u8* data, u64 size) {
    char path[128];
    int k = 0;
    for (const char* c = shell::userHome(); *c && k < 100; ++c) path[k++] = *c;
    for (const char* c = name; *c && k < 126; ++c) path[k++] = *c;
    path[k] = 0;
    fs::Node* old = fs::resolve(path, nullptr);
    if (old) fs::write(old, reinterpret_cast<const char*>(data), size, false);
    else fs::writePath(path, reinterpret_cast<const char*>(data), size);
}

void gpuGspReport(const nvidia::GspRun& r) {
    pr("  SEC2 MBOX "); prHex(r.sec2Mailbox0, 8); pr(" "); prHex(r.sec2Mailbox1, 8);
    pr(", RISC-V "); prHex(r.riscvCpuctl, 8); pr(", этап 3 "); prHex(r.bootStage3, 8); pr("\n");
    fwsecLog(r.ok ? "итог: GSP отвечает" : "итог: ошибка");
    if (r.problem) fwsecLog(r.problem);
    if (r.ok) { pr("  карта: "); pr(r.name); pr("\n"); fwsecLog(r.name); }
}

void gpuGspSaveLogs() {
    nvidia::GspLogs l = nvidia::gspLogs();
    gpuSaveLog("/gsp-loginit.bin", l.init, l.size);
    gpuSaveLog("/gsp-logintr.bin", l.intr, l.size);
    gpuSaveLog("/gsp-logrm.bin", l.rm, l.size);
    fs::sync();
}

// Читает файлы и считает раскладку, карта в это время только читается.
bool gpuGspPrepare(const nvidia::Info& card, nvidia::FbLayout& l) {
    g_fwChipset = card.chip.chipset;
    nvidia::GspFiles f;
    f.booter = gpuFwFile("booter_load-570.144.bin", f.booterSize);
    f.bootloader = gpuFwFile("bootloader-570.144.bin", f.bootloaderSize);
    f.gsp = gpuFwFile("gsp-570.144.bin", f.gspSize);
    if (!f.booter || !f.bootloader || !f.gsp) return false;
    nvidia::CardState s = nvidia::decodeState(nvidia::readState(card));
    nvidia::RiscvInfo v = nvidia::parseBootloader(f.bootloader, f.bootloaderSize);
    nvidia::ElfSection fw = nvidia::findElfSection(f.gsp, f.gspSize, ".fwimage");
    u64 fbSize = nvidia::usableFbBytes(card.chip.chipset, s);
    if (v.problem || !fw.found || fbSize < (1ull << 30)) { pr("  файлы или память карты не разобрались\n"); return false; }
    l = nvidia::computeFbLayout(fbSize, nvidia::vgaWorkspaceBase(fbSize, s), v.dataSize, fw.size);
    pr("  собираю память для GSP, это занимает несколько секунд\n");
    const char* problem = nvidia::gspPrepare(card, f, l);
    if (problem) { pr("  подготовка не удалась: "); pr(problem); pr("\n"); return false; }
    return true;
}

// WPR2 ставит FWSEC. Если она уже стоит с прошлой команды, повторять его нельзя.
bool gpuGspWpr2(const nvidia::Info& card, const nvidia::FbLayout& l) {
    nvidia::CardState s = nvidia::decodeState(nvidia::readState(card));
    if (!s.wpr2Set) {
        gpuFwsec(card);
        s = nvidia::decodeState(nvidia::readState(card));
    }
    if (s.wpr2Set && s.wpr2Lo == l.frts.start) return true;
    fwsecLog("WPR2 нет или она не на месте, GSP не запускаю");
    return false;
}

void gpuGsp(const nvidia::Info& card, bool go) {
    nvidia::FbLayout l;
    if (nvidia::gspAlreadyRunning(card)) { pr("  GSP уже запущен, нужно выключить компьютер\n"); return; }
    if (!gpuGspPrepare(card, l)) return;
    pr("  подготовка прошла, в карту ничего не записано\n");
    if (!go) { pr("  запуск: gpu gsp yes\n"); return; }
    g_fwsecLogLen = 0;
    fwsecLog("GSP: начало");
    nvidia::gspEarlySetup(card);
    if (!gpuGspWpr2(card, l)) return;
    nvidia::gspDisplayProbe(card, fwsecLog, "кадр до запуска GSP");
    gpuGspReport(nvidia::gspBoot(card, fwsecLog));
    gpuGspSaveLogs();
    nvidia::gspDisplayProbe(card, fwsecLog, "кадр сразу после запуска");
    nvidia::gspWatch(fwsecLog);
    nvidia::gspDisplayProbe(card, fwsecLog, "кадр через 10 секунд");
    gpuGspSaveLogs();
    pr("  журналы: ~/fwsec.log и ~/gsp-log*.bin\n");
}

// Тот же путь, что gpu gsp yes и gpu second yes, но без десяти секунд наблюдения.
const char* gpuBringUp(const nvidia::Info& card) {
    if (!nvidia::driverSupports(card.chip.chipset)) return "Эта видеокарта старше RTX 40, драйвер её пока не поднимает";
    nvidia::FbLayout l;
    if (!nvidia::gspAlreadyRunning(card)) {
        if (!gpuGspPrepare(card, l)) return "Прошивка не готова: нужны файлы в ~/nvidia";
        g_fwsecLogLen = 0;
        fwsecLog("GSP: запуск из настроек");
        nvidia::gspEarlySetup(card);
        if (!gpuGspWpr2(card, l)) return "Карта не готова. Выключите компьютер полностью и попробуйте снова";
        nvidia::GspRun r = nvidia::gspBoot(card, fwsecLog);
        gpuGspReport(r);
        gpuGspSaveLogs();
        if (!r.ok) return r.problem;
    }
    nvidia::SecondScreen s = nvidia::gspSecondScreen(card, fwsecLog);
    fwsecLog(s.ok ? "итог: второй монитор включён" : "итог: второй монитор не включился");
    if (s.problem) fwsecLog(s.problem);
    gpuGspSaveLogs();
    return s.problem;
}

void gpuOutputLine(const nvidia::GspOutput& o) {
    pr("  выход 0x"); prHex(o.displayId, 4);
    pr(o.displayPort ? ": DisplayPort" : ": HDMI/DVI");
    pr(", разъём 0x"); prHex(o.connector, 2);
    pr(o.connected ? ", подключён" : ", пусто");
    if (o.litByVbios) pr(", зажжён прошивкой");
    if (o.head >= 0) { pr(", головка "); prHex((u32)o.head, 1); }
    pr("\n");
    if (!o.connected) return;
    if (o.edidRead) {
        pr("    монитор "); pr(o.name[0] ? o.name : "без имени");
        pr(", режим 0x"); prHex(o.width, 4); pr(" на 0x"); prHex(o.height, 4); pr("\n");
    } else pr("    EDID через GSP не прочитался\n");
}

void gpuOutputs(const nvidia::Info& card) {
    nvidia::GspDisplay d = nvidia::gspDisplay(card, fwsecLog);
    if (d.problem) { pr("  опрос не удался: "); pr(d.problem); pr("\n"); fwsecLog(d.problem); }
    pr("  головок "); prHex(d.heads, 1); pr(", маска "); prHex(d.headMask, 2);
    pr(", выходов "); prHex((u32)d.count, 1); pr(", подключены "); prHex(d.connected, 4); pr("\n");
    for (int i = 0; i < d.count; ++i) gpuOutputLine(d.outputs[i]);
    if (!d.problem) fwsecLog("опрос выходов закончен");
    gpuGspSaveLogs();
}

void gpuSecond(const nvidia::Info& card) {
    nvidia::SecondScreen s = nvidia::gspSecondScreen(card, fwsecLog);
    if (s.ok) {
        fwsecLog("итог: второй монитор включён");
        pr("  второй экран 0x"); prHex(s.width, 4); pr(" на 0x"); prHex(s.height, 4); pr("\n");
    } else {
        fwsecLog("итог: второй монитор не включился");
        if (s.problem) fwsecLog(s.problem);
    }
    gpuGspSaveLogs();
    nvidia::gspWatch(fwsecLog);
    gpuGspSaveLogs();
}

// Шаг к каналу копирования: на каком runlist'е живёт каждый движок. Только чтение.
void gpuEngines(const nvidia::Info& card) {
    constexpr int MAX_ENGINES = 64;
    static nvidia::FifoEngine list[MAX_ENGINES];
    g_fwsecLogName = "/nvidia-движки.log";
    g_fwsecLogLen = 0;
    const char* problem = nullptr;
    int n = nvidia::gspEngines(card, list, MAX_ENGINES, problem, fwsecLog);
    char line[200];
    for (int i = 0; i < n; ++i) {
        const nvidia::FifoEngine& e = list[i];
        int k = 0;
        auto put = [&](const char* t) { for (; *t && k < 190; ++t) line[k++] = *t; };
        auto hex = [&](u32 v) { const char* h = "0123456789abcdef"; bool on = false; for (int sh = 28; sh >= 0; sh -= 4) { u32 d = (v >> sh) & 15; on = on || d || !sh; if (on && k < 190) line[k++] = h[d]; } };
        put(e.name[0] ? e.name : "?");
        put(":");
        for (int d = 0; d < nvidia::FIFO_ENGINE_DATA; ++d) { put(" "); hex(e.data[d]); }
        put(" pbdma");
        for (u32 p = 0; p < e.pbdmas; ++p) { put(" "); hex(e.pbdma[p]); }
        line[k] = 0;
        fwsecLog(line);
    }
    if (problem) fwsecLog(problem);
    else if (!n) fwsecLog("таблица движков пустая");
    g_fwsecLogName = "/fwsec.log";
    pr("  журнал: ~/nvidia-движки.log\n");
}

// Г1: канал GPFIFO на копировщике. Пишет в карту, поэтому только по "gpu chan".
void gpuChan(const nvidia::Info& card) {
    g_fwsecLogName = "/nvidia-канал.log";
    g_fwsecLogLen = 0;
    nvidia::ChanTest r = nvidia::gspChannelTest(card, fwsecLog);
    if (r.ok) fwsecLog("итог: канал живой, оба семафора дошли");
    else {
        fwsecLog("итог: канал не заработал");
        if (r.problem) fwsecLog(r.problem);
    }
    g_fwsecLogName = "/fwsec.log";
    pr("  журнал: ~/nvidia-канал.log\n");
}

// Г2: копировщик. "gpu ce" проверяет и меряет, "gpu ce on|off" включает вывод кадра через него.
void gpuCe(const nvidia::Info& card) {
    if (g_argc > 2 && (streq(g_argv[2], "on") || streq(g_argv[2], "off"))) {
        const char* e = nvidia::ceSetPresent(streq(g_argv[2], "on"));
        if (e) { pr("  "); pr(e); pr("\n"); }
        else pr(nvidia::cePresentOn() ? "  кадр идёт через копировщик\n" : "  кадр идёт через BAR1\n");
        return;
    }
    g_fwsecLogName = "/nvidia-копировщик.log";
    g_fwsecLogLen = 0;
    nvidia::CeTest r = nvidia::gspCopyTest(card, fwsecLog);
    if (r.ok) fwsecLog("итог: копировщик работает, включить вывод кадра: gpu ce on");
    else {
        fwsecLog("итог: копировщик не заработал");
        if (r.problem) fwsecLog(r.problem);
    }
    g_fwsecLogName = "/fwsec.log";
    pr("  журнал: ~/nvidia-копировщик.log\n");
}

// То же, что "gpu ce" и следом "gpu ce on", только без печати: так его зовёт загрузка.
const char* gpuCeStart(const nvidia::Info& card) {
    g_fwsecLogName = "/nvidia-копировщик.log";
    g_fwsecLogLen = 0;
    fwsecLog("копировщик: проверка при загрузке");
    nvidia::CeTest r = nvidia::gspCopyTest(card, fwsecLog);
    const char* problem = r.ok ? nvidia::ceSetPresent(true) : r.problem ? r.problem : "копировщик не заработал";
    fwsecLog(problem ? problem : "итог: кадр идёт через копировщик");
    g_fwsecLogName = "/fwsec.log";
    return problem;
}

void gpuLayout(const nvidia::Info& card) {
    g_fwChipset = card.chip.chipset;
    nvidia::CardState s = nvidia::decodeState(nvidia::readState(card));
    u64 boot = 0, image = 0;
    const u8* bl = gpuFwFile("bootloader-570.144.bin", boot);
    const u8* gsp = gpuFwFile("gsp-570.144.bin", image);
    if (!bl || !gsp) return;
    nvidia::RiscvInfo v = nvidia::parseBootloader(bl, boot);
    nvidia::ElfSection fw = nvidia::findElfSection(gsp, image, ".fwimage");
    if (v.problem || !fw.found) { pr("  файлы прошивки не разобрались\n"); return; }
    u64 fbSize = nvidia::usableFbBytes(card.chip.chipset, s);
    if (fbSize < (1ull << 30)) { pr("  размер памяти не прочитан\n"); return; }
    nvidia::FbLayout l = nvidia::computeFbLayout(fbSize, nvidia::vgaWorkspaceBase(fbSize, s), v.dataSize, fw.size);
    pr("  раскладка видеопамяти для GSP, карта не трогается\n");
    gpuRange("VGA     ", l.vga);
    gpuRange("FRTS    ", l.frts);
    gpuRange("загрузчик", l.boot);
    gpuRange("образ   ", l.elf);
    gpuRange("куча WPR", l.wprHeap);
    gpuRange("WPR2    ", l.wpr2);
    gpuRange("куча    ", l.nonWprHeap);
    nvidia::Radix3Sizes r = nvidia::radix3Sizes(fw.size);
    pr("    страниц образа 0x"); prHex(r.dataPages, 6); pr(", уровень 2: 0x"); prHex(r.level2Pages, 4);
    pr(", уровень 1: 0x"); prHex(r.level1Pages, 4); pr("\n");
    nvidia::StateRegs regs = nvidia::readState(card);
    nvidia::CardState now = nvidia::decodeState(regs);
    if (now.wpr2Set) {
        pr(now.wpr2Lo == l.frts.start ? "  WPR2 на карте совпадает с FRTS\n" : "  WPR2 на карте НЕ совпадает с FRTS\n");
    } else pr("  WPR2 на карте ещё нет\n");
}

void gpuVbios(const nvidia::Info& card) {
    constexpr u32 ROM_CAP = 0x100000;
    u8* rom = static_cast<u8*>(heap::kmalloc(ROM_CAP));
    if (!rom) { pr("  не хватило памяти под VBIOS\n"); return; }
    nvidia::RomLayout layout;
    u32 len = nvidia::readVbios(card, rom, ROM_CAP, layout);
    pr("  прочитано 0x"); prHex(len, 6); pr(" байт\n");
    if (layout.problem) { pr("  ROM: "); pr(layout.problem); pr("\n"); }
    for (int i = 0; i < layout.count; ++i) {
        const auto& im = layout.images[i];
        pr("  образ "); prHex((u32)i, 1); pr(": 0x"); prHex(im.offset, 6); pr(", 0x"); prHex(im.size, 6);
        pr(" байт, "); pr(nvidia::imageTypeName(im.type)); pr("\n");
    }
    gpuFwsec(rom, len, layout);
    if (len) gpuSaveRom(rom, len);
    heap::kfree(rom);
}

void gpuFalcon(const char* name, const nvidia::FalconRegs& r) {
    nvidia::FalconState f = nvidia::decodeFalcon(r.cpuctl, r.riscvCpuctl);
    pr("  "); pr(name); pr(": CPUCTL "); prHex(r.cpuctl, 8); pr(", RISC-V "); prHex(r.riscvCpuctl, 8);
    pr(", MBOX "); prHex(r.mailbox0, 8); pr(" "); prHex(r.mailbox1, 8); pr(", OS "); prHex(r.os, 8); pr("\n");
    pr("    Falcon "); pr(!f.falconReadable ? "не отвечает" : f.halted ? "остановлен" : "не остановлен");
    pr(", RISC-V ");
    if (!f.riscvReadable) pr("не отвечает\n");
    else { pr(f.riscvActive ? "включён" : "выключен"); pr(f.riscvHalted ? ", стоит\n" : "\n"); }
}

void gpuState(const nvidia::Info& card) {
    nvidia::StateRegs r = nvidia::readState(card);
    nvidia::CardState s = nvidia::decodeState(r);
    pr("  загрузка карты (GFW): ");
    if (!s.gfwReadable) { pr("регистр закрыт, маска "); prHex(r.gfwMask, 8); pr("\n"); }
    else { pr(s.gfwDone ? "завершена" : "идёт"); pr(", шаг "); prHex(s.gfwProgress, 2); pr("\n"); }
    pr("  этап 3 загрузки: "); prHex(r.bootStage3, 8); pr("\n");
    pr("  видеопамять: 0x"); prHex(s.vidmemMb, 6); pr(" МиБ, доступно 0x"); prHex(s.usableMb, 6);
    pr(s.ecc ? " МиБ, ECC\n" : " МиБ\n");
    pr(s.displayPresent ? "  дисплейный блок есть, предохранитель " : "  дисплейного блока нет, предохранитель ");
    prHex(r.displayFuse, 8); pr("\n");
    pr("  рабочая область VGA: ");
    if (s.vgaWorkspaceValid) { pr("0x"); prHex(s.vgaWorkspace, 10); pr("\n"); }
    else { pr("нет, регистр "); prHex(r.vgaWorkspace, 8); pr("\n"); }
    pr("  WPR2: ");
    if (s.wpr2Set) { pr("0x"); prHex(s.wpr2Lo, 10); pr(" - 0x"); prHex(s.wpr2Hi, 10); pr("\n"); }
    else { pr("не настроена, "); prHex(r.wpr2Lo, 8); pr(" "); prHex(r.wpr2Hi, 8); pr("\n"); }
    gpuFalcon("GSP", r.gsp);
    gpuFalcon("SEC2", r.sec2);
}

void xGpu() {
    nvidia::Info cards[nvidia::MAX_CARDS];
    int n = nvidia::probe(cards, nvidia::MAX_CARDS);
    if (!n) { pr("Видеокарт NVIDIA на шине нет\n"); return; }
    bool vbios = g_argc > 1 && streq(g_argv[1], "vbios");
    bool state = g_argc > 1 && streq(g_argv[1], "state");
    bool plan = g_argc > 1 && streq(g_argv[1], "plan");
    bool fwsec = g_argc > 1 && streq(g_argv[1], "fwsec");
    bool outputs = g_argc > 1 && streq(g_argv[1], "outputs");
    bool second = g_argc > 2 && streq(g_argv[1], "second") && streq(g_argv[2], "yes");
    bool gsp = g_argc > 1 && streq(g_argv[1], "gsp");
    bool gspGo = gsp && g_argc > 2 && streq(g_argv[2], "yes");
    bool firmware = g_argc > 1 && streq(g_argv[1], "fw");
    bool layout = g_argc > 1 && streq(g_argv[1], "layout");
    bool engines = g_argc > 1 && streq(g_argv[1], "engines");
    bool chan = g_argc > 1 && streq(g_argv[1], "chan");
    bool ce = g_argc > 1 && streq(g_argv[1], "ce");
    if (fwsec && !(g_argc > 2 && streq(g_argv[2], "yes"))) {
        pr("gpu fwsec пишет в карту и может погасить экран. Запуск: gpu fwsec yes\n");
        return;
    }
    for (int i = 0; i < n; ++i) {
        gpuCard(cards[i]);
        if (vbios && cards[i].mmioOk) gpuVbios(cards[i]);
        if (state && cards[i].mmioOk) gpuState(cards[i]);
        if (plan && cards[i].mmioOk) gpuPlan(cards[i]);
        if (fwsec && cards[i].mmioOk) { g_fwsecLogLen = 0; gpuFwsec(cards[i]); }
        if (gsp && cards[i].mmioOk) gpuGsp(cards[i], gspGo);
        if (outputs && cards[i].mmioOk) gpuOutputs(cards[i]);
        if (second && cards[i].mmioOk) gpuSecond(cards[i]);
        if (firmware && cards[i].mmioOk) gpuFw(cards[i]);
        if (layout && cards[i].mmioOk) gpuLayout(cards[i]);
        if (engines && cards[i].mmioOk) gpuEngines(cards[i]);
        if (chan && cards[i].mmioOk) gpuChan(cards[i]);
        if (ce && cards[i].mmioOk) gpuCe(cards[i]);
    }
}

void xLspci() {
    const char hx[] = "0123456789abcdef";
    int n = 0;
    for (int bus = 0; bus < 256; ++bus)
        for (int slot = 0; slot < 32; ++slot)
            for (int fn = 0; fn < 8; ++fn) {
                u32 id = pci::read32((u8)bus, (u8)slot, (u8)fn, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                u32 cls = pci::read32((u8)bus, (u8)slot, (u8)fn, 8);
                char b[32]; int k = 0;
                auto h2 = [&](u32 v) { b[k++] = hx[(v >> 4) & 15]; b[k++] = hx[v & 15]; };
                h2((u32)bus); b[k++] = ':'; h2((u32)slot); b[k++] = '.'; b[k++] = (char)('0' + fn); b[k] = 0;
                prc(term::C_DIM, b); pr("  ");
                k = 0; u32 v = id & 0xFFFF, d = id >> 16;
                for (int s = 12; s >= 0; s -= 4) b[k++] = hx[(v >> s) & 15];
                b[k++] = ':';
                for (int s = 12; s >= 0; s -= 4) b[k++] = hx[(d >> s) & 15];
                b[k] = 0;
                prc(term::C_INFO, b); pr("  ");
                pr(pciClass((u8)(cls >> 24), (u8)(cls >> 16)));
                pr("\n");
                ++n;
                if (fn == 0) {
                    u32 hdr = pci::read32((u8)bus, (u8)slot, 0, 0x0C);
                    if (!((hdr >> 16) & 0x80)) break;
                }
            }
    prc(term::C_DIM, "устройств: "); prU64((u64)n); pr("\n");
}

void xLsblk() {
    if (!blk::present()) { prc(term::C_WARN, "дисков нет - файлы живут только в памяти\n"); return; }
    prc(term::C_BOLD, "Диск: "); pr(blk::kind()); pr("\n");
    fs::Stats st; fs::stats(&st);
    if (fs::mounted()) {
        char a[24], b[24], c2[24]; sizeStr(st.partBytes, a); sizeStr(st.persistBytes, b); sizeStr(st.persistCap, c2);
        prc(term::C_BOLD, "Раздел YVAK: "); pr(a); pr(", снимок ФС "); pr(b); pr(" из "); pr(c2); pr(" (два слота)\n");
        prc(term::C_BOLD, "Сохранено: "); pr(fs::unsaved() ? "есть несохранённые изменения (сохранятся сами)" : "всё на диске"); pr("\n");
    } else prc(term::C_WARN, "раздел YVAK не найден - нужен образ с разметкой (make usb / make run)\n");
}

void xHistory() {
    int from = g_histN > HIST ? g_histN - HIST : 0;
    for (int i = from; i < g_histN; ++i) {
        char b[8]; int v = i + 1, k = 0; char t[8]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v);
        for (int j = q; j < 4; ++j) b[k++] = ' '; while (q) b[k++] = t[--q]; b[k] = 0;
        prc(term::C_DIM, b); pr("  "); pr(g_hist[i % HIST]); pr("\n");
    }
}

void xWindows() {
    int n = deskapi::windowCount();
    if (!n) { prc(term::C_DIM, "открытых окон нет\n"); return; }
    for (int i = 0; i < n; ++i) { char b[8] = { ' ', (char)('0' + (i + 1) / 10 % 10), (char)('0' + (i + 1) % 10), ' ', ' ', 0 }; prc(term::C_DIM, b); pr(deskapi::windowTitle(i)); pr("\n"); }
}

void xKill() {
    const char* a = argN(0);
    if (!a) { pr("kill <номер окна | имя программы | слот>\n"); return; }
    int v = toInt(a, -1);
    if (v >= 1 && v <= deskapi::windowCount()) { pr("закрываю: "); pr(deskapi::windowTitle(v - 1)); pr("\n"); deskapi::closeWindow(v - 1); return; }
    for (int s = 0; s < process::MAX; ++s)
        if (process::slotRunning(s) && streq(process::slotName(s), a)) { process::kill(s); pr("программа снята: "); pr(a); pr("\n"); return; }
    for (int i = 0; i < deskapi::windowCount(); ++i)
        if (findCi(deskapi::windowTitle(i), (int)strlen(deskapi::windowTitle(i)), a, true) >= 0) { pr("закрываю: "); pr(deskapi::windowTitle(i)); pr("\n"); deskapi::closeWindow(i); return; }
    prc(term::C_ERROR, "не нашёл такого окна или программы\n");
}

void xStart() {
    const char* a = argN(0);
    if (!a) { pr("start <приложение|программа>   (список: apps, progs)\n"); return; }
    if (deskapi::launch(a, argN(1))) return;
    for (int i = 0; i < deskapi::appCount(); ++i)
        if (findCi(deskapi::appName(i), (int)strlen(deskapi::appName(i)), a, true) == 0) { deskapi::launch(deskapi::appId(i), argN(1)); return; }
    program::Prog* p = program::find(a);
    if (p) { int s = process::launch(p->name, p->data, p->size); if (s < 0) prc(term::C_ERROR, "нет свободного слота\n"); return; }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (f) { char path[256]; fs::pathOf(f, path, sizeof(path)); deskapi::openPath(path); return; }
    prc(term::C_ERROR, "не знаю такого: "); pr(a); pr("\n");
}

void xApps() {
    for (int i = 0; i < deskapi::appCount(); ++i) {
        prPadc(term::C_ACCENT, deskapi::appId(i), 12);
        prPad(deskapi::appName(i), 18);
        prc(term::C_DIM, deskapi::appDesc(i)); pr("\n");
    }
}

void xTheme() {
    const char* a = argN(0);
    if (!a) {
        pr("тема: "); pr(deskapi::dark() ? "тёмная" : "светлая"); pr(", акцент: "); pr(deskapi::accentName(deskapi::accent())); pr("\n");
        pr("theme dark|light|toggle, theme accent <0..6>, theme list, theme имя\n");
        for (int i = 0; i < deskapi::accentCount(); ++i) { pr("  "); prU64((u64)i); pr(" - "); pr(deskapi::accentName(i)); pr("\n"); }
        return;
    }
    if (streq(a, "list") || streq(a, "список")) {
        for (int i = 0; i < desk::themeCount(); ++i) {
            const desk::ThemeEntry* e = desk::themeAt(i);
            pr("  "); prPad(e->builtin ? e->id : "(своя)", 14); pr(e->name); pr("\n");
        }
        return;
    }
    if (streq(a, "dark") || streq(a, "тёмная")) deskapi::setDark(true);
    else if (streq(a, "light") || streq(a, "светлая")) deskapi::setDark(false);
    else if (streq(a, "toggle")) deskapi::setDark(!deskapi::dark());
    else if (streq(a, "accent")) deskapi::setAccent(toInt(argN(1), 0));
    else if (desk::themeApply(a)) pr("тема включена\n");
    else pr("theme dark|light|toggle|accent N|list|имя темы\n");
}

// Пасхалки: в справке их нет (категория 9). В текстовой сборке - строчкой.
void eggCmd(const char* id, const char* text) { if (!deskapi::pashalka(id)) { pr(text); pr("\n"); } }
void xDumay() { eggCmd("dumay", "Думай лучше."); }
void xKotletka() { eggCmd("kotletka", "Котлетка. Без неё ядро не собиралось бы."); }
void xTux() { eggCmd("tux", "Сосед по слою Linux передаёт привет. (o_o)"); }

void xWallpaper() { deskapi::nextWallpaper(); pr("обои: "); pr(deskapi::wallpaperName()); pr("\n"); }

void xNotify() {
    char text[256]; int k = 0;
    for (int i = 1; i < g_argc; ++i) { if (i > 1 && k < 254) text[k++] = ' '; for (const char* c = g_argv[i]; *c && k < 254; ++c) text[k++] = *c; }
    text[k] = 0;
    deskapi::notify("Терминал", k ? text : "Привет из терминала!");
}

void xTz() {
    const char* a = argN(0);
    if (!a) { pr("часовой пояс: UTC"); int t = deskapi::tzMinutes(); pr(t >= 0 ? "+" : "-"); prU64((u64)(t < 0 ? -t : t) / 60); pr("\n  tz <часы от UTC>, напр. tz 3\n"); return; }
    deskapi::setTzMinutes(toInt(a, 3) * 60);
    xDate();
}

constexpr i64 FX = 1000000;
const char* g_ep;
bool g_eerr;

void skipSp() { while (*g_ep == ' ') ++g_ep; }
i64 eExpr();
i64 ePrimary() {
    skipSp();
    if (*g_ep == '(') { ++g_ep; i64 v = eExpr(); skipSp(); if (*g_ep == ')') ++g_ep; else g_eerr = true; return v; }
    if (*g_ep == '-') { ++g_ep; return -ePrimary(); }
    if (*g_ep == '+') { ++g_ep; return ePrimary(); }

    if (g_ep[0] == 's' && g_ep[1] == 'q' && g_ep[2] == 'r' && g_ep[3] == 't') {
        g_ep += 4; i64 v = ePrimary();
        if (v < 0) { g_eerr = true; return 0; }

        u64 x = (u64)v * FX, r = 0, bit = 1ull << 62;
        while (bit > x) bit >>= 2;
        while (bit) { if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
        return (i64)r;
    }
    if (g_ep[0] == 'p' && g_ep[1] == 'i') { g_ep += 2; return 3141593; }
    if (!((*g_ep >= '0' && *g_ep <= '9') || *g_ep == '.' || *g_ep == ',')) { g_eerr = true; return 0; }
    i64 ip = 0;
    while (*g_ep >= '0' && *g_ep <= '9') ip = ip * 10 + (*g_ep++ - '0');
    i64 frac = 0, scale = FX;
    if (*g_ep == '.' || *g_ep == ',') {
        ++g_ep;
        while (*g_ep >= '0' && *g_ep <= '9') { if (scale > 1) { scale /= 10; frac += (*g_ep - '0') * scale; } ++g_ep; }
    }
    return ip * FX + frac;
}
i64 ePow() {
    i64 b = ePrimary();
    skipSp();
    if (*g_ep == '^') {
        ++g_ep;
        i64 e = ePow() / FX;
        i64 r = FX;
        bool neg = e < 0; if (neg) e = -e;
        for (i64 i = 0; i < e && i < 64; ++i) r = r * b / FX;
        return neg ? (r ? FX * FX / r : 0) : r;
    }
    return b;
}
i64 eTerm() {
    i64 v = ePow();
    for (;;) {
        skipSp();
        if (*g_ep == '*' || *g_ep == 'x') { ++g_ep; v = v * ePow() / FX; }
        else if (*g_ep == '/' || *g_ep == ':') { ++g_ep; i64 d = ePow(); if (!d) { g_eerr = true; return 0; } v = v * FX / d; }
        else if (*g_ep == '%') { ++g_ep; i64 d = ePow(); if (!d) { g_eerr = true; return 0; } v = v % d; }
        else return v;
    }
}
i64 eExpr() {
    i64 v = eTerm();
    for (;;) {
        skipSp();
        if (*g_ep == '+') { ++g_ep; v += eTerm(); }
        else if (*g_ep == '-') { ++g_ep; v -= eTerm(); }
        else return v;
    }
}

void prFixed(i64 v) {
    if (v < 0) { pr("-"); v = -v; }
    prU64((u64)(v / FX));
    i64 f = v % FX;
    if (f) {
        char b[8]; int k = 0;
        for (i64 s = FX / 10; s; s /= 10) b[k++] = (char)('0' + (f / s) % 10);
        while (k > 0 && b[k - 1] == '0') --k;
        b[k] = 0;
        pr(","); pr(b);
    }
}

void xCalc() {
    char expr[256]; int k = 0;
    for (int i = 1; i < g_argc; ++i) for (const char* c = g_argv[i]; *c && k < 254; ++c) expr[k++] = *c;
    expr[k] = 0;
    if (!k) { pr("calc <выражение>, например: calc (2+3)*4^2/3, calc sqrt 2, calc 17%5\n"); return; }
    g_ep = expr; g_eerr = false;
    i64 v = eExpr();
    skipSp();
    if (g_eerr || *g_ep) { prc(term::C_ERROR, "не понял выражение\n"); return; }
    prc(term::C_DIM, "= "); prc(term::C_BOLD, ""); prFixed(v); pr("\n");
}

void xSeq() {
    int a = toInt(argN(0), 1), b = toInt(argN(1), a), st = toInt(argN(2), 1);
    if (!argN(1)) { b = a; a = 1; }
    if (st == 0) st = 1;
    int guard = 0;
    for (int v = a; (st > 0 ? v <= b : v >= b) && guard < 10000; v += st, ++guard) { prI64(v); pr("\n"); }
}

u64 g_rng = 0;
void xRand() {
    if (!g_rng) g_rng = pit::ticks() * 2654435761ull + 1;
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    int lo = toInt(argN(0), 1), hi = toInt(argN(1), 100);
    if (!argN(1) && argN(0)) { hi = lo; lo = 1; }
    if (hi < lo) { int t = hi; hi = lo; lo = t; }
    prI64(lo + (i64)(g_rng % (u64)(hi - lo + 1))); pr("\n");
}

void xSum() {
    u32 h = 2166136261u; u64 n = 0;
    bool ok = forInputs(0, [&](const char* d, u64 len) { for (u64 i = 0; i < len; ++i) { h ^= (u8)d[i]; h *= 16777619u; } n += len; });
    if (!ok) { pr("sum <файл>\n"); return; }
    const char hx[] = "0123456789abcdef";
    char b[9]; for (int i = 0; i < 8; ++i) b[i] = hx[(h >> (28 - 4 * i)) & 15]; b[8] = 0;
    pr(b); pr("  "); prU64(n); pr(" байт\n");
}

#include "shell_text.inc"
#include "shell_net.inc"
#include "shell_fmt.inc"

void xJs() {
    if (g_argc >= 3 && streq(g_argv[1], "-f")) {
        fs::Node* f = fs::resolve(g_argv[2], g_cwd);
        if (!f || f->isDir || !fs::load(f)) { prc(term::C_ERROR, "js: файла нет\n"); g_status = 1; return; }
        char* code = static_cast<char*>(heap::kmalloc(f->size + 1));
        if (!code) { g_status = 1; return; }
        memcpy(code, f->data, f->size); code[f->size] = 0;
        static char res[8192];
        bool ok = js::evalToString(code, res, sizeof(res));
        heap::kfree(code);
        if (ok) pr(res); else prc(term::C_ERROR, res);
        pr("\n");
        g_status = ok ? 0 : 1;
        return;
    }
    char src[2048]; int k = 0;
    for (int i = 1; i < g_argc && k < 2000; ++i) { if (i > 1) src[k++] = ' '; for (const char* c = g_argv[i]; *c && k < 2000; ++c) src[k++] = *c; }
    src[k] = 0;
    static char out[4096];
    bool ok = js::evalToString(src, out, sizeof(out));
    if (ok) pr(out); else prc(term::C_ERROR, out);
    pr("\n");
    g_status = ok ? 0 : 1;
}

struct Cmd { const char* name; const char* alias; const char* args; const char* desc; int cat; void (*fn)(); };

void xHelp();
void xMan();
void xId();
void xWhich();
void xTgNet();
void xVpn();
void xJournal();
void xChmod();
void xChown();
void xChgrp();
void xGroups();

void xReboot() { deskapi::reboot(); }
void xShutdown() { deskapi::shutdown(); }
void xLock() { deskapi::lock(); }
// Замер кадров на живом экране: раз в 3 с строка в dmesg (сколько кадров, сколько стоит
// рисование окон и вывод, сколько точек повреждено). Нужен для отчётов с настоящего железа.
void xPerf() {
    bool on = !(g_argc > 1 && (streq(g_argv[1], "off") || streq(g_argv[1], "выкл")));
    yvak::ui::wm::setPerfLog(on);
    pr(on ? "Замер кадров включён, строки идут в dmesg раз в 3 с. Выключить: perf off\n" : "Замер кадров выключен\n");
}
void xGfx() {
    if (g_argc < 2 || !streq(g_argv[1], "backend")) { pr("Использование: gfx backend [cpu|gpu]\n"); return; }
    if (g_argc > 2 && streq(g_argv[2], "gpu")) { pr("Бэкенда на видеокарте пока нет, кадр рисует процессор.\n"); return; }
    pr("Кадр рисует: "); pr(yvak::ui::wm::backendName()); pr("\n");
}
void xShot() { deskapi::screenshot(); }
void xHostname() {
    fs::Node* h = fs::resolve("/etc/hostname", nullptr);
    if (h && h->data && h->size) { term::printN(h->data, (int)h->size); sbAppend(h->data, h->size); if (h->data[h->size - 1] != '\n') pr("\n"); }
    else pr("yvakos\n");
}
void prWhen(u32 stamp) { char d[48]; yvak::desk::dateText(stamp, d); pr(d); }
// backup: список копий; window - окном, run, stop, open <номер>, check <номер>.
void xBackup() {
    namespace bk = yvak::desk::backups;
    const char* what = argN(0);
    if (what && streq(what, "window")) { yvak::desk::launch("backup"); return; }
    auto* s = new bk::State(bk::state());
    int k = toInt(argN(1), 0);
    if (!s->on) pr("Резервные копии не настроены. Окно: backup window\n");
    else if (what && streq(what, "run")) pr(bk::run() ? "Копия делается, ход виден в окне \"Резервные копии\" и по команде backup\n" : "Сейчас занято\n");
    else if (what && streq(what, "stop")) bk::stop();
    else if (what && (streq(what, "open") || streq(what, "check"))) {
        if (k < 1 || k > s->n) { pr("Такой копии нет, номера показывает backup\n"); g_status = 1; }
        else if (!(streq(what, "open") ? bk::open(s->copies[k - 1]) : bk::verify(s->copies[k - 1]))) pr("Сейчас занято\n");
    } else {
        if (!s->here) pr("Диск с копиями не подключён\n");
        if (s->op != bk::B_NONE) { pr("Идёт работа: "); prU64(s->done >> 20); pr(" из "); prU64(s->total >> 20); pr(" МБ\n"); }
        if (s->trouble[0]) { prc(term::C_ERROR, s->trouble); pr("\n"); }
        if (s->note[0]) { pr(s->note); pr("\n"); }
        for (int i = 0; i < s->n; ++i) { prU64((u64)i + 1); pr("  "); prWhen(s->copies[i]); pr("\n"); }
    }
    delete s;
}
void xVersions() {
    namespace vs = yvak::desk::versions;
    const char* a = argN(0);
    fs::Node* f = a ? fs::resolve(a, g_cwd) : nullptr;
    if (!f || f->isDir) { prc(term::C_ERROR, "versions: нужен файл\n"); g_status = 1; return; }
    char p[1024];
    fs::pathOf(f, p, sizeof(p));
    const char* w = argN(1);
    if (w && streq(w, "window")) { vs::launchVersions(p); return; }
    vs::Item it[64];
    int n = vs::list(p, it, 64);
    if (!n) pr("Прежних версий нет\n");
    for (int i = 0; i < n; ++i) { prWhen(it[i].stamp); pr("  "); prU64(it[i].size); pr(" Б\n"); }
}
void xBeep() { audio::play(audio::SND_NOTIFY); }

#include "shell_files.inc"
#include "shell_ip.inc"
#include "shell_ssh.inc"
#include "shell_bt.inc"
#include "shell_kbd.inc"
#include "shell_sys.inc"
#include "shell_core.inc"

const Cmd CMDS[] = {
    { "ls", "dir", "[-lahtSrR1d] [путь]...", "список файлов (-l подробно, -a со скрытыми, -R с подпапками)", 0, xLs },
    { "tree", nullptr, "[путь]", "дерево папок", 0, xTree },
    { "cd", nullptr, "<путь>", "перейти в папку (cd .. - вверх, cd - домой)", 0, nullptr },
    { "pwd", nullptr, "", "текущая папка", 0, nullptr },
    { "mkdir", nullptr, "[-p] <папка>", "создать папку (-p со всеми родителями)", 0, xMkdir },
    { "touch", nullptr, "<файл>", "создать пустой файл / обновить время", 0, xTouch },
    { "cp", nullptr, "[-r -n -u -v] <откуда>... <куда>", "копировать файлы и папки (папки с -r)", 0, xCp },
    { "mv", nullptr, "[-n -u -v] <откуда>... <куда>", "переместить или переименовать", 0, xMv },
    { "rm", nullptr, "[-r] <путь>", "удалить (папку с содержимым - с -r)", 0, xRm },
    { "rmdir", nullptr, "<папка>", "удалить пустую папку", 0, xRmdir },
    { "stat", nullptr, "<путь>", "права, владелец, размер, даты", 0, xStat },
    { "chmod", nullptr, "[-R] <права> <файл>", "права доступа: 755, 644, u+x, go-w", 0, xChmod },
    { "chown", nullptr, "[-R] <кто>[:группа] <файл>", "сменить владельца (только root)", 0, xChown },
    { "chgrp", nullptr, "[-R] <группа> <файл>", "сменить группу (только root)", 0, xChgrp },
    { "find", nullptr, "[путь] [-name *.txt] [-type f|d]", "поиск файлов по шаблону", 0, xFind },
    { "du", nullptr, "[-h] [-s] [-a] [-d N] [путь]...", "сколько места занимают папки", 0, xDu },
    { "df", nullptr, "[-h] [-T] [путь]", "место на дисках", 0, xDf },
    { "open", "xdg-open", "<файл>", "открыть в подходящем приложении", 0, xOpen },
    { "edit", "nano", "<файл>", "открыть в Блокноте (создаст, если нет)", 0, xEdit },

    { "cat", nullptr, "[-n] <файл>...", "показать файл (-n с номерами строк)", 1, xCat },
    { "head", nullptr, "[-n N|-N] [-c N] <файл>...", "первые N строк (-n -N - все, кроме последних N)", 1, xHeadCmd },
    { "tail", nullptr, "[-n N|+N] [-c N] <файл>...", "последние N строк (+N - начиная с N-й)", 1, xTail },
    { "grep", "egrep", "[-EFivwxnclLoqrABCm...] <шаблон> [файл]...", "поиск по регулярным выражениям (grep --help)", 1, xGrep },
    { "sed", nullptr, "[-n -E -i] 's/было/стало/g' [файл]", "потоковый редактор (sed --help)", 1, xSed },
    { "cut", nullptr, "-d: -f1,3 | -c1-10 [файл]", "вырезать поля или символы", 1, xCut },
    { "tr", nullptr, "[-d -s -c] <набор1> [набор2]", "заменить/удалить символы (a-z, [:upper:])", 1, xTr },
    { "wc", nullptr, "[-l -w -c -m -L] <файл>...", "посчитать строки, слова, символы", 1, xWc },
    { "sort", nullptr, "[-rnhufb] [-k N,M] [-t С] [-o Ф] <файл>", "отсортировать строки", 1, xSort },
    { "uniq", nullptr, "[-c -d -u -i] <файл>", "убрать повторы подряд (обычно после sort)", 1, xUniq },
    { "rev", nullptr, "<файл>", "перевернуть каждую строку", 1, xRev },
    { "tac", nullptr, "<файл>", "строки в обратном порядке", 1, xTac },
    { "xargs", nullptr, "[-n N] [-I {}] [-t] <команда>", "превратить вход в аргументы команды", 1, xXargs },
    { "printf", nullptr, "<формат> [арг]...", "форматный вывод: %s %d %x %5.2s \\n", 1, xPrintf },
    { "basename", nullptr, "<путь> [суффикс]", "имя файла из пути", 1, xBasename },
    { "dirname", nullptr, "<путь>", "папка из пути", 1, xDirname },
    { "nl", nullptr, "<файл>", "пронумеровать строки", 1, xNl },
    { "tee", nullptr, "[-a] <файл>", "записать вход в файл и показать", 1, xTee },
    { "hexdump", "xxd", "[-n N] <файл>", "байты файла в шестнадцатеричном виде", 1, xHexdump },
    { "sum", nullptr, "<файл>", "контрольная сумма", 1, xSum },
    { "echo", nullptr, "[-n] [-e] <текст>", "вывести текст (-e: \\n \\t), echo привет > файл.txt", 1, xEcho },
    { "write", nullptr, "<файл> <текст>", "записать текст в файл", 1, nullptr },
    { "append", nullptr, "<файл> <текст>", "дописать текст в конец файла", 1, nullptr },

    { "wm", nullptr, "[float|tile|monocle|grid]", "раскладка окон: плавающие, плитка, монокль, сетка", 3, xWm },
    { "neofetch", "fetch", "[-w]", "сведения о системе со знаком (-w - большая надпись ЫвакОС)", 2, xFetch },
    { "date", nullptr, "", "дата и время", 2, xDate },
    { "backup", nullptr, "[window | run | stop | open N | check N]", "резервные копии: список, сделать, открыть, проверить", 0, xBackup },
    { "versions", nullptr, "<файл> [window]", "прежние версии файла, списком или окном", 0, xVersions },
    { "ntpdate", nullptr, "[-q] [сервер]", "сверить часы с интернетом (-q - только показать)", 2, xNtpdate },
    { "cal", nullptr, "[месяц] [год]", "календарь на месяц", 2, xCal },
    { "tz", nullptr, "[часы]", "часовой пояс (tz 3 - Москва)", 2, xTz },
    { "uptime", nullptr, "[-p | -s]", "сколько работает система", 2, xUptime },
    { "uname", nullptr, "[-a -s -n -r -v -m -o]", "имя ядра и системы", 2, xUnameLinux },
    { "hostname", nullptr, "", "имя компьютера", 2, xHostname },
    { "whoami", nullptr, "", "текущий пользователь", 2, nullptr },
    { "id", nullptr, "", "пользователь и группы (uid, sudo)", 2, xId },
    { "groups", nullptr, "", "группы пользователя", 2, xGroups },
    { "sudo", nullptr, "[-s|-k|-v] <команда>", "выполнить с правами администратора (пароль входа)", 2, nullptr },
    { "su", nullptr, "", "root-шелл (то же, что sudo -s; выход - exit)", 2, nullptr },
    { "passwd", nullptr, "", "сменить пароль входа (и sudo)", 2, nullptr },
    { "free", nullptr, "[-h | -m | -g]", "оперативная память", 2, xFree },
    { "mem", nullptr, "", "память подробно: ОЗУ, кэш, куча ядра", 2, nullptr },
    { "думай", "think", "", "", 9, xDumay },
    { "котлетка", "kotletka", "", "", 9, xKotletka },
    { "тукс", "tux", "", "", 9, xTux },
    { "cpuinfo", nullptr, "", "процессор: модель, ядра, кэш, флаги", 2, xCpuinfo },
    { "lscpu", nullptr, "", "то же в виде Linux", 2, xLscpu },
    { "sensors", nullptr, "", "загрузка, частота, температура", 2, xSensors },
    { "lspci", nullptr, "", "устройства на шине PCI", 2, xLspci },
    { "gpu", nullptr, "[vbios|state|plan|fw|layout|gsp|outputs|fwsec yes|gsp yes|second yes]", "видеокарта NVIDIA; vbios: ROM в ~/vbios.rom, state: состояние, plan: сухой прогон, fw: файлы GSP, layout: раскладка памяти, gsp: подготовка без записи в карту, fwsec yes: запуск FWSEC, gsp yes: запуск GSP, outputs: мониторы через GSP, second yes: включить второй монитор", 2, xGpu },
    { "lsusb", "usb", "", "устройства USB", 2, nullptr },
    { "lsblk", nullptr, "[-f]", "диски, разделы и куда подключены (-f - файловые системы)", 2, xLsblkLinux },
    { "disk", nullptr, "", "раздел YVAK и снимок файлов", 2, xLsblk },
    { "save", nullptr, "", "сохранить файлы на диск сейчас", 2, nullptr },
    { "history", nullptr, "", "история команд (стрелки вверх/вниз)", 2, xHistory },
    { "clear", "cls", "", "очистить экран (Ctrl+L)", 2, nullptr },
    { "звук", "sound", "[0..8]", "состояние звука / проиграть звук", 2, nullptr },
    { "beep", nullptr, "", "звуковой сигнал", 2, xBeep },

    { "ps", nullptr, "[aux | -ef]", "процессы и потоки", 3, xPs },
    { "top", "htop", "[-n раз] [-d с] [-b]", "нагрузка вживую (Ctrl+C - выйти)", 3, xTop },
    { "windows", "wl", "", "открытые окна", 3, xWindows },
    { "kill", nullptr, "[-9] <PID | окно | программа>", "снять программу или закрыть окно", 3, xKillLinux },
    { "start", nullptr, "<приложение>", "запустить приложение (start notepad)", 3, xStart },
    { "apps", nullptr, "", "список приложений", 3, xApps },
    { "progs", nullptr, "", "программы кольца 3", 3, nullptr },
    { "launch", nullptr, "<программа|файл.bin>", "запустить программу кольца 3", 3, nullptr },

    { "theme", nullptr, "[dark|light|accent N]", "тема и акцентный цвет", 4, xTheme },
    { "wallpaper", nullptr, "", "следующие обои", 4, xWallpaper },
    { "notify", nullptr, "<текст>", "показать уведомление", 4, xNotify },
    { "screenshot", nullptr, "", "снимок экрана в Картинки", 4, xShot },
    { "lock", nullptr, "", "заблокировать экран", 4, xLock },
    { "gfx", nullptr, "backend [cpu|gpu]", "кто рисует кадр", 5, xGfx },
    { "perf", nullptr, "[on|off]", "замер кадров экрана в dmesg", 5, xPerf },
    { "usbspeed", nullptr, "", "скорость чтения флешек", 5, xUsbSpeed },
    { "virus", "вирус", "", "ЫВАК-667 (Esc - стоп)", 5, xPrank },
    { "night", "ночь", "[0..100|off]", "ночной свет", 5, xNight },
    { "reboot", nullptr, "", "перезагрузка (с сохранением файлов)", 4, xReboot },
    { "shutdown", "poweroff", "", "выключение (с сохранением файлов)", 4, xShutdown },
    { "файлы", nullptr, "", "файловый менеджер", 4, nullptr },
    { "настройки", nullptr, "", "Настройки", 4, nullptr },
    { "диспетчер", nullptr, "", "Диспетчер задач", 4, nullptr },

    { "run", nullptr, "<ф.ys>", "запустить программу на Ыскрипте", 5, nullptr },
    { "check", nullptr, "<ф.ys>", "проверить синтаксис Ыскрипта", 5, nullptr },
    { "build", nullptr, "<ф.ys>", "показать байткод", 5, nullptr },
    { "cc", "си", "<ф.c>", "скомпилировать и запустить Си (ЫвакCC)", 5, nullptr },
    { "ide", "иде", "[файл]", "открыть ЫвакIDE", 5, nullptr },
    { "calc", "=", "<выражение>", "калькулятор: calc (2+3)*4, sqrt 2, 2^10", 5, xCalc },
    { "seq", nullptr, "<от> <до> [шаг]", "последовательность чисел", 5, xSeq },
    { "rand", nullptr, "[от] [до]", "случайное число", 5, xRand },
    { "разум", "ai", "[вопрос]", "языковая модель в ядре", 5, nullptr },
    { "bench", nullptr, "[N]", "замер скорости отрисовки", 5, nullptr },
    { "crash", nullptr, "[ud|de|pf]", "намеренно уронить ядро (экран паники)", 5, nullptr },

    { "[[", nullptr, "<выражение> ]]", "то же, что test", 5, xTest },
    { "test", "[", "<выражение>", "проверка: -f ф, -d п, -z стр, a = b, 5 -lt 7 (код 0/1)", 5, xTest },
    { ".", nullptr, "<файл>", "то же, что sh", 5, xSource },
    { "true", ":", "", "ничего не делать, успешно (код 0)", 5, xTrue },
    { "false", nullptr, "", "ничего не делать, неуспешно (код 1)", 5, xFalse },
    { "export", nullptr, "ИМЯ=значение", "переменная (ИМЯ=значение - без export тоже)", 5, xExport },
    { "unset", nullptr, "ИМЯ", "убрать переменную", 5, xUnset },
    { "env", "set", "", "переменные окружения", 5, xEnv },
    { "sh", "source", "<файл> [арг]...", "выполнить команды из файла ($1..$9, $#)", 5, xSource },
    { "break", "continue", "[N]", "выйти из цикла или начать следующий круг", 5, xBreak },
    { "return", nullptr, "[код]", "выйти из функции", 5, xReturn },
    { "shift", nullptr, "[N]", "сдвинуть $1, $2...", 5, xShift },
    { "read", nullptr, "[-r] <имя>...", "строка входа в переменные: while read x; do ... done < файл", 5, xRead },
    { "local", "declare", "ИМЯ=значение", "переменная в функции", 5, xExport },
    { "exit", nullptr, "[код]", "выйти из скрипта (или из root-шелла)", 5, xExit },

    { "help", "?", "[группа]", "этот список", 6, xHelp },
    { "man", nullptr, "<команда>", "подробно о команде", 6, xMan },

    { "ip", nullptr, "[-br] [-s] addr|link|route|neigh ...", "сеть: адреса, интерфейсы, маршруты, соседи (ip help)", 7, xIpLinux },
    { "ifconfig", nullptr, "[eth0 [адрес/24 | up | down]]", "интерфейсы по-старому", 7, xIfconfig },
    { "route", nullptr, "[-n]", "таблица маршрутов", 7, xRoute },
    { "arp", nullptr, "[-n]", "соседи в сети: адрес и MAC", 7, xArp },
    { "ss", "netstat", "[-t -u -l -a -n]", "соединения и открытые порты", 7, xSs },
    { "traceroute", "tracepath", "[-m хопов] [-q N] <адрес>", "через какие узлы идёт путь", 7, xTraceroute },
    { "nc", "netcat", "[-z] [-v] [-l] <адрес> <порт>", "соединиться с портом, проверить порты, ждать соединения", 7, xNc },
    { "dig", "nslookup", "[@сервер] <имя> [тип] [+short]", "записи DNS: A, AAAA, MX, NS, TXT", 7, xDig },
    { "ssh", nullptr, "[-p порт] [-t] [кто@]сервер [команда]", "терминал другого компьютера по SSH", 7, xSsh },
    { "scp", nullptr, "[-r] [-P порт] откуда... куда", "копировать файлы по SSH: scp файл кто@сервер:папка", 7, xScp },
    { "ssh-keygen", nullptr, "[-R сервер]", "свой ключ SSH: создать, показать; забыть ключ сервера", 7, xSshKeygen },
    { "ssh-copy-id", nullptr, "[-p порт] [кто@]сервер", "чтобы сервер пускал по ключу, без пароля", 7, xSshCopyId },
    { "sshd", nullptr, "[on | off | add <ключ> | password on|off | kick]", "пускать на этот компьютер по SSH", 7, xSshd },
    { "whois", nullptr, "<домен>", "кому принадлежит домен или адрес", 7, xWhois },
    { "ping", nullptr, "[-c N] [-t] <адрес>", "проверить связь (Ctrl+C - стоп)", 7, xPing },
    { "host", nullptr, "<имя>", "узнать адрес по имени (DNS)", 7, xHost },
    { "wget", nullptr, "[-O файл] [-q] <адрес>", "скачать файл по HTTP(S)", 7, xWget },
    { "curl", nullptr, "[-o файл] [-i] <адрес>", "показать ответ сервера", 7, xCurl },
    { "dmesg", nullptr, "[-c]", "журнал ядра (драйверы, сеть, USB)", 2, xDmesg },
    { "journal", "журнал", "[-1 | <номер> | найти <слово> | тг | дисплей | сейчас]", "постоянный журнал по загрузкам (на флешке)", 2, xJournal },
    { "vpn", nullptr, "[вкл | выкл | добавить <ссылка> | серверы | выбрать <№> | ...]", "VPN через sing-box: подписки VLESS и Hysteria2", 7, xVpn },
    { "tgnet", "тгсеть", "", "соединения Телеграма: адреса, попытки, обрывы, тишина", 7, xTgNet },
    { "kbd", nullptr, "[us,ru | next | list]", "раскладки клавиатуры", 2, xKbd },
    { "bt", "bluetooth", "[search | connect N | disconnect N | forget N | on | off | net | sms | play]", "Bluetooth: устройства, музыка, интернет, сообщения", 7, xBt },
    { "wifi", nullptr, "[start | stop]", "Wi-Fi Intel 7260/3160: состояние, запуск", 7, xWifi },
    { "doctext", "catdoc", "<документ>", "текст из doc, docx, xls, pptx, odt, epub...", 1, xDocText },
    { "file", nullptr, "<файл>...", "что это за файл на самом деле", 0, xFile },
    { "locate", nullptr, "[-i] [-n N] <имя>", "найти файл по имени во всей системе", 0, xLocate },
    { "realpath", "readlink", "<путь>", "полный путь", 0, xRealpath },
    { "mktemp", nullptr, "[-d]", "временный файл или папка", 0, xMktemp },
    { "truncate", nullptr, "-s размер <файл>", "обрезать или удлинить файл", 0, xTruncate },
    { "dd", nullptr, "if=файл of=файл bs=1M count=N", "скопировать кусок файла", 0, xDd },
    { "split", nullptr, "[-l строк | -b размер] [-d] <файл> [имя]", "разрезать файл на части", 0, xSplit },
    { "tar", nullptr, "-czf|-xf|-tf <архив> [файлы]", "архивы tar, tar.gz, tar.zst", 0, xTar },
    { "zip", nullptr, "[-r] <архив.zip> <файлы>", "собрать zip", 0, xZip },
    { "unzip", nullptr, "[-l -p -o -t] [-d папка] <архив.zip>", "распаковать zip", 0, xUnzip },
    { "gzip", nullptr, "[-d -c -k] <файл>", "сжать файл в .gz", 0, xGzip },
    { "gunzip", "zcat", "[-c -k] <файл.gz>", "распаковать .gz (zcat - на экран)", 0, xGzip },
    { "zstd", "unzstd", "-d <файл.zst>", "распаковать .zst", 0, xGzip },
    { "mount", nullptr, "[образ.iso | образ.img]", "что подключено; образ диска открывается в /media", 0, xMount },
    { "umount", "eject", "<папка | /dev/имя>", "отключить диск или образ", 0, xUmount },
    { "blkid", nullptr, "", "файловые системы на разделах", 0, xFdisk },
    { "fdisk", nullptr, "-l", "таблицы разделов", 0, xFdisk },
    { "sync", nullptr, "", "дописать всё на диск", 0, xSync },
    { "diff", nullptr, "[-u -i -w -q -r] <было> <стало>", "чем отличаются файлы или папки", 1, xDiff },
    { "cmp", nullptr, "[-s] <файл1> <файл2>", "сравнить по байтам", 1, xCmp },
    { "comm", nullptr, "[-1 -2 -3] <файл1> <файл2>", "общие и разные строки", 1, xComm },
    { "join", nullptr, "[-1 N] [-2 N] [-t С] <файл1> <файл2>", "соединить по общему полю", 1, xJoin },
    { "paste", nullptr, "[-d С] [-s] <файл>...", "склеить файлы столбцами", 1, xPaste },
    { "fold", nullptr, "[-w N] [-s]", "разрезать длинные строки", 1, xFold },
    { "fmt", nullptr, "[-w N]", "переложить абзацы по ширине", 1, xFold },
    { "column", nullptr, "[-t] [-s С]", "ровные колонки", 1, xColumn },
    { "expand", "unexpand", "[-t N]", "табы в пробелы и обратно", 1, xExpand },
    { "shuf", nullptr, "[-n N] [-i 1-100] [-e]", "перемешать строки", 1, xShuf },
    { "md5sum", nullptr, "[-c] <файл>...", "сумма MD5 (-c - проверить по списку)", 1, xHash },
    { "sha1sum", nullptr, "[-c] <файл>...", "сумма SHA-1", 1, xHash },
    { "sha224sum", nullptr, "[-c] <файл>...", "сумма SHA-224", 1, xHash },
    { "sha256sum", nullptr, "[-c] <файл>...", "сумма SHA-256", 1, xHash },
    { "sha384sum", nullptr, "[-c] <файл>...", "сумма SHA-384", 1, xHash },
    { "sha512sum", nullptr, "[-c] <файл>...", "сумма SHA-512", 1, xHash },
    { "cksum", nullptr, "<файл>...", "сумма CRC по POSIX", 1, xCksum },
    { "base64", "base32", "[-d] [-w N] <файл>", "закодировать или раскодировать", 1, xBase },
    { "od", nullptr, "[-c -x -b -t x1] [-A x] [-N N]", "байты файла: восьмеричные, hex, буквы", 1, xOd },
    { "strings", nullptr, "[-n N] <файл>", "текст внутри двоичного файла", 1, xStrings },
    { "iconv", nullptr, "-f cp1251 -t utf-8 [файл]", "сменить кодировку", 1, xIconv },
    { "dos2unix", "unix2dos", "<файл>...", "переводы строк Windows и Unix", 1, xDos2unix },
    { "less", "more", "<файл>", "показать файл (листается колесом)", 1, xLess },
    { "lsmod", nullptr, "", "какие драйверы чем заняты", 2, xLsmod },
    { "vi", "vim", "<файл>", "открыть в Блокноте", 0, xEdit },
    { "nproc", nullptr, "", "сколько потоков у процессора", 2, xNproc },
    { "arch", nullptr, "", "архитектура", 2, xArch },
    { "dmidecode", nullptr, "", "производитель, модель, BIOS", 2, xDmidecode },
    { "vmstat", nullptr, "[секунды] [раз]", "память и процессор во времени", 2, xVmstat },
    { "w", "who", "", "кто в системе", 2, xW },
    { "users", nullptr, "", "имена вошедших", 2, xW },
    { "last", nullptr, "", "последний вход", 2, xLast },
    { "tty", nullptr, "", "имя терминала", 2, xTty },
    { "pgrep", "pidof", "[-l] <имя>", "номера программ по имени", 3, xPgrep },
    { "pkill", "killall", "<имя>", "снять программы по имени", 3, xPgrep },
    { "watch", nullptr, "[-n с] <команда>", "повторять команду и показывать вывод", 5, xWatch },
    { "timeout", nullptr, "<с> <команда>", "прервать команду через время", 5, xTimeout },
    { "time", nullptr, "<команда>", "сколько выполнялась команда", 5, xTime },
    { "sleep", nullptr, "<5 | 0.5 | 2m>", "подождать", 5, xSleep },
    { "yes", nullptr, "[текст]", "повторять строку", 5, xYes },
    { "factor", nullptr, "<число>...", "разложить на множители", 5, xFactor },
    { "expr", nullptr, "<выражение>", "посчитать доводы: expr 2 + 3", 5, xExpr },
    { "bc", nullptr, "", "калькулятор из конвейера: echo 2^10 | bc", 5, xBc },
    { "printenv", nullptr, "[ИМЯ]", "переменные окружения", 5, xPrintenv },
    { "alias", nullptr, "[имя='команда']", "короткое имя для команды", 5, xAlias },
    { "unalias", nullptr, "<имя> | -a", "убрать короткое имя", 5, xUnalias },
    { "js", nullptr, "<код>", "выполнить JavaScript", 6, xJs },
    { "which", "type", "<команда>", "что это за команда", 6, xWhich },
};
constexpr int NCMDS = sizeof(CMDS) / sizeof(CMDS[0]);

const char* CATNAMES[] = { "Файлы", "Текст", "Система", "Программы и окна", "Рабочий стол", "Разработка", "Справка", "Сеть" };

int commandTotal() { return NCMDS; }
const char* commandName(int i) { return CMDS[i].name; }
const char* commandAlias(int i) { return CMDS[i].alias; }

const Cmd* findCmd(const char* c) {
    for (int i = 0; i < NCMDS; ++i)
        if (streq(CMDS[i].name, c) || (CMDS[i].alias && streq(CMDS[i].alias, c))) return &CMDS[i];
    return nullptr;
}

void xHelp() {
    const char* only = argN(0);
    if (!only) {
        prc(term::C_BOLD, "ЫвакОС - команды терминала"); prc(term::C_DIM, "   (man <команда> - подробно)\n");
    }
    for (int c = 0; c < 8; ++c) {
        if (only && findCi(CATNAMES[c], (int)strlen(CATNAMES[c]), only, true) != 0) continue;
        pr("\n"); prc(term::C_ACCENT, CATNAMES[c]); pr("\n");
        for (int i = 0; i < NCMDS; ++i) {
            if (CMDS[i].cat != c) continue;
            pr("  ");
            char nm[64]; int k = 0;
            for (const char* p = CMDS[i].name; *p; ++p) nm[k++] = *p;
            if (CMDS[i].args[0]) { nm[k++] = ' '; for (const char* p = CMDS[i].args; *p && k < 60; ++p) nm[k++] = *p; }
            nm[k] = 0;

            prc(term::C_BOLD, CMDS[i].name);
            if (CMDS[i].args[0]) { pr(" "); prc(term::C_DIM, CMDS[i].args); }
            for (int s = colsOf(nm); s < 34; ++s) pr(" ");
            pr(CMDS[i].desc); pr("\n");
        }
    }
    if (!only) {
        pr("\n"); prc(term::C_ACCENT, "Конвейеры, файлы, переменные"); pr("\n");
        pr("  а | б | в            вывод а - на вход б и дальше (ls -l | grep txt | wc -l)\n");
        pr("  > ф   >> ф   < ф     записать / дописать вывод в файл, взять вход из файла\n");
        pr("  2> ф   2>&1   &> ф   ошибки - в файл / туда же, куда вывод / всё в файл\n");
        pr("  а && б   а || б   а; б   б - если а удалась / не удалась / в любом случае\n");
        pr("  ИМЯ=знач  $ИМЯ  ${ИМЯ}  $?  $(команда)  ~  *.txt   переменные, код, подстановки\n");
        pr("  'как есть'  \"с $ПЕРЕМЕННЫМИ\"  \\экранирование  # комментарий\n");
        prc(term::C_DIM, "  Tab - дополнение, стрелки - история, Ctrl+C - прервать, Ctrl+L - очистить\n");
    }
}

void xMan() {
    const char* a = argN(0);
    if (!a) { pr("man <команда>\n"); return; }
    const Cmd* c = findCmd(a);
    if (!c) { prc(term::C_ERROR, "нет такой команды: "); pr(a); pr("\n"); return; }
    prc(term::C_ACCENT, c->name); if (c->alias) { prc(term::C_DIM, "  (она же "); prc(term::C_DIM, c->alias); prc(term::C_DIM, ")"); } pr("\n");
    prc(term::C_BOLD, "  Использование: "); pr(c->name); pr(" "); pr(c->args); pr("\n");
    prc(term::C_BOLD, "  Что делает:     "); pr(c->desc); pr("\n");
    prc(term::C_BOLD, "  Группа:         "); pr(CATNAMES[c->cat]); pr("\n");
    if (streq(c->name, "grep")) { pr("\n"); pr(GREP_HELP); }
    if (streq(c->name, "sed")) { pr("\n"); pr(SED_HELP); }
}

void xWhich() {
    const char* a = argN(0);
    if (!a) { pr("which <команда>\n"); return; }
    const Cmd* c = findCmd(a);
    if (c) { pr(a); pr(": встроенная команда - "); pr(c->desc); pr("\n"); return; }
    if (program::find(a)) { pr(a); pr(": программа кольца 3 (/bin)\n"); return; }
    for (int i = 0; i < deskapi::appCount(); ++i) if (streq(deskapi::appId(i), a)) { pr(a); pr(": приложение \""); pr(deskapi::appName(i)); pr("\"\n"); return; }
    prc(term::C_ERROR, "не найдено\n");
}

void runCommand();

u64 g_sudoUntil = 0;

bool sudoFresh() { return !deskapi::passwordSet() || pit::ticks() < g_sudoUntil; }
void sudoTouch() { u64 hz = pit::hz() ? pit::hz() : 1000; g_sudoUntil = pit::ticks() + 5 * 60 * hz; }

// Команда по сети (shell_ssh.inc) не бывает root никогда.
u16 curUid() { return (g_root || g_rootShell) && !g_remote ? fs::UID_ROOT : fs::UID_USER; }

const char* ownerName(u16 id) {
    switch (id) {
        case 0: return "root";
        case 5: return "tty";
        case 6: return "disk";
        case 27: return "sudo";
        case 29: return "audio";
        case 44: return "video";
        case 100: return "users";
        case fs::UID_USER: return g_login;
    }
    static char b[8]; int k = 0; char t[8]; int q = 0;
    do { t[q++] = (char)('0' + id % 10); id /= 10; } while (id);
    while (q) b[k++] = t[--q];
    b[k] = 0;
    return b;
}

int idOf(const char* name) {
    if (!name || !name[0]) return -1;
    if (name[0] >= '0' && name[0] <= '9') { int v = 0; for (const char* c = name; *c; ++c) { if (*c < '0' || *c > '9') return -1; v = v * 10 + (*c - '0'); } return v; }
    static const u16 K[] = { 0, 5, 6, 27, 29, 44, 100, fs::UID_USER };
    for (u16 k : K) if (streq(ownerName(k), name)) return k;
    return -1;
}

void denied(const char* who, const char* a) {
    prc(term::C_ERROR, who); prc(term::C_ERROR, ": "); prc(term::C_ERROR, a); prc(term::C_ERROR, ": Отказано в доступе\n");
}

bool canRead(fs::Node* f, const char* who, const char* a) {
    if (fs::permits(f, curUid(), fs::M_R)) return true;
    denied(who, a);
    return false;
}

bool allowWrite(const char* a) {
    u16 uid = curUid();
    fs::Node* n = fs::resolve(a, g_cwd);
    if (n) return n->isDir ? fs::canCreateIn(n, uid) : (fs::canWrite(n, uid) || (n->flags & fs::NF_VIRTUAL));
    fs::Node* parent; const char* name;
    if (!splitPath(a, parent, name)) return true;
    return fs::canCreateIn(parent, uid);
}

bool allowChange(const char* a) {
    fs::Node* n = fs::resolve(a, g_cwd);
    return n ? fs::canChange(n, curUid()) : allowWrite(a);
}

void sudoHint(const char* who) {
    prc(term::C_DIM, "  нужны права root: sudo "); prc(term::C_DIM, who); prc(term::C_DIM, " ...\n");
}

bool denyPath(const char* a, const char* who) {
    if (allowWrite(a)) return false;
    denied(who, a); sudoHint(who);
    return true;
}

bool denyChange(const char* a, const char* who) {
    if (allowChange(a)) return false;
    denied(who, a); sudoHint(who);
    return true;
}

// cp, mv, rm, mkdir и touch проверяют права сами, по каждому имени.
bool needsRoot() {
    const char* c = g_argv[0];
    static const char* const W[] = { "tee", "write", "append" };
    bool w = false;
    for (const char* x : W) if (streq(c, x)) w = true;
    if (!w) return false;
    int upto = (streq(c, "write") || streq(c, "append")) ? 1 : g_argc - 1;
    for (int i = 1; i <= upto && i < g_argc; ++i) {
        if (g_argv[i][0] == '-') continue;
        if (denyPath(g_argv[i], c)) return true;
    }
    return false;
}

bool parseMode(const char* spec, u16 cur, bool isDir, u16& out) {
    if (spec[0] >= '0' && spec[0] <= '7') {
        u16 v = 0;
        for (const char* c = spec; *c; ++c) { if (*c < '0' || *c > '7') return false; v = (u16)(v * 8 + (*c - '0')); }
        out = (u16)((cur & ~07777) | (v & 07777));
        return true;
    }
    u16 m = cur;
    const char* c = spec;
    while (*c) {
        u16 who = 0;
        for (; *c == 'u' || *c == 'g' || *c == 'o' || *c == 'a'; ++c)
            who |= *c == 'u' ? 04700 : *c == 'g' ? 02070 : *c == 'o' ? 01007 : 07777;
        if (!who) who = 07777;
        if (*c != '+' && *c != '-' && *c != '=') return false;
        char op = *c++;
        u16 bits = 0;
        for (; *c && *c != ','; ++c) {
            if (*c == 'r') bits |= 0444;
            else if (*c == 'w') bits |= 0222;
            else if (*c == 'x') bits |= 0111;
            else if (*c == 'X') { if (isDir || (cur & 0111)) bits |= 0111; }
            else if (*c == 's') bits |= 06000;
            else if (*c == 't') bits |= 01000;
            else return false;
        }
        bits &= who;
        if (op == '+') m |= bits;
        else if (op == '-') m &= (u16)~bits;
        else m = (u16)((m & ~(who & 0777)) | bits);
        if (*c == ',') ++c;
    }
    out = m;
    return true;
}

void chmodRec(fs::Node* n, const char* spec, bool rec, int& bad) {
    u16 nm;
    if (!parseMode(spec, n->mode, n->isDir, nm)) { ++bad; return; }
    n->mode = nm;
    fs::touch(n);
    if (rec && n->isDir) { fs::list(n); for (fs::Node* c = n->firstChild; c; c = c->nextSibling) chmodRec(c, spec, rec, bad); }
}

void xChmod() {
    bool rec = hasFlag("-R");
    const char* spec = nullptr;
    int first = 0;
    for (int i = 1; i < g_argc; ++i) if (!streq(g_argv[i], "-R")) { spec = g_argv[i]; first = i + 1; break; }
    if (!spec || first >= g_argc) { pr("chmod [-R] <права> <файл>...\n  права: 755, 644, u+x, go-w, a=r\n"); return; }
    for (int i = first; i < g_argc; ++i) {
        fs::Node* f = fs::resolve(g_argv[i], g_cwd);
        if (!f) { prc(term::C_ERROR, "chmod: нет такого файла: "); pr(g_argv[i]); pr("\n"); g_status = 1; continue; }
        if (curUid() != fs::UID_ROOT && curUid() != f->uid) { prc(term::C_ERROR, "chmod: изменение прав доступа для '"); prc(term::C_ERROR, g_argv[i]); prc(term::C_ERROR, "': Операция не позволена\n"); continue; }
        if (f->flags & (fs::NF_VIRTUAL | fs::NF_EXTERNAL)) { prc(term::C_ERROR, "chmod: "); prc(term::C_ERROR, g_argv[i]); prc(term::C_ERROR, ": права здесь не меняются\n"); continue; }
        int bad = 0;
        chmodRec(f, spec, rec, bad);
        if (bad) { prc(term::C_ERROR, "chmod: неверный режим: "); pr(spec); pr("\n"); return; }
    }
}

void chownCmd(bool groupOnly) {
    const char* who = groupOnly ? "chgrp" : "chown";
    bool rec = hasFlag("-R");
    const char* spec = nullptr;
    int first = 0;
    for (int i = 1; i < g_argc; ++i) if (!streq(g_argv[i], "-R")) { spec = g_argv[i]; first = i + 1; break; }
    if (!spec || first >= g_argc) { pr(groupOnly ? "chgrp [-R] <группа> <файл>...\n" : "chown [-R] <владелец>[:группа] <файл>...\n"); return; }
    char u[32] = {}, g[32] = {};
    if (groupOnly) strcpyN(g, spec, sizeof(g));
    else {
        int k = 0;
        for (; spec[k] && spec[k] != ':' && k < 31; ++k) u[k] = spec[k];
        u[k] = 0;
        if (spec[k] == ':') strcpyN(g, spec + k + 1, sizeof(g));
    }
    int uid = u[0] ? idOf(u) : -1, gid = g[0] ? idOf(g) : -1;
    if ((u[0] && uid < 0) || (g[0] && gid < 0)) { prc(term::C_ERROR, who); prc(term::C_ERROR, ": неизвестный пользователь или группа: "); pr(spec); pr("\n"); return; }
    if (curUid() != fs::UID_ROOT) { prc(term::C_ERROR, who); prc(term::C_ERROR, ": Операция не позволена\n"); sudoHint(who); return; }
    for (int i = first; i < g_argc; ++i) {
        fs::Node* f = fs::resolve(g_argv[i], g_cwd);
        if (!f) { prc(term::C_ERROR, who); prc(term::C_ERROR, ": нет такого файла: "); pr(g_argv[i]); pr("\n"); continue; }
        if (f->flags & (fs::NF_VIRTUAL | fs::NF_EXTERNAL)) continue;
        auto apply = [&](auto&& self, fs::Node* n) -> void {
            if (uid >= 0) n->uid = (u16)uid;
            if (gid >= 0) n->gid = (u16)gid;
            if (rec && n->isDir) for (fs::Node* c = n->firstChild; c; c = c->nextSibling) self(self, c);
        };
        apply(apply, f);
        fs::touch(f);
    }
}
void xChown() { chownCmd(false); }
void xChgrp() { chownCmd(true); }

void xGroups() {
    if (curUid() == fs::UID_ROOT) { pr("root\n"); return; }
    pr(g_login); pr(" sudo audio video users\n");
}

void sudoInline() {
    if (g_argc < 2) { pr("sudo <команда>\n"); return; }
    if (g_remote) { fail(1, "по сети не работает, только за самим компьютером"); return; }
    if (!sudoFresh()) {
        prc(term::C_ERROR, "sudo: в конвейере пароль не спросить - сначала выполните sudo -v\n");
        return;
    }
    for (int i = 0; i + 1 < g_argc; ++i) g_argv[i] = g_argv[i + 1];
    --g_argc;
    bool was = g_root; g_root = true;
    runCommand();
    g_root = was;
}

void xId() {
    if (curUid() == fs::UID_ROOT) { pr("uid=0(root) gid=0(root) группы=0(root)\n"); return; }
    pr("uid=1000("); pr(g_login); pr(") gid=1000("); pr(g_login); pr(") группы=1000(");
    pr(g_login); pr("),27(sudo),29(audio),44(video),100(users)\n");
    if (!deskapi::passwordSet()) prc(term::C_DIM, "пароль не задан, sudo работает без вопросов (задать: passwd)\n");
}

bool extCommand(const char* c) {
    const Cmd* cmd = findCmd(c);
    if (!cmd || !cmd->fn) return false;
    cmd->fn();
    return true;
}
