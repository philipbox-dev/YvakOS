/* ЫвакОС - запуск программ X11 (GTK, JUCE, Tauri) в окне ЫвакОС.
 *
 *     yx11 [-t заголовок] программа [аргументы...]
 *
 * Поднимает свой Xvfb, запускает программу с DISPLAY на нём и показывает её экран в окне
 * /dev/yvak/window. Кадр берётся прямо из буфера Xvfb (-fbdir, общий mmap файла), о
 * перерисовке говорит DAMAGE. Мышь и клавиши уходят в X через XTEST. Сам yx11 работает
 * простым оконным менеджером: главное окно программы занимает всё окно ЫвакОС, диалоги
 * встают по центру, фокус у последнего показанного.
 * Указатель X спрятан: вид курсора программы (по имени из темы) уходит окну ЫвакОС,
 * и над окном остаётся один указатель нужной формы.
 * Конец программы - конец yx11. Крестик окна ЫвакОС - WM_DELETE_WINDOW программе (она
 * может спросить про сохранение); второй крестик через пару секунд - SIGTERM.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xfixes.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "yvakwin.h"

/* Экран X в пикселях. YVAK_SCALE (пикселей на точку ЫвакОС, от ядра): на 200% окна
 * вдвое больше в пикселях, а программам ставим Xft.dpi 192 и GDK_SCALE 2. */
static int scale = 1, scrW = 2560, scrH = 1600;
#define SCREEN_W scrW
#define SCREEN_H scrH
#define FRAME_MS 33           /* не чаще 30 кадров в секунду */
#define MAX_TOPS 32
#define CLOSE_AGAIN_MS 2000   /* второй крестик не раньше - уже настойчивая просьба: SIGTERM */

static Display* dpy;
static Window root;
static int winFd = -1;
static int opened;
static int winW = 1024, winH = 700;
static uint8_t* fb;           /* файл Xvfb_screen0 */
static size_t fbSize;
static uint32_t fbStride, fbOff;
static uint8_t* frameBuf;
static Window tops[MAX_TOPS];  /* показанные окна верхнего уровня, последнее - сверху */
static int ntops;
static Window mainWin;
static Atom aProtocols, aDelete, aNetName, aUtf8;
static pid_t xvfbPid, appPid;
static int dirty = 1;
static long long lastFrame;
static unsigned heldMods;      /* какие модификаторы yx11 сам держит нажатыми в X */
static KeyCode spareCode;      /* свободная клавиша для символов не из раскладки */
static int fixesBase;           /* XFIXES: события смены указателя */
static void cursorChanged(void);
static const char* appTitle;   /* заголовок, пока программа не назвала окно сама */
#define MAIN_MIN_W 300         /* меньше - служебные окна и заставки, не главное */
#define MAIN_MIN_H 200

static long long nowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void writeAll(const void* p, size_t n) {
    if (winFd < 0) return;                       /* YX11_HEADLESS: окна нет */
    const uint8_t* b = p;
    while (n) {
        ssize_t r = write(winFd, b, n);
        if (r < 0) { if (errno == EINTR) continue; return; }
        b += r; n -= (size_t)r;
    }
}

static long long openAt;        /* когда открыть окно ЫвакОС: программа успела выставить размер */
#define OPEN_DELAY_MS 500
#define MIN_W (1024 * scale)
#define MIN_H (700 * scale)

static void openWindow(int w, int h) {
    if (opened) return;
    if (w < MIN_W) w = MIN_W;
    if (h < MIN_H) h = MIN_H;
    if (w > SCREEN_W) w = SCREEN_W;
    if (h > SCREEN_H) h = SCREEN_H;
    winW = w; winH = h;
    struct yw_open o = { YW_OPEN, (uint32_t)w, (uint32_t)h, YW_SELFCLOSE };
    writeAll(&o, sizeof o);
    opened = 1;
    dirty = 1;
}

static void sendTitle(const char* s) {
    if (!s) return;
    struct yw_title t = { YW_TITLE, (uint32_t)strlen(s) };
    writeAll(&t, sizeof t);
    writeAll(s, t.len);
}

/* ---- буфер кадра Xvfb ---- */

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int mapFramebuffer(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < 100) { close(fd); return -1; }
    fbSize = (size_t)st.st_size;
    fb = mmap(NULL, fbSize, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (fb == MAP_FAILED) { fb = NULL; return -1; }
    /* Заголовок XWD: поля по 4 байта, старший байт первым. */
    uint32_t hdr = be32(fb), bpl = be32(fb + 48), ncolors = be32(fb + 76), bpp = be32(fb + 44);
    if (bpp != 32 || bpl < SCREEN_W * 4) {
        fprintf(stderr, "yx11: буфер Xvfb не 32 бита (%u бит, строка %u)\n", bpp, bpl);
        return -1;
    }
    fbStride = bpl;
    fbOff = hdr + ncolors * 12;
    if (fbOff + (size_t)fbStride * SCREEN_H > fbSize) return -1;
    return 0;
}

static void sendFrame(void) {
    if (!opened || !fb) return;
    struct yw_frame h = { YW_FRAME, (uint32_t)winW, (uint32_t)winH, (uint32_t)winW * 4 };
    size_t row = (size_t)winW * 4;
    for (int y = 0; y < winH; ++y) memcpy(frameBuf + (size_t)y * row, fb + fbOff + (size_t)y * fbStride, row);
    writeAll(&h, sizeof h);
    writeAll(frameBuf, row * (size_t)winH);
    lastFrame = nowMs();
    dirty = 0;
}

/* ---- оконный менеджер ---- */

static int ignoreErrors(Display* d, XErrorEvent* e) { (void)d; (void)e; return 0; }

static void dropTop(Window w) {
    for (int i = 0; i < ntops; ++i)
        if (tops[i] == w) { memmove(tops + i, tops + i + 1, (size_t)(ntops - i - 1) * sizeof(Window)); --ntops; break; }
    if (w == mainWin) mainWin = ntops ? tops[0] : None;
}

/* Фокус - последнему показанному настоящему окну. Служебные 1x1 (JUCE заводит их рядом
 * с диалогами) фокус не получают: иначе клавиши уходят в невидимое окно. */
static void focusTop(void) {
    for (int i = ntops - 1; i >= 0; --i) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, tops[i], &a) || a.map_state != IsViewable) continue;
        if (a.width < 32 || a.height < 32) continue;
        XSetInputFocus(dpy, tops[i], RevertToPointerRoot, CurrentTime);
        return;
    }
}

static void updateTitle(void) {
    if (!opened) return;
    if (!mainWin) { sendTitle(appTitle); return; }
    Atom type; int fmt; unsigned long n, after; unsigned char* data = NULL;
    if (XGetWindowProperty(dpy, mainWin, aNetName, 0, 256, False, aUtf8, &type, &fmt, &n, &after, &data) == Success && data && n) {
        sendTitle((const char*)data);
        XFree(data);
        return;
    }
    if (data) XFree(data);
    char* name = NULL;
    if (XFetchName(dpy, mainWin, &name) && name) { sendTitle(name); XFree(name); }
    else sendTitle(appTitle);
}

/* Окно программы не ужимается (минимум у неё больше) или сменилось главное окно:
 * просим ЫвакОС подогнать своё окно. Повторный YW_OPEN - просьба о размере. */
static int askedW, askedH;
static void requestSize(int w, int h) {
    if (!opened) return;
    if (w > SCREEN_W) w = SCREEN_W;
    if (h > SCREEN_H) h = SCREEN_H;
    if ((w == winW && h == winH) || (w == askedW && h == askedH)) return;
    askedW = w; askedH = h;
    fprintf(stderr, "yx11: прошу окно %dx%d\n", w, h);
    struct yw_open o = { YW_OPEN, (uint32_t)w, (uint32_t)h, YW_SELFCLOSE };
    writeAll(&o, sizeof o);
}

static void fitMain(void) {
    if (mainWin) XMoveResizeWindow(dpy, mainWin, 0, 0, (unsigned)winW, (unsigned)winH);
}

static void mapRequest(Window w) {
    XWindowAttributes a;
    if (!XGetWindowAttributes(dpy, w, &a)) return;
    Window owner = None;
    XGetTransientForHint(dpy, w, &owner);
    if (owner == root) owner = None;      /* SDL пишет хозяином корень: это обычное главное окно */
    char* nm = NULL;
    XFetchName(dpy, w, &nm);
    fprintf(stderr, "yx11: окно 0x%lx %dx%d, хозяин 0x%lx, имя %s\n", w, a.width, a.height, owner, nm ? nm : "-");
    if (nm) XFree(nm);
    if (!opened && !owner) {
        if (!openAt) openAt = nowMs() + OPEN_DELAY_MS;
        XMoveWindow(dpy, w, 0, 0);
        XSelectInput(dpy, w, StructureNotifyMask);
    } else if (!owner && mainWin && a.width >= MAIN_MIN_W && a.height >= MAIN_MIN_H) {
        XWindowAttributes m;
        if (!XGetWindowAttributes(dpy, mainWin, &m) || m.width < MAIN_MIN_W || m.height < MAIN_MIN_H) {
            fprintf(stderr, "yx11: главное окно теперь 0x%lx\n", w);
            mainWin = w;
            XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask);
            XMoveWindow(dpy, w, 0, 0);
            requestSize(a.width, a.height);             /* окно ЫвакОС - по новому главному */
            fitMain();
        } else {
            XMoveWindow(dpy, w, (winW - a.width) / 2 > 0 ? (winW - a.width) / 2 : 0, (winH - a.height) / 2 > 0 ? (winH - a.height) / 2 : 0);
            XSelectInput(dpy, w, StructureNotifyMask);
        }
    } else if (!mainWin && !owner) {
        mainWin = w;
        XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask);
        if (a.width >= MAIN_MIN_W && a.height >= MAIN_MIN_H) requestSize(a.width, a.height);
        fitMain();
    } else {
        int x = (winW - a.width) / 2, y = (winH - a.height) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        XMoveWindow(dpy, w, x, y);
        XSelectInput(dpy, w, StructureNotifyMask);
    }
    if (ntops < MAX_TOPS) tops[ntops++] = w;
    XMapRaised(dpy, w);
    if (w == mainWin) updateTitle();
}

/* Окно ЫвакОС открываем по самому большому живому окну программы: до него программы
 * часто показывают служебные 1x1 и заставки. */
static void pickMainAndOpen(void) {
    Window best = None;
    int bw = 0, bh = 0;
    for (int i = 0; i < ntops; ++i) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, tops[i], &a) || a.map_state != IsViewable) continue;
        if ((long)a.width * a.height > (long)bw * bh) { best = tops[i]; bw = a.width; bh = a.height; }
    }
    if (!best || bw < MAIN_MIN_W || bh < MAIN_MIN_H) {    /* пока только служебные */
        if (nowMs() - openAt < 5000) return;              /* ждём настоящее окно до 5 с */
        if (!best) return;
    }
    mainWin = best;
    XSelectInput(dpy, best, PropertyChangeMask | StructureNotifyMask);
    fprintf(stderr, "yx11: главное окно 0x%lx, %dx%d\n", best, bw, bh);
    openWindow(bw, bh);
    fitMain();
    for (int i = 0; i < ntops; ++i) {          /* остальные - по центру */
        if (tops[i] == best) continue;
        XWindowAttributes a;
        if (XGetWindowAttributes(dpy, tops[i], &a))
            XMoveWindow(dpy, tops[i], (winW - a.width) / 2 > 0 ? (winW - a.width) / 2 : 0, (winH - a.height) / 2 > 0 ? (winH - a.height) / 2 : 0);
    }
    focusTop();
    updateTitle();
}

static void configureRequest(XConfigureRequestEvent* e) {
    if (e->window == mainWin && opened) { fitMain(); return; }
    XWindowChanges c = { e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail };
    XConfigureWindow(dpy, e->window, (unsigned)e->value_mask, &c);
}

static int supportsDelete(Window w) {
    Atom* p = NULL; int n = 0, ok = 0;
    if (XGetWMProtocols(dpy, w, &p, &n)) {
        for (int i = 0; i < n; ++i) if (p[i] == aDelete) ok = 1;
        XFree(p);
    }
    return ok;
}

static void askClose(void) {
    Window w = mainWin ? mainWin : (ntops ? tops[0] : None);
    if (!w) return;
    if (supportsDelete(w)) {
        XEvent ev = { 0 };
        ev.xclient.type = ClientMessage;
        ev.xclient.window = w;
        ev.xclient.message_type = aProtocols;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = (long)aDelete;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, w, False, NoEventMask, &ev);
    } else {
        XKillClient(dpy, w);
    }
    XFlush(dpy);
}

static void handleX(void) {
    int damageBase = 0, damageErr = 0;
    XDamageQueryExtension(dpy, &damageBase, &damageErr);
    while (XPending(dpy)) {
        XEvent e;
        XNextEvent(dpy, &e);
        if (fixesBase && e.type == fixesBase + XFixesCursorNotify) { cursorChanged(); continue; }
        if (e.type == damageBase + XDamageNotify) {
            XDamageSubtract(dpy, ((XDamageNotifyEvent*)&e)->damage, None, None);
            dirty = 1;
            continue;
        }
        switch (e.type) {
            case MapRequest: mapRequest(e.xmaprequest.window); break;
            case ConfigureRequest: configureRequest(&e.xconfigurerequest); break;
            case ConfigureNotify:
                /* Программа не приняла размер окна (свой минимум): окно ЫвакОС - под неё. */
                if (e.xconfigure.window == mainWin && opened && e.xconfigure.width >= MIN_W / 2)
                    requestSize(e.xconfigure.width, e.xconfigure.height);
                break;
            case MapNotify:
                for (int i = 0; i < ntops; ++i) {
                    XWindowAttributes a;
                    if (tops[i] == e.xmap.window && XGetWindowAttributes(dpy, tops[i], &a) && a.width >= 32 && a.height >= 32)
                        XSetInputFocus(dpy, tops[i], RevertToPointerRoot, CurrentTime);
                }
                break;
            case UnmapNotify: case DestroyNotify: {
                Window w = e.type == UnmapNotify ? e.xunmap.window : e.xdestroywindow.window;
                int was = 0;
                for (int i = 0; i < ntops; ++i) if (tops[i] == w) was = 1;
                if (was) {
                    fprintf(stderr, "yx11: окно 0x%lx %s\n", w, e.type == UnmapNotify ? "скрыто" : "закрыто");
                    dropTop(w);
                    /* Фокус переводим, только если он был у ушедшего окна: служебные окна
                     * программ появляются и пропадают, фокус диалога трогать нельзя. */
                    Window f; int rev;
                    XGetInputFocus(dpy, &f, &rev);
                    if (f == None || f == PointerRoot || f == root || f == w) focusTop();
                    fitMain();
                }
                break;
            }
            case PropertyNotify:
                if (e.xproperty.window == mainWin && (e.xproperty.atom == aNetName || e.xproperty.atom == XA_WM_NAME)) updateTitle();
                break;
            default: break;
        }
    }
}

/* ---- указатель ---- */

struct curname { const char* name; uint32_t kind; };
static const struct curname CURSORS[] = {
    { "xterm", YW_CUR_TEXT }, { "text", YW_CUR_TEXT }, { "ibeam", YW_CUR_TEXT }, { "vertical-text", YW_CUR_TEXT },
    { "hand", YW_CUR_HAND }, { "hand1", YW_CUR_HAND }, { "hand2", YW_CUR_HAND }, { "pointer", YW_CUR_HAND },
    { "pointing_hand", YW_CUR_HAND },
    { "sb_h_double_arrow", YW_CUR_EW }, { "h_double_arrow", YW_CUR_EW }, { "ew-resize", YW_CUR_EW },
    { "col-resize", YW_CUR_EW }, { "e-resize", YW_CUR_EW }, { "w-resize", YW_CUR_EW }, { "size_hor", YW_CUR_EW },
    { "left_side", YW_CUR_EW }, { "right_side", YW_CUR_EW }, { "split_h", YW_CUR_EW },
    { "sb_v_double_arrow", YW_CUR_NS }, { "v_double_arrow", YW_CUR_NS }, { "ns-resize", YW_CUR_NS },
    { "row-resize", YW_CUR_NS }, { "n-resize", YW_CUR_NS }, { "s-resize", YW_CUR_NS }, { "size_ver", YW_CUR_NS },
    { "top_side", YW_CUR_NS }, { "bottom_side", YW_CUR_NS }, { "split_v", YW_CUR_NS },
    { "nwse-resize", YW_CUR_NWSE }, { "nw-resize", YW_CUR_NWSE }, { "se-resize", YW_CUR_NWSE },
    { "top_left_corner", YW_CUR_NWSE }, { "bottom_right_corner", YW_CUR_NWSE }, { "size_fdiag", YW_CUR_NWSE },
    { "nesw-resize", YW_CUR_NESW }, { "ne-resize", YW_CUR_NESW }, { "sw-resize", YW_CUR_NESW },
    { "top_right_corner", YW_CUR_NESW }, { "bottom_left_corner", YW_CUR_NESW }, { "size_bdiag", YW_CUR_NESW },
    { "fleur", YW_CUR_MOVE }, { "move", YW_CUR_MOVE }, { "all-scroll", YW_CUR_MOVE }, { "grab", YW_CUR_MOVE },
    { "grabbing", YW_CUR_MOVE }, { "dnd-move", YW_CUR_MOVE }, { "size_all", YW_CUR_MOVE },
};
static uint32_t shownCursor = ~0u;

static void sendCursor(uint32_t kind) {
    if (!opened || kind == shownCursor) return;
    struct yw_cursor c = { YW_CURSOR, kind };
    writeAll(&c, sizeof c);
    shownCursor = kind;
}

static void cursorChanged(void) {
    XFixesCursorImage* img = XFixesGetCursorImage(dpy);
    uint32_t kind = YW_CUR_ARROW;
    if (img && img->name)
        for (unsigned i = 0; i < sizeof CURSORS / sizeof CURSORS[0]; ++i)
            if (!strcmp(img->name, CURSORS[i].name)) { kind = CURSORS[i].kind; break; }
    if (img) XFree(img);
    sendCursor(kind);
}

/* ---- ввод ---- */

struct modkey { unsigned bit; KeySym sym; };
static const struct modkey MODS[] = {
    { 1, XK_Control_L }, { 2, XK_Shift_L }, { 4, XK_Alt_L }, { 8, XK_Super_L },
};

static void setMods(unsigned want) {
    for (unsigned i = 0; i < sizeof MODS / sizeof MODS[0]; ++i) {
        unsigned b = MODS[i].bit;
        if ((want & b) == (heldMods & b)) continue;
        KeyCode kc = XKeysymToKeycode(dpy, MODS[i].sym);
        if (kc) XTestFakeKeyEvent(dpy, kc, (want & b) != 0, CurrentTime);
    }
    heldMods = want;
}

/* keysym из ЫвакОС (как у libwpe: латиница как есть, остальное 0x01000000 | код Юникода). */
static KeySym toX(uint32_t sym) {
    if (sym >= 0x01000000u) {
        uint32_t cp = sym & 0xFFFFFF;
        if (cp >= 0x410 && cp <= 0x44F) {   /* кириллица: свои keysym X */
            static const char* const UP = "\xe1\xe2\xf7\xe7\xe4\xe5\xf6\xfa\xe9\xea\xeb\xec\xed\xee\xef\xf0"
                                          "\xf2\xf3\xf4\xf5\xe6\xe8\xe3\xfe\xfb\xfd\xff\xf9\xf8\xfc\xe0\xf1";
            int i = cp >= 0x430 ? (int)(cp - 0x430) : (int)(cp - 0x410);
            KeySym ks = 0x600 | (uint8_t)UP[i];          /* Cyrillic_A... (KOI8 порядок) */
            return cp >= 0x430 ? ks - 0x20 : ks;
        }
        if (cp == 0x401) return XK_Cyrillic_IO;
        if (cp == 0x451) return XK_Cyrillic_io;
        return (KeySym)sym;
    }
    return (KeySym)sym;
}

/* Клавиша и нужен ли Shift; символы не из раскладки - на свободную клавишу. */
static KeyCode codeFor(KeySym ks, int* shift) {
    *shift = -1;
    KeyCode kc = XKeysymToKeycode(dpy, ks);
    if (kc) {
        if (XkbKeycodeToKeysym(dpy, kc, 0, 0) == ks) *shift = 0;
        else if (XkbKeycodeToKeysym(dpy, kc, 0, 1) == ks) *shift = 1;
        return kc;
    }
    if (!spareCode) return 0;
    KeySym pair[2] = { ks, ks };
    XChangeKeyboardMapping(dpy, spareCode, 2, pair, 1);
    XSync(dpy, False);
    return spareCode;
}

static void keyEvent(const struct yw_event* e) {
    KeySym ks = toX(e->key);
    int shift;
    KeyCode kc = codeFor(ks, &shift);
    if (!kc) return;
    unsigned mods = e->mods & 15;
    /* Печатный символ без Ctrl и Alt: Shift такой, какой нужен самому символу. */
    if (!(mods & 13) && shift >= 0) mods = shift ? (mods | 2) : (mods & ~2u);
    if (e->pressed) setMods(mods);
    XTestFakeKeyEvent(dpy, kc, e->pressed != 0, CurrentTime);
    if (!e->pressed) setMods(e->mods & 15);
}

static void pointerTo(int x, int y) { XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime); }

static void handleEvent(const struct yw_event* e) {
    switch (e->type) {
        case YW_EV_MOTION: pointerTo(e->x, e->y); break;
        case YW_EV_BUTTON:
            pointerTo(e->x, e->y);
            setMods(e->mods & 15);
            XTestFakeButtonEvent(dpy, e->key, e->pressed != 0, CurrentTime);
            break;
        case YW_EV_WHEEL: {
            pointerTo(e->x, e->y);
            int n = e->dy, b = n > 0 ? 4 : 5;
            if (n < 0) n = -n;
            if (!n && e->dx) { n = e->dx > 0 ? e->dx : -e->dx; b = e->dx > 0 ? 6 : 7; }
            for (int i = 0; i < n && i < 10; ++i) { XTestFakeButtonEvent(dpy, b, True, CurrentTime); XTestFakeButtonEvent(dpy, b, False, CurrentTime); }
            break;
        }
        case YW_EV_TOUCH:   /* палец - левая кнопка мыши */
            pointerTo(e->x, e->y);
            if (e->pressed == YW_TOUCH_DOWN) XTestFakeButtonEvent(dpy, 1, True, CurrentTime);
            if (e->pressed == YW_TOUCH_UP) XTestFakeButtonEvent(dpy, 1, False, CurrentTime);
            break;
        case YW_EV_KEY: keyEvent(e); break;
        case YW_EV_RESIZE:
            if (e->x > 0 && e->y > 0) {
                askedW = askedH = 0;
                winW = e->x < SCREEN_W ? e->x : SCREEN_W;
                winH = e->y < SCREEN_H ? e->y : SCREEN_H;
                fitMain();
                dirty = 1;
            }
            break;
        case YW_EV_CLOSE: askClose(); break;
        default: break;
    }
    XFlush(dpy);
}

/* ---- запуск ---- */

static void stopAll(int code) {
    if (appPid > 0) kill(appPid, SIGTERM);
    if (xvfbPid > 0) { kill(xvfbPid, SIGTERM); waitpid(xvfbPid, NULL, 0); }
    exit(code);
}

static int startXvfb(char* fbPath, size_t cap) {
    char dir[64];
    snprintf(dir, sizeof dir, "/tmp/yx11-%d", (int)getpid());
    mkdir("/tmp", 01777);
    mkdir("/tmp/.X11-unix", 01777);
    mkdir(dir, 0700);
    snprintf(fbPath, cap, "%s/Xvfb_screen0", dir);
    int p[2];
    if (pipe(p) < 0) return -1;
    xvfbPid = fork();
    if (xvfbPid < 0) return -1;
    if (!xvfbPid) {
        close(p[0]);
        char fdArg[16], scr[32], dpi[16];
        snprintf(fdArg, sizeof fdArg, "%d", p[1]);
        snprintf(scr, sizeof scr, "%dx%dx24", SCREEN_W, SCREEN_H);
        snprintf(dpi, sizeof dpi, "%d", 96 * scale);   /* JUCE считает масштаб по размеру экрана в мм */
        execl("/usr/bin/Xvfb", "Xvfb", "-displayfd", fdArg, "-screen", "0", scr, "-dpi", dpi, "-fbdir", dir,
              "-nolisten", "tcp", "-noreset", "-extension", "GLX", (char*)NULL);
        _exit(127);
    }
    close(p[1]);
    char buf[16] = { 0 };
    int n = 0;
    struct pollfd pf = { p[0], POLLIN, 0 };
    while (n < (int)sizeof buf - 1 && poll(&pf, 1, 60000) > 0) {
        ssize_t r = read(p[0], buf + n, 1);
        if (r <= 0 || buf[n] == '\n') break;
        ++n;
    }
    close(p[0]);
    if (!n) return -1;
    return atoi(buf);
}

int main(int argc, char** argv) {
    if (argc > 3 && !strcmp(argv[1], "-t")) { appTitle = argv[2]; argv += 2; argc -= 2; }
    if (argc < 2) { fprintf(stderr, "как: yx11 [-t заголовок] программа [аргументы]\n"); return 2; }
    if (!appTitle) { appTitle = strrchr(argv[1], '/'); appTitle = appTitle ? appTitle + 1 : argv[1]; }
    signal(SIGPIPE, SIG_IGN);
    /* Журнал: свой вывод, Xvfb и программы - в /tmp/yx11.log (в ЫвакОС это /tmp/linux). */
    int logFd = open("/tmp/yx11.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (logFd >= 0) { dup2(logFd, 1); dup2(logFd, 2); close(logFd); }
    fprintf(stderr, "yx11: запуск %s\n", argv[1]);
    const char* sc = getenv("YVAK_SCALE");
    if (sc && atoi(sc) > 1 && atoi(sc) <= 4) scale = atoi(sc);
    if (1920 * scale > scrW) scrW = 1920 * scale;
    if (1200 * scale > scrH) scrH = 1200 * scale;
    char fbPath[128];
    int display = startXvfb(fbPath, sizeof fbPath);
    if (display < 0) { fprintf(stderr, "yx11: Xvfb не запустился\n"); stopAll(1); }
    char dname[16];
    snprintf(dname, sizeof dname, ":%d", display);
    setenv("DISPLAY", dname, 1);
    dpy = XOpenDisplay(dname);
    if (!dpy) { fprintf(stderr, "yx11: нет связи с Xvfb %s\n", dname); stopAll(1); }
    if (mapFramebuffer(fbPath) < 0) { fprintf(stderr, "yx11: не открыть %s\n", fbPath); stopAll(1); }
    frameBuf = malloc((size_t)SCREEN_W * SCREEN_H * 4);
    XSetErrorHandler(ignoreErrors);
    root = DefaultRootWindow(dpy);
    /* Плотность для программ: JUCE, GTK, Qt берут масштаб из Xft.dpi. */
    char res[64];
    int resLen = snprintf(res, sizeof res, "Xft.dpi:\t%d\n", 96 * scale);
    XChangeProperty(dpy, root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace, (unsigned char*)res, resLen);
    aProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    aDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    aNetName = XInternAtom(dpy, "_NET_WM_NAME", False);
    aUtf8 = XInternAtom(dpy, "UTF8_STRING", False);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask);
    XSetWindowBackground(dpy, root, 0x303030);    /* фон под окнами программы */
    XClearWindow(dpy, root);
    int ev, er, maj, min;
    if (!XTestQueryExtension(dpy, &ev, &er, &maj, &min) || !XDamageQueryExtension(dpy, &ev, &er)) {
        fprintf(stderr, "yx11: в Xvfb нет XTEST или DAMAGE\n");
        stopAll(1);
    }
    XDamageCreate(dpy, root, XDamageReportNonEmpty);
    int fixesErr;
    if (XFixesQueryExtension(dpy, &fixesBase, &fixesErr)) {
        XFixesHideCursor(dpy, root);                      /* свой указатель рисует ЫвакОС */
        XFixesSelectCursorInput(dpy, root, XFixesDisplayCursorNotifyMask);
    } else fixesBase = 0;
    int minCode, maxCode;
    XDisplayKeycodes(dpy, &minCode, &maxCode);
    for (int k = maxCode; k >= minCode && !spareCode; --k) {
        int per;
        KeySym* s = XGetKeyboardMapping(dpy, (KeyCode)k, 1, &per);
        int empty = 1;
        for (int i = 0; s && i < per; ++i) if (s[i]) empty = 0;
        if (s) XFree(s);
        if (empty) spareCode = (KeyCode)k;
    }
    XSync(dpy, False);

    /* YX11_HEADLESS=1 - без окна ЫвакОС: проверка программ на обычном Linux (bwrap). */
    if (!getenv("YX11_HEADLESS")) {
        winFd = open("/dev/yvak/window", O_RDWR);
        if (winFd < 0) { fprintf(stderr, "yx11: нет /dev/yvak/window\n"); stopAll(1); }
    }

    appPid = fork();
    if (appPid < 0) stopAll(1);
    if (!appPid) {
        if (winFd >= 0) close(winFd);
        close(ConnectionNumber(dpy));
        setenv("GDK_BACKEND", "x11", 1);
        setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 1);
        setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 1);
        setenv("NO_AT_BRIDGE", "1", 1);
        setenv("GSK_RENDERER", "cairo", 1);              /* GTK4 (zenity): без GL */
        if (scale > 1) {                                 /* GTK: окна вдвое, шрифты уже в Xft.dpi */
            char s[16];
            snprintf(s, sizeof s, "%d", scale);
            setenv("GDK_SCALE", s, 1);
            snprintf(s, sizeof s, "%g", 1.0 / scale);
            setenv("GDK_DPI_SCALE", s, 1);
        }
        execvp(argv[1], argv + 1);
        fprintf(stderr, "yx11: не запустить %s: %s\n", argv[1], strerror(errno));
        _exit(127);
    }

    long long closeAt = 0;
    int status = 0;
    for (;;) {
        pid_t r = waitpid(appPid, &status, WNOHANG);
        if (r == appPid) { appPid = 0; break; }
        handleX();
        struct pollfd pf[2] = { { ConnectionNumber(dpy), POLLIN, 0 }, { winFd, POLLIN, 0 } };
        int wait = openAt && !opened ? 50 : 200;
        if (dirty && opened) {
            long long left = lastFrame + FRAME_MS - nowMs();
            wait = left > 0 ? (int)left : 0;
        }
        poll(pf, 2, wait);
        if (pf[1].revents & POLLIN) {
            struct yw_event evs[16];
            ssize_t n = read(winFd, evs, sizeof evs);
            for (ssize_t i = 0; n > 0 && i < n / (ssize_t)sizeof evs[0]; ++i) {
                handleEvent(&evs[i]);
                if (evs[i].type != YW_EV_CLOSE) continue;
                if (closeAt && nowMs() >= closeAt && appPid > 0) kill(appPid, SIGTERM);
                else if (!closeAt) closeAt = nowMs() + CLOSE_AGAIN_MS;
            }
        }
        if (pf[1].revents & (POLLHUP | POLLERR)) askClose();
        handleX();
        if (!opened && openAt && nowMs() >= openAt) pickMainAndOpen();
        if (dirty && opened && nowMs() - lastFrame >= FRAME_MS) sendFrame();
    }
    unlink(fbPath);
    fprintf(stderr, "yx11: %s закончилась, статус %d\n", argv[1], status);
    stopAll(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
    return 0;
}
