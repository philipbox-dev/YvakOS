// ЫвакОС - разговор с принтером (см. printer_link.hpp).
#include "printer_link.hpp"
#include "../doc/pwg.hpp"
#include "../lib/klog.hpp"
#include "../net/ipp.hpp"
#include "../net/net.hpp"
#include "../sched/sched.hpp"
#include "../ui/core.hpp"

namespace yvak::desk::printer {
namespace {
using namespace net::ipp;
constexpr u32 MDNS_IP = 0xE00000FB;
constexpr int MDNS_PORT = 5353, IPP_PORT = 631, OUT_CAP = 32768, REPLY_CAP = 4 << 20;
constexpr int SEND_STEP_MS = 5000, STALL_MS = 10 * 60 * 1000;   // принтер без бумаги подолгу не берёт данные
constexpr int REPLY_MS = 120 * 1000, WATCH_MS = 5 * 60 * 1000, WATCH_STEP_MS = 2000;
constexpr int BASE_DPI = 300;

void put(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void put(char* d, const u8* s, int n, int cap) { int i = 0; for (; i < n && i < cap - 1; ++i) d[i] = (char)(s[i] < 32 ? ' ' : s[i]); d[i] = 0; }

// Соединение, в которое тело запроса уходит кусками (Transfer-Encoding: chunked).
struct Link {
    int s = -1;
    u8* buf = nullptr;
    int n = 0;
    Progress* p = nullptr;
    bool failed = false;
    ~Link() { if (s >= 0) net::tcpClose(s); ui::freeBytes(buf); }

    bool raw(const u8* d, int len) {
        int done = 0, idle = 0;
        while (done < len && !failed) {
            if (p && p->stop) { failed = true; break; }
            int k = net::tcpSend(s, d + done, len - done, SEND_STEP_MS);
            if (k > 0) { done += k; idle = 0; }
            else if (k == -2 && (idle += SEND_STEP_MS) < STALL_MS) continue;
            else failed = true;
        }
        return !failed;
    }
    bool flush() {
        if (!n) return !failed;
        char h[12]; int k = 0;
        for (int sh = 28; sh >= 0; sh -= 4) { int v = n >> sh & 15; if (v || k || !sh) h[k++] = (char)(v < 10 ? '0' + v : 'a' + v - 10); }
        h[k++] = '\r'; h[k++] = '\n';
        bool ok = raw((const u8*)h, k) && raw(buf, n) && raw((const u8*)"\r\n", 2);
        n = 0;
        return ok;
    }
    bool write(const u8* d, u64 len) {
        while (len && !failed) {
            u64 k = len < (u64)(OUT_CAP - n) ? len : (u64)(OUT_CAP - n);
            memcpy(buf + n, d, k); n += (int)k; d += k; len -= k;
            if (n == OUT_CAP) flush();
        }
        return !failed;
    }
    bool open(const Address& a, const Request& q) {
        char host[128]; int k = 0;
        for (; a.url[k] && a.url[k] != '/' && k < 127; ++k) host[k] = a.url[k];
        host[k] = 0;
        const char* path = a.url + k;
        int colon = k; while (colon > 0 && host[colon] != ':') --colon;
        int port = IPP_PORT;
        char name[128]; put(name, host, sizeof(name));
        if (colon) { name[colon] = 0; port = 0; for (int i = colon + 1; host[i] >= '0' && host[i] <= '9'; ++i) port = port * 10 + (host[i] - '0'); }
        u32 ip = 0;
        if (port < 1 || port > 65535 || (!net::parseIp(name, ip) && !net::resolve(name, ip))) return false;
        buf = (u8*)ui::allocBytes(OUT_CAP);
        if (!buf || (s = net::tcpConnectDirect(ip, (u16)port, 6000)) < 0) return false;
        doc::Text h;
        h.add("POST "); h.add(*path ? path : "/ipp/print"); h.add(" HTTP/1.1\r\nHost: "); h.add(host);
        h.add("\r\nUser-Agent: YvakOS\r\nContent-Type: application/ipp\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n");
        return raw((const u8*)h.data(), (int)h.size()) && write((const u8*)q.data(), q.size());
    }
    bool finish(doc::Text& body) {
        flush(); raw((const u8*)"0\r\n\r\n", 5);
        // Отказавший принтер отвечает и закрывает соединение, не дослушав: ответ читаем в любом случае.
        doc::Text in; int status = 0; u8 t[4096];
        for (int waited = 0; waited < REPLY_MS;) {
            if (p && p->stop) return false;
            int k = net::tcpRecv(s, t, sizeof(t), 1000);
            if (k == -2) { waited += 1000; continue; }
            if (k > 0 && (in.size() + (u64)k > REPLY_CAP || !in.append((const char*)t, (u64)k))) return false;
            int r = httpReply((const u8*)in.data(), in.size(), k <= 0, status, body);
            if (r) return r > 0 && status == 200;
            if (k <= 0) return false;
        }
        return false;
    }
};

void uriOf(const Address& a, char* out, int cap) { put(out, "ipp://", cap); put(out + 6, a.url, cap - 6); }

const char* reason(const u8* v, int n) {
    static const struct { const char* key; const char* text; } R[] = {
        { "media-jam", "Замялась бумага" }, { "media-empty", "Кончилась бумага" }, { "media-needed", "Нужна бумага" },
        { "door-open", "Открыта крышка" }, { "cover-open", "Открыта крышка" }, { "toner-empty", "Кончился тонер" },
        { "marker-supply-empty", "Кончились чернила или тонер" }, { "input-tray-missing", "Нет лотка с бумагой" }, { "paused", "Принтер на паузе" },
        { "output-area-full", "Выходной лоток полон" },
    };
    for (auto& r : R) { int k = (int)strlen(r.key); if (n >= k && !memcmp(v, r.key, (u64)k)) return r.text; }
    return nullptr;
}

// Лист картинкой: страница PDF вписана, лежачая повёрнута.
struct Sheet {
    ui::Surface s;
    int w, h, zoom;                                        // лист в точках картинки, zoom - точек принтера на одну
    bool turned = false;
    int ox = 0, oy = 0, pw = 0, ph = 0;
    ~Sheet() { s.release(); }

    bool draw(doc::pdf::Document& d, int page, int dpi) {
        float a = 595, b = 842;
        d.pageSize(page, a, b);
        turned = a > b;
        float mw = turned ? b : a, mh = turned ? a : b, k = (float)dpi / 72;
        // Чужой формат ужимается до листа, свой печатается точь-в-точь.
        if (mw * k > (float)w * 1.01f) k = (float)w / mw;
        if (mh * k > (float)h * 1.01f) k = (float)h / mh;
        if (!d.render(page, s, k)) return false;
        pw = turned ? s.h : s.w; ph = turned ? s.w : s.h;
        ox = (w - pw) / 2; oy = (h - ph) / 2;
        return true;
    }
    void row(int y, bool flipX, bool flipY, const Caps& c, bool color, u8* out) const {
        const int b = color ? 3 : 1;
        const u8 white = !color && !c.sgray ? 0 : 255;
        memset(out, white, (u64)(w * zoom * b));
        int sy = (flipY ? h - 1 - y : y) - oy;
        if (sy < 0 || sy >= ph) return;
        for (int x = 0; x < w; ++x) {
            int sx = (flipX ? w - 1 - x : x) - ox;
            if (sx < 0 || sx >= pw) continue;
            u32 v = turned ? s.row(s.h - 1 - sx)[sy] : s.row(sy)[sx];
            u32 r = v >> 16 & 255, g = v >> 8 & 255, l = v & 255;
            u8 gray = (u8)((r * 77 + g * 150 + l * 29 + 128) >> 8);
            for (int z = 0; z < zoom; ++z) {
                u8* q = out + (x * zoom + z) * b;
                if (color) { q[0] = (u8)r; q[1] = (u8)g; q[2] = (u8)l; } else q[0] = white ? gray : (u8)(255 - gray);
            }
        }
    }
};

bool sink(void* c, const u8* d, u64 n) { return static_cast<Link*>(c)->write(d, n); }

const char* pagesOut(Link& l, const Caps& c, doc::pdf::Document& d, const Order& o, Progress& p) {
    const bool a4 = c.a4 || !c.letter;
    Sheet sheet;
    sheet.zoom = c.dpi / BASE_DPI > 0 ? c.dpi / BASE_DPI : 1;
    const int dpi = c.dpi / sheet.zoom;
    sheet.w = a4 ? (210 * dpi * 10 + 127) / 254 : 85 * dpi / 10; sheet.h = a4 ? (297 * dpi * 10 + 127) / 254 : 11 * dpi;
    doc::PwgPage g;
    g.width = sheet.w * sheet.zoom; g.height = sheet.h * sheet.zoom; g.dpi = c.dpi;
    if (!a4) { g.points[0] = 612; g.points[1] = 792; g.sizeName = "na_letter_8.5x11in"; }
    g.color = o.color; g.inkBlack = !c.sgray; g.duplex = o.duplex; g.pages = o.count;
    const u64 line = (u64)g.width * (o.color ? 3 : 1);
    u8* cur = (u8*)ui::allocBytes(line * 2);
    if (!cur) return "Не хватило памяти.";
    u8* prev = cur + line;
    doc::PwgWriter w(sink, &l);
    const char* bad = "";
    w.start();
    for (int i = 0; i < o.count && !bad[0] && !l.failed; ++i) {
        p.page = i + 1;
        if (!sheet.draw(d, o.pages[i], dpi)) { bad = "Страница не нарисовалась."; break; }
        const bool back = o.duplex && (i & 1);
        g.flipX = back && !strcmp(c.back, "rotated");
        g.flipY = back && (!strcmp(c.back, "rotated") || !strcmp(c.back, "flipped"));
        w.beginPage(g);
        for (int y = 0; y < sheet.h && !l.failed; ++y) {
            sheet.row(y, g.flipX, g.flipY, c, o.color, cur);
            for (int z = 0; z < sheet.zoom; ++z) if (!w.row(cur, prev)) break;
            if (!(y & 63)) sched::yield();
        }
        w.endPage(prev);
    }
    ui::freeBytes(cur);
    return bad;
}

void cancelJob(const Address& a, int job) {
    char uri[160]; uriOf(a, uri, sizeof(uri));
    Request x(OP_CANCEL_JOB, uri); x.number(T_INTEGER, "job-id", (u32)job); x.end();
    Link l; doc::Text y;
    if (l.open(a, x)) l.finish(y);
}

// Остановили на полпути: номера работы ещё нет, а принтер уже печатает присланное. Последняя
// незаконченная работа с нашим именем и названием документа и есть она.
void cancelUnnumbered(const Address& a, const char* name) {
    char uri[160]; uriOf(a, uri, sizeof(uri));
    Request q(OP_GET_JOBS, uri);
    q.text(T_KEYWORD, "which-jobs", "not-completed");
    static const char* const WANT[] = { "job-id", "job-name", "job-originating-user-name" };
    for (int i = 0; i < 3; ++i) q.text(T_KEYWORD, i ? "" : "requested-attributes", WANT[i]);
    q.end();
    Link l; doc::Text r;
    if (!l.open(a, q) || !l.finish(r)) return;
    int best = 0, id = 0; bool ours = false, named = false; u16 code = 0;
    auto close = [&]() { if (ours && named && id > best) best = id; id = 0; ours = named = false; };
    parse((const u8*)r.data(), r.size(), code, [&](const char* n, u8, const u8* v, int k) {
        // Работы идут подряд: повтор любого поля - началась следующая.
        if (!strcmp(n, "job-id")) { if (id) close(); id = (int)num(v, k); }
        else if (!strcmp(n, "job-name")) named = is(v, k, name);
        else if (!strcmp(n, "job-originating-user-name")) ours = is(v, k, USER);
    });
    close();
    klog::f("печать: остановлена на полпути, работа %d\n", best);
    if (best) cancelJob(a, best);
}

const char* const SENT_ONLY = "Принтер принял работу, но не сообщил, что закончил.";

int jobState(const Address& a, int job, char* note) {
    char uri[160]; uriOf(a, uri, sizeof(uri));
    Request q(OP_GET_JOB, uri); q.number(T_INTEGER, "job-id", (u32)job); q.end();
    Link l; doc::Text r; int st = -1; u16 code;
    if (!l.open(a, q) || !l.finish(r)) return -1;
    parse((const u8*)r.data(), r.size(), code, [&](const char* n, u8, const u8* v, int k) { if (!strcmp(n, "job-state")) st = (int)num(v, k); });
    Caps c; if (caps(a, c)) put(note, c.trouble, 96);
    return code < 0x100 ? st : -2;
}
}

bool parseAddress(const char* s, Address& a) {
    while (*s == ' ') ++s;
    static const char* const PREFIX[] = { "ipp://", "http://" };
    for (const char* pre : PREFIX) if (!strncmp(s, pre, strlen(pre))) s += strlen(pre);
    char t[128]; put(t, s, sizeof(t));
    int n = (int)strlen(t); while (n && (t[n - 1] == ' ' || t[n - 1] == '/')) t[--n] = 0;
    int slash = 0; bool port = false;
    while (t[slash] && t[slash] != '/') { char c = t[slash]; if (c == ':') port = true; else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-')) return false; ++slash; }
    for (int i = slash; t[i]; ++i) if ((u8)t[i] <= 32 || (u8)t[i] > 126) return false;
    if (!slash) return false;
    char rest[128]; put(rest, t[slash] ? t + slash : "/ipp/print", sizeof(rest)); t[slash] = 0;
    put(a.name, t, sizeof(a.name));
    put(a.url, t, sizeof(a.url));
    auto more = [&](const char* x) { int l = (int)strlen(a.url); put(a.url + l, x, (int)sizeof(a.url) - l); };
    if (!port) more(":631");
    more(rest);
    return true;
}

int discover(Address* out, int cap, int ms) {
    struct Got { Address* out; int cap, n; } got = { out, cap, 0 };
    u8 q[64]; int n = mdnsQuery(q);
    net::udpAskAll(MDNS_IP, MDNS_PORT, q, n, ms, [](void* c, u32 ip, const u8* d, int len) {
        Got& g = *static_cast<Got*>(c);
        Found f[8]; int k = mdnsParse(d, len, f, 8);
        for (int i = 0; i < k && g.n < g.cap; ++i) {
            char t[128], num[8]; net::ipStr(ip, t);
            int l = (int)strlen(t), m = 0; u16 p = f[i].port;
            t[l++] = ':'; do { num[m++] = (char)('0' + p % 10); p /= 10; } while (p); while (m) t[l++] = num[--m];
            t[l++] = '/'; put(t + l, f[i].path[0] == '/' ? f[i].path + 1 : f[i].path, (int)sizeof(t) - l);
            Address a;
            if (!parseAddress(t, a)) continue;
            put(a.name, (const u8*)f[i].name, (int)strlen(f[i].name), sizeof(a.name));
            bool dup = false;
            for (int j = 0; j < g.n; ++j) dup |= !strcmp(g.out[j].url, a.url);
            if (!dup) g.out[g.n++] = a;
        }
    }, &got);
    return got.n;
}

bool caps(const Address& a, Caps& c) {
    char uri[160]; uriOf(a, uri, sizeof(uri));
    Request q(OP_GET_PRINTER, uri); q.end();
    Link l; doc::Text r;
    c = Caps{};
    if (!l.open(a, q)) { put(c.error, "Принтер не отвечает. Он включён?", sizeof(c.error)); return false; }
    if (!l.finish(r)) { put(c.error, "Принтер ответил непонятно.", sizeof(c.error)); return false; }
    u16 code = 0; bool accepts = true;
    // Растр принтер может понимать и в 300 точек, а печатать только в 600: годится то, что есть в обоих списках.
    static const int DPI[] = { BASE_DPI, 600, 200, 400, 1200, 150 };
    constexpr int DPIS = 6; int raster = 0, engine = 0;
    bool ok = parse((const u8*)r.data(), r.size(), code, [&](const char* n, u8 tag, const u8* v, int k) {
        auto at = [&](const char* s) { return !strcmp(n, s); };
        auto has = [&](const char* s) { int z = (int)strlen(s); return k >= z && !memcmp(v, s, (u64)z); };
        if (at("document-format-supported")) c.pwg |= is(v, k, "image/pwg-raster");
        else if (at("sides-supported")) c.duplex |= is(v, k, "two-sided-long-edge");
        else if (at("pwg-raster-document-type-supported")) { c.sgray |= is(v, k, "sgray_8"); c.black |= is(v, k, "black_8"); c.color |= is(v, k, "srgb_8"); }
        else if (tag == T_RESOLUTION && k >= 9 && v[8] == 3 && num(v, k) == num(v + 4, k - 4)) {
            const int x = (int)num(v, k);
            for (int z = 0; z < DPIS; ++z) if (x == DPI[z]) { if (at("pwg-raster-document-resolution-supported")) raster |= 1 << z; else if (at("printer-resolution-supported")) engine |= 1 << z; }
        }
        else if (at("pwg-raster-document-sheet-back")) put(c.back, v, k, sizeof(c.back));
        else if (at("media-ready")) { c.a4 |= has("iso_a4_"); c.letter |= has("na_letter_"); }
        else if (at("marker-levels") && c.toner < 0) { int t = (int)num(v, k); if (t >= 0 && t <= 100) c.toner = t; }
        else if (at("printer-make-and-model") || (at("printer-info") && !c.name[0])) put(c.name, v, k, sizeof(c.name));
        else if (at("printer-is-accepting-jobs")) accepts = k == 1 && v[0];
        else if (at("printer-state-reasons") && !c.trouble[0]) { if (const char* t = reason(v, k)) put(c.trouble, t, sizeof(c.trouble)); }
    });
    if (!ok || code >= 0x100) { put(c.error, "Принтер ответил непонятно.", sizeof(c.error)); return false; }
    const int both = raster & engine ? raster & engine : raster ? raster : engine ? engine : 1;
    for (int z = DPIS - 1; z >= 0; --z) if (both >> z & 1) c.dpi = DPI[z];
    if (!c.pwg || !(c.sgray || c.black || c.color)) { put(c.error, "Принтер не понимает PWG Raster, печатать на нём пока нельзя.", sizeof(c.error)); return false; }
    if (!accepts) put(c.trouble, "Принтер не принимает работы", sizeof(c.trouble));
    c.ok = true;
    return true;
}

const char* send(const Address& a, const Caps& c, doc::pdf::Document& d, const Order& o, Progress& p) {
    char uri[160]; uriOf(a, uri, sizeof(uri));
    Order real = o; if (!c.color) real.color = false; else if (!c.sgray && !c.black) real.color = true;
    if (!c.duplex || o.count < 2) real.duplex = false;
    Request q(OP_PRINT_JOB, uri);
    q.text(T_NAME, "job-name", o.name[0] ? o.name : "document");
    q.text(T_MIME, "document-format", "image/pwg-raster");
    q.group(T_JOB);
    if (o.copies > 1) q.number(T_INTEGER, "copies", (u32)o.copies);
    q.text(T_KEYWORD, "sides", real.duplex ? "two-sided-long-edge" : "one-sided");
    // Без этих двух принтер берёт своё: часто Letter и 600 точек, и лист A4 застревает.
    q.text(T_KEYWORD, "media", c.a4 || !c.letter ? "iso_a4_210x297mm" : "na_letter_8.5x11in");
    const u8 dpi[9] = { 0, 0, (u8)(c.dpi >> 8), (u8)c.dpi, 0, 0, (u8)(c.dpi >> 8), (u8)c.dpi, 3 };
    q.value(T_RESOLUTION, "printer-resolution", dpi, 9);
    q.end();
    doc::Text r;
    bool halted = false;
    {
        Link l; l.p = &p;
        if (!l.open(a, q)) return "Принтер не отвечает.";
        const char* bad = pagesOut(l, c, d, real, p);
        if (bad[0]) return bad;
        bool ok = l.finish(r);
        halted = p.stop;
        if (!halted && !ok) return "Принтер не ответил на работу.";
    }
    if (halted) { sched::nap(300); cancelUnnumbered(a, o.name[0] ? o.name : "document"); return "Печать остановлена."; }
    u16 code = 0; int job = 0;
    if (!parse((const u8*)r.data(), r.size(), code, [&](const char* n, u8, const u8* v, int k) { if (!strcmp(n, "job-id")) job = (int)num(v, k); }) || code >= 0x100) {
        klog::f("печать: принтер отказал, код %x\n", code);
        return code == 0x40A ? "Принтер не принял такой формат." : code == 0x507 ? "Принтер занят, попробуйте позже." : "Принтер отказался печатать.";
    }
    klog::f("печать: работа %d отправлена, листов %d\n", job, o.count);
    p.job = job; p.sent = true;
    // Ждём, пока выйдет бумага: только так видно, что она кончилась или замялась.
    int lost = 0;
    for (int t = 0; job && t < WATCH_MS; t += WATCH_STEP_MS) {
        if (p.stop) {
            cancelJob(a, job);
            return "Печать остановлена.";
        }
        int st = jobState(a, job, p.note);
        if (st == 9 || st == -2) return "";                // закончена, или принтер о ней уже забыл
        if (st == 7) return "Печать отменена на принтере.";
        if (st == 8) return "Принтер прервал печать.";
        if ((st < 0 && ++lost > 5) || p.hurry) break;
        sched::nap(WATCH_STEP_MS);
    }
    return SENT_ONLY;                                      // что лист вышел, принтер так и не сказал
}
}
