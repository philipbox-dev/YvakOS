// ЫвакОС - окно печати и очередь работ (см. printing.hpp). Принтер ищется по mDNS, работа
// уходит своим потоком: окно можно закрыть сразу.
#include "printing.hpp"
#include "bgjob.hpp"
#include "pdfexport.hpp"
#include "pdfview.hpp"
#include "printer_link.hpp"
#include "../doc/pdfwrite.hpp"
#include "../lib/lock.hpp"
#include "../net/ipp.hpp"
#include "../sched/sched.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/image.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
using printer::Address;
using printer::Caps;
constexpr int MAX_PRINTERS = 16, MAX_PAGES = 1000, MAX_COPIES = 99, SIDE_W = 330, POLL_MS = 200, FIND_MS = 1500;
constexpr u64 STACK = 512 * 1024;                          // разбор PDF глубоко уходит в рекурсию

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int l = (int)strlen(d); if (l < cap) scopy(d + l, s, cap - l); }
void snum(char* d, int v, int cap) { char t[12]; int k = 11; t[k] = 0; do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v); scat(d, t + k, cap); }

// ---- очередь ----
struct Work {
    Address to; Caps caps; printer::Order order;
    int* pages = nullptr;
    char name[128] = "";
    u8* data = nullptr; u64 len = 0;
    printer::Progress progress;
    const char* result = "";
    bool done = false;
    char toldNote[96] = "";                                // о какой заминке уже сказали
    Work* next = nullptr;
    ~Work() { freeBytes(data); freeBytes(pages); }
};
Lock g_lock;
Work* g_works = nullptr;                                   // первая - печатается сейчас

void worker() {
    for (;;) {
        Work* w = nullptr;
        { Guard g(g_lock); for (w = g_works; w && w->done; w = w->next) {} }
        if (!w) { sched::nap(100); continue; }
        const char* r = "Печать остановлена.";
        if (!w->progress.stop) {
            doc::pdf::Document* d = doc::pdf::Document::open(w->data, w->len);
            r = d ? printer::send(w->to, w->caps, *d, w->order, w->progress) : "Документ не открылся.";
            delete d;
        }
        Guard g(g_lock);
        w->result = r; w->done = true;
    }
}

bool enqueue(Work* w) {
    static int tid = -1;
    if (tid < 0) {
        tid = sched::create(worker, STACK);
        if (tid < 0) return false;
        sched::setName(tid, "Печать"); sched::setAnyCpu(tid);
    }
    Guard g(g_lock);
    Work** p = &g_works; while (*p) { (*p)->progress.hurry = true; p = &(*p)->next; }
    *p = w;
    return true;
}

// ---- окно ----
struct FindJob : BgJob { Address a[MAX_PRINTERS]; int n = 0; void run() override { n = printer::discover(a, MAX_PRINTERS, FIND_MS); } };
struct CapsJob : BgJob { Address a; Caps c; void run() override { printer::caps(a, c); } };

class PrintWin : public Form {
public:
    PdfView* view;
    Dropdown* list;
    TextField* pages;
    Label *lPrinter, *lState, *lPages, *lCopies, *lCount, *lQueue;
    CheckBox *cDuplex, *cColor;
    Button *bFind, *bAddr, *bLess, *bMore, *bPrint, *bCancel, *bStop;
    u8* data; u64 len;
    char doc[128];
    Address found[MAX_PRINTERS + 2];
    int n = 0, copies = 1;
    Caps caps;
    FindJob* finding = nullptr;
    CapsJob* asking = nullptr;

    PrintWin(u8* d, u64 l, const char* name) : Form("Печать", 980, 700), data(d), len(l) {
        minW = 760; minH = 520;
        scopy(doc, name && name[0] ? name : "Документ", sizeof(doc));
        PrintWin* self = this;
        view = add(new PdfView());
        view->open(data, len);
        lPrinter = add(new Label("Принтер", fonts().bodySemi));
        list = add(new Dropdown());
        list->onChange = [self](int) { self->ask(); };
        lState = add(new Label("", fonts().small)); lState->wrap = true; lState->role = 1;
        bFind = add(new Button("Искать снова", BTN_SECONDARY, "refresh-cw"));
        bFind->onClick = [self]() { self->find(); };
        bAddr = add(new Button("По адресу…", BTN_SECONDARY, "plus"));
        bAddr->onClick = [self]() { self->byAddress(); };
        lPages = add(new Label("Страницы", fonts().bodySemi));
        pages = add(new TextField("Все, или 1-3, 5"));
        pages->onChange = [self]() { self->buttons(); };
        lCopies = add(new Label("Копии", fonts().bodySemi));
        bLess = add(new Button("", BTN_ICON, "minus")); bLess->onClick = [self]() { self->setCopies(self->copies - 1); };
        bMore = add(new Button("", BTN_ICON, "plus")); bMore->onClick = [self]() { self->setCopies(self->copies + 1); };
        lCount = add(new Label("1", fonts().bodySemi, AL_CENTER | AL_VCENTER));
        cDuplex = add(new CheckBox("На обеих сторонах", cfgInt("print.duplex", 0) != 0));
        cColor = add(new CheckBox("В цвете", cfgInt("print.color", 1) != 0));
        bPrint = add(new Button("Печать", BTN_PRIMARY, "printer"));
        bPrint->onClick = [self]() { self->go(); };
        bCancel = add(new Button("Закрыть", BTN_GHOST));
        bCancel->onClick = [self]() { self->close(); };
        lQueue = add(new Label("", fonts().small)); lQueue->wrap = true;
        bStop = add(new Button("Остановить", BTN_DANGER, "x"));
        bStop->onClick = []() { Guard g(g_lock); if (g_works) g_works->progress.stop = true; };
        remember();
        find();
        if (n) ask();
        queue();
        layout();
        setTimer(POLL_MS);
        setFocus(bPrint);
    }
    ~PrintWin() override { bgRelease(finding); bgRelease(asking); freeBytes(data); }

    void addPrinter(const Address& a) {
        for (int i = 0; i < n; ++i) if (!strcmp(found[i].url, a.url)) { found[i] = a; return; }
        if (n < MAX_PRINTERS + 2) found[n++] = a;
    }
    // Прошлый принтер стоит в списке сразу, ещё до ответа сети.
    void remember() {
        Address a;
        if (printer::parseAddress(cfg("print.url"), a)) { if (cfg("print.name")[0]) scopy(a.name, cfg("print.name"), sizeof(a.name)); addPrinter(a); }
        if (printer::parseAddress(cfg("print.own"), a)) addPrinter(a);
        fill(n ? found[0].url : "");
    }
    void fill(const char* url) {
        char keep[128]; scopy(keep, url, sizeof(keep));
        list->n = 0; list->selected = 0;
        for (int i = 0; i < n; ++i) { list->add(found[i].name); if (!strcmp(found[i].url, keep)) list->selected = i; }
        if (!n) list->add(locale::tr("Ищу принтеры…"));
        list->enabled = n > 0;
        invalidate();
    }
    void find() {
        bgRelease(finding);
        finding = new FindJob();
        if (!bgStart(finding)) { delete finding; finding = nullptr; }
        buttons();
    }
    void ask() {
        bgRelease(asking); asking = nullptr;
        caps = Caps{};
        if (n) { asking = new CapsJob(); asking->a = found[list->selected]; if (!bgStart(asking)) { delete asking; asking = nullptr; } }
        buttons();
    }
    void byAddress() {
        PrintWin* self = this;
        inputBox(this, "Принтер по адресу", "Адрес в сети, например 192.168.1.50", "", [self](const char* s) {
            Address a;
            if (!printer::parseAddress(s, a)) { messageBox(self, "Печать", "Такой адрес не подходит. Нужен вид 192.168.1.50 или ipp://адрес/путь.", "ОК", DLG_WARN, nullptr); return; }
            self->addPrinter(a);
            setCfg("print.own", a.url);
            self->fill(a.url);
            self->ask();
        });
    }
    void setCopies(int c) {
        copies = c < 1 ? 1 : c > MAX_COPIES ? MAX_COPIES : c;
        char t[8] = ""; snum(t, copies, sizeof(t));
        lCount->setText(t);
        buttons();
    }
    int chosen(int* out) const { return net::ipp::pageList(pages->value(), view->pages(), out, MAX_PAGES); }

    void onTimer() override {
        Form::onTimer();
        if (finding && finding->finished()) {
            const bool first = !n;
            char was[128]; scopy(was, n ? found[list->selected].url : "", sizeof(was));
            for (int i = 0; i < finding->n; ++i) addPrinter(finding->a[i]);
            bgRelease(finding); finding = nullptr;
            fill(was);
            if (first && n) ask();
            if (!n) { list->n = 0; list->add(locale::tr("Принтеров не нашлось")); }
            buttons();
        }
        if (asking && asking->finished()) {
            caps = asking->c;
            bgRelease(asking); asking = nullptr;
            buttons();
        }
        queue();
    }
    void queue() {
        char t[256] = ""; bool any = false;
        {
            Guard g(g_lock);
            Work* w = g_works; while (w && w->done) w = w->next;
            if (w) {
                any = true;
                scopy(t, locale::part("Печатается: "), sizeof(t)); scat(t, w->name, 160);
                if (w->progress.note[0]) { scat(t, ". ", sizeof(t)); scat(t, locale::part(w->progress.note), sizeof(t)); }
                else if (!w->progress.sent && w->progress.page) { scat(t, locale::part(", лист "), sizeof(t)); snum(t, w->progress.page, sizeof(t)); scat(t, locale::part(" из "), sizeof(t)); snum(t, w->order.count, sizeof(t)); }
            }
        }
        if (strcmp(t, lQueue->text)) { lQueue->setText(t); invalidate(); }
        if (bStop->visible != any) { bStop->visible = lQueue->visible = any; layout(); }
    }
    void buttons() {
        int* p = (int*)allocBytes(MAX_PAGES * sizeof(int));
        int k = p ? chosen(p) : 0;
        freeBytes(p);
        char t[256] = "";
        if (asking) scopy(t, locale::tr("Спрашиваю принтер…"), sizeof(t));
        else if (caps.error[0]) scopy(t, locale::tr(caps.error), sizeof(t));
        else if (caps.ok) {
            scopy(t, locale::tr(caps.trouble[0] ? caps.trouble : "Готов"), sizeof(t));
            if (caps.toner >= 0) { scat(t, locale::part(", тонера "), sizeof(t)); snum(t, caps.toner, sizeof(t)); scat(t, "%", sizeof(t)); }
        } else if (!n && !finding) scopy(t, locale::tr("Проверьте, что принтер включён и в той же сети. Можно ввести его адрес."), sizeof(t));
        if (k < 0) { scopy(t, locale::tr("Не понял номера страниц. Пример: 1-3, 5"), sizeof(t)); }
        lState->setText(t);
        cDuplex->enabled = caps.ok && caps.duplex;
        cColor->visible = caps.ok && caps.color;
        bFind->enabled = !finding;
        bPrint->enabled = caps.ok && k > 0 && view->pages() > 0;
        bLess->enabled = copies > 1;
        invalidate();
    }
    void go() {
        if (!caps.ok || !data) return;
        Work* w = new Work();
        if (!w) return;
        w->pages = (int*)allocBytes(MAX_PAGES * sizeof(int));
        int k = w->pages ? chosen(w->pages) : 0;
        if (k < 1) { delete w; return; }
        w->to = found[list->selected]; w->caps = caps;
        scopy(w->name, doc, sizeof(w->name));
        w->order.copies = copies; w->order.duplex = cDuplex->on && caps.duplex; w->order.color = cColor->on && caps.color;
        w->order.pages = w->pages; w->order.count = k; w->order.name = w->name;
        w->data = data; w->len = len; data = nullptr;
        setCfg("print.url", w->to.url); setCfg("print.name", w->to.name);
        setCfgInt("print.duplex", cDuplex->on); if (caps.color) setCfgInt("print.color", cColor->on);
        if (!enqueue(w)) { delete w; messageBox(nullptr, "Печать", "Не хватило памяти.", "ОК", DLG_ERROR, nullptr); }
        else notifyQuiet("Печать", "Отправляю на принтер", "app-docs");
        close();
    }

    void layout() override {
        int h = clientH(), x = clientW() - SIDE_W + 16, w = SIDE_W - 32, y = 16;
        view->setRect(Rect(0, 0, clientW() - SIDE_W, h));
        lPrinter->r = Rect(x, y, w, 24); y += 28;
        list->r = Rect(x, y, w, 38); y += 44;
        lState->r = Rect(x, y, w, 52); y += 58;
        bFind->r = Rect(x, y, w / 2 + 8, 34); bAddr->r = Rect(x + w / 2 + 14, y, w / 2 - 14, 34); y += 52;
        lPages->r = Rect(x, y, w, 24); y += 28;
        pages->r = Rect(x, y, w, 38); y += 52;
        lCopies->r = Rect(x, y, 100, 38); bLess->r = Rect(x + w - 124, y, 38, 38); lCount->r = Rect(x + w - 84, y, 44, 38); bMore->r = Rect(x + w - 38, y, 38, 38); y += 50;
        cDuplex->r = Rect(x, y, w, 30); y += 34;
        cColor->r = Rect(x, y, w, 30);
        bPrint->r = Rect(x, h - 56, w / 2 + 20, 40); bCancel->r = Rect(x + w / 2 + 28, h - 56, w / 2 - 28, 40);
        bStop->r = Rect(x, h - 106, 150, 34); lQueue->r = Rect(x, h - 162, w, 50);
        invalidate();
    }
    void paintContent(Painter& p) override { p.vline(clientW() - SIDE_W, 0, clientH(), theme().divider); }
    void onEscape() override { close(); }
};
}

void printTick() {
    static u64 last = 0;
    if (!g_works || wm::nowMs() - last < (u64)POLL_MS) return;
    last = wm::nowMs();
    Work* w = nullptr; char note[96] = "";
    {
        Guard g(g_lock);
        w = g_works;
        if (w && !w->done) { if (strcmp(w->toldNote, w->progress.note)) { scopy(w->toldNote, w->progress.note, sizeof(w->toldNote)); scopy(note, w->toldNote, sizeof(note)); } w = nullptr; }
        else if (w) g_works = w->next;
    }
    if (note[0]) notify("Печать", note, "app-docs", N_WARN);
    if (!w) return;
    notify("Печать", w->result[0] ? w->result : "Напечатано", "app-docs", w->result[0] ? N_WARN : N_INFO);
    delete w;
}

void printPdf(Window* owner, u8* pdf, u64 len, const char* name) {
    if (!pdf) { messageBox(owner, "Печать", "Печатать нечего.", "ОК", DLG_WARN, nullptr); return; }
    PrintWin* w = new PrintWin(pdf, len, name);
    w->setIcon("app-docs");
    w->centerOn(owner);
    wm::add(w, true);
}
void printRich(Window* owner, RichEdit& ed, const char* name) { u64 n = 0; u8* d = richToPdf(ed, name, n); printPdf(owner, d, n, name); }
void printPlain(Window* owner, const char* text, int len, const char* name) { u64 n = 0; u8* d = plainToPdf(text, len, name, n); printPdf(owner, d, n, name); }

void printImage(Window* owner, const Surface& pic, const char* name) {
    constexpr float A = 595.276f, B = 841.89f, EDGE = 24;
    u64 jn = 0, n = 0;
    u8* j = pic.px ? encodeJpeg(pic, 92, jn) : nullptr;
    u8* d = nullptr;
    if (j) {
        const bool wide = pic.w > pic.h;
        const float pw = wide ? B : A, ph = wide ? A : B;
        float k = (pw - 2 * EDGE) / (float)pic.w, k2 = (ph - 2 * EDGE) / (float)pic.h;
        if (k2 < k) k = k2;
        const float w = (float)pic.w * k, h = (float)pic.h * k;
        doc::PdfWriter out([](void*, int, u32, doc::PdfGlyph&) { return false; }, nullptr, 64);
        out.beginPage(pw, ph);
        out.jpeg(j, jn, pic.w, pic.h, (pw - w) / 2, (ph - h) / 2, w, h);
        d = out.finish(name, n);
        freeBytes(j);
    }
    printPdf(owner, d, n, name);
}
}
