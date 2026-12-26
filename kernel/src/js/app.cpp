// ЫвакОС - приложения на JavaScript: окно с виджетами, таймеры, файлы, пакеты .yapp.
#include "app.hpp"
#include "deskapi.hpp"
#include "appapi.hpp"
#include "../ui/dialogs.hpp"
#include "quickjs.h"
#include "../desk/desk.hpp"
#include "../desk/fileutil.hpp"
#include "../desk/applist.hpp"
#include "../ui/icons.hpp"
#include "../web/dom.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/linuxpack.hpp"
#include "../lx/store.hpp"

namespace yvak::js {
using namespace yvak::ui;

namespace {

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int i = (int)strlen(d); for (int k = 0; s[k] && i < cap - 1; ++k) d[i++] = s[k]; d[i] = 0; }

const char* PRELUDE = R"JS(
'use strict';
const A = __a;
const objs = [];
let win = null;
const timers = new Map();
let nextTimer = 1;

function fmt(args) {
  return args.map(a => typeof a === 'string' ? a : (() => { try { return JSON.stringify(a); } catch (e) { return String(a); } })()).join(' ');
}
globalThis.console = { log: (...a) => A.log(fmt(a)), info: (...a) => A.log(fmt(a)), warn: (...a) => A.log(fmt(a)), error: (...a) => A.log(fmt(a)) };
globalThis.print = console.log;

function addTimer(fn, ms, args, repeat) {
  const id = nextTimer++;
  timers.set(id, { fn, ms: Math.max(+ms || 0, 1), at: A.now() + (+ms || 0), args, repeat });
  return id;
}
globalThis.setTimeout = (fn, ms, ...a) => addTimer(fn, ms, a, false);
globalThis.setInterval = (fn, ms, ...a) => addTimer(fn, ms, a, true);
globalThis.clearTimeout = globalThis.clearInterval = id => { timers.delete(id); };

class Widget {
  constructor(h) { this._h = h; objs[h] = this; }
  get text() { return A.get(this._h, 'text'); }
  set text(v) { A.set(this._h, 'text', String(v)); }
  get enabled() { return A.get(this._h, 'enabled'); }
  set enabled(v) { A.set(this._h, 'enabled', !!v); }
  get visible() { return A.get(this._h, 'visible'); }
  set visible(v) { A.set(this._h, 'visible', !!v); }
  move(x, y, w, h) { A.move(this._h, x, y, w, h); return this; }
  focus() { A.focusW(this._h); return this; }
}
class Label extends Widget {}
class Button extends Widget {}
class Field extends Widget {
  clear() { this.text = ''; return this; }
}
class Check extends Widget {
  get checked() { return A.get(this._h, 'checked'); }
  set checked(v) { A.set(this._h, 'checked', !!v); }
}
class Slider extends Widget {
  get value() { return A.get(this._h, 'value'); }
  set value(v) { A.set(this._h, 'value', +v); }
}
class List extends Widget {
  add(s) { A.listAdd(this._h, String(s)); return this; }
  set(i, s) { A.listSet(this._h, i, String(s)); return this; }
  remove(i) { A.listRemove(this._h, i); return this; }
  clear() { A.listClear(this._h); return this; }
  get count() { return A.listCount(this._h); }
  item(i) { return A.listItem(this._h, i); }
  get items() { const r = []; for (let i = 0; i < this.count; ++i) r.push(this.item(i)); return r; }
  set items(a) { this.clear(); for (const s of a) this.add(s); }
  get selected() { return A.get(this._h, 'selected'); }
  set selected(i) { A.set(this._h, 'selected', i | 0); }
}
class Canvas extends Widget {
  clear(c = '#fff') { A.draw(this._h, 0, c); return this; }
  rect(x, y, w, h, c = '#000') { A.draw(this._h, 1, c, x, y, w, h); return this; }
  round(x, y, w, h, r, c = '#000') { A.draw(this._h, 2, c, x, y, w, h, r); return this; }
  circle(x, y, r, c = '#000') { A.draw(this._h, 3, c, x, y, r); return this; }
  line(x0, y0, x1, y1, c = '#000', w = 1) { A.draw(this._h, 4, c, x0, y0, x1, y1, w); return this; }
  text(x, y, s, c = '#000', size = 15) { A.drawText(this._h, x, y, String(s), c, size); return this; }
  get width() { return A.get(this._h, 'w'); }
  get height() { return A.get(this._h, 'h'); }
}

class Win {
  constructor(title, w, h, below, x, y) { A.window(String(title), w | 0, h | 0, !!below, x | 0, y | 0); }
  get title() { return A.get(-1, 'title'); }
  set title(v) { A.set(-1, 'title', String(v)); }
  get width() { return A.get(-1, 'w'); }
  get height() { return A.get(-1, 'h'); }
  close() { A.close(); }
  label(text, x, y, w, h) { return new Label(A.make(0, x, y, w, h, String(text))); }
  title2(text, x, y, w, h) { return new Label(A.make(7, x, y, w, h, String(text))); }
  button(text, x, y, w, h, fn) { const b = new Button(A.make(1, x, y, w, h, String(text))); if (fn) b.onclick = fn; return b; }
  primary(text, x, y, w, h, fn) { const b = new Button(A.make(8, x, y, w, h, String(text))); if (fn) b.onclick = fn; return b; }
  field(x, y, w, h, placeholder = '') { return new Field(A.make(2, x, y, w, h, String(placeholder))); }
  list(x, y, w, h) { return new List(A.make(3, x, y, w, h, '')); }
  check(text, x, y, w, h, fn) { const c = new Check(A.make(4, x, y, w, h, String(text))); if (fn) c.onchange = fn; return c; }
  slider(min, max, value, x, y, w, h, fn) { const s = new Slider(A.make(5, x, y, w, h, '', min, max, value)); if (fn) s.onchange = fn; return s; }
  canvas(x, y, w, h) { return new Canvas(A.make(6, x, y, w, h, '')); }
}

globalThis.ui = {
  window(title, w, h) { if (!win) win = new Win(title, w, h); return win; },
  __widget(title, w, h, x, y) { if (!win) win = new Win(title, w, h, true, x, y); return win; },
  notify(title, text = '') { A.notify(String(title), String(text)); },
  open(path) { return A.open(String(path)); },
};
globalThis.fs = {
  read: p => A.fsRead(String(p)),
  write: (p, s) => A.fsWrite(String(p), String(s)),
  list: p => A.fsList(String(p || '.')),
  exists: p => A.fsExists(String(p)),
  mkdir: p => A.fsMkdir(String(p)),
  remove: p => A.fsRemove(String(p)),
};

if (A.dThemes) {
  const hotkeys = [];
  const toLines = o => Object.keys(o).map(k => k + '=' + o[k]).join('\n') + '\n';
  globalThis.desk = {
    theme: {
      list: () => A.dThemes(),
      get current() { return A.dThemeCur(); },
      apply: id => A.dThemeApply(String(id)),
      set: o => A.dThemeSet(toLines(o)),
      save: name => A.dThemeSave(String(name)),
    },
    panel: { get: () => A.dPanelGet(), set: o => A.dPanelSet(o) },
    wallpaper: { list: () => A.dWalls(), set: n => A.dWallSet(String(n)) },
    widgets: { kinds: () => A.dWidgetKinds(), add: k => A.dWidgetAdd(k) },
    launch: (id, arg) => A.dLaunch(String(id), arg === undefined ? '' : String(arg)),
    get: (k, d = '') => A.dCfgGet(String(k), String(d)),
    set: (k, v) => A.dCfgSet(String(k), String(v)),
    hotkey(combo, fn) { hotkeys.push(fn); return A.dHotkey(String(combo), hotkeys.length - 1); },
    widget(title, w, h, x, y) { return ui.__widget(title, w, h, x, y); },
    __key(i) { const f = hotkeys[i]; if (f) f(); },
  };
}

globalThis.__app = {
  hotkey(i) { try { desk.__key(i); } catch (e) { A.error(String(e)); } },
  fire(h, kind, a, b, c) {
    const o = h < 0 ? win : objs[h];
    if (!o) return;
    const f = o['on' + kind];
    if (typeof f === 'function') f.call(o, a, b, c);
  },
  tick() {
    const now = A.now();
    for (const [id, t] of [...timers]) {
      if (now < t.at || !timers.has(id)) continue;
      if (t.repeat) t.at = now + t.ms; else timers.delete(id);
      try { t.fn(...t.args); } catch (e) { A.error(String(e) + '\n' + (e && e.stack || '')); }
    }
    return timers.size;
  },
};
)JS";

constexpr const char* AUTOSTART = "Автозапуск";
bool g_background = false;

class AppWin;

struct App {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    JSValue api = JS_UNDEFINED;
    AppWin* win = nullptr;
    u64 deadline = 0;
    char dir[256] = {};
    char name[96] = {};
    char icon[32] = {};
    AppOut out = nullptr;
    int errors = 0;
    bool closing = false;
    bool trusted = false;
    bool background = false;
    u32 perms = 0;           // права из app.ini (appapi.hpp)
    int apiVersion = 1;      // версия API: 1 старая, 2 с правами
};

struct ListData { char** items = nullptr; int n = 0, cap = 0; };

class CanvasW : public Widget {
public:
    Surface s;
    Fn<void(int, int, int, int)> onEvent;
    void ensure() {
        if (s.w == r.w && s.h == r.h && s.px) return;
        Surface ns;
        if (!ns.alloc(imax(r.w, 1), imax(r.h, 1))) return;
        ns.clear(0xFFFFFFFF);
        if (s.px) { Painter p(ns); p.blit(s, 0, 0); s.release(); }
        s = ns;
    }
    void paint(Painter& p) override { ensure(); if (s.px) p.blit(s, r.x, r.y); }
    void onMouse(const MouseEvent& e) override {
        if (!onEvent) return;
        int kind = e.type == MOUSE_DOWN ? 1 : e.type == MOUSE_UP ? 2 : e.type == MOUSE_MOVE ? 3 : e.type == MOUSE_WHEEL ? 4 : 0;
        if (kind) onEvent(kind, e.x - r.x, e.y - r.y, kind == 4 ? e.wheel : e.button);
    }
};

u64 now() { return wm::nowMs(); }

int interrupt(JSRuntime*, void* op) {
    App* a = static_cast<App*>(op);
    return a->deadline && now() > a->deadline;
}

void report(App* a, const char* msg) {
    ++a->errors;
    if (a->out) { a->out(msg); a->out("\n"); }
    klog::f("приложение %s: %s\n", a->name, msg);
    if (a->errors <= 3) desk::notify(a->name[0] ? a->name : "Приложение", msg, "shield-alert", desk::N_WARN);
}

void reportExc(App* a) {
    JSValue e = JS_GetException(a->ctx);
    const char* s = JS_ToCString(a->ctx, e);
    JSValue st = JS_IsObject(e) ? JS_GetPropertyStr(a->ctx, e, "stack") : JS_UNDEFINED;
    const char* ss = JS_IsString(st) ? JS_ToCString(a->ctx, st) : nullptr;
    char buf[600];
    int k = 0;
    auto put = [&](const char* t) { for (; t && *t && k < 598; ++t) buf[k++] = *t; };
    put(s ? s : "ошибка");
    if (ss && *ss) { put("\n"); put(ss); }
    buf[k] = 0;
    report(a, buf);
    if (ss) JS_FreeCString(a->ctx, ss);
    if (s) JS_FreeCString(a->ctx, s);
    JS_FreeValue(a->ctx, st);
    JS_FreeValue(a->ctx, e);
}

void enter(App* a) { JS_UpdateStackTop(a->rt); a->deadline = now() + 3000; }

void runJobs(App* a) {
    JSContext* c;
    for (int i = 0; i < 1000; ++i) {
        int r = JS_ExecutePendingJob(a->rt, &c);
        if (r < 0) reportExc(a);
        if (r <= 0) break;
    }
}

int callApp(App* a, const char* fn, int argc, JSValue* argv) {
    if (!a->ctx) return 0;
    enter(a);
    JSValue g = JS_GetGlobalObject(a->ctx);
    JSValue app = JS_GetPropertyStr(a->ctx, g, "__app");
    JSValue f = JS_GetPropertyStr(a->ctx, app, fn);
    JSValue r = JS_Call(a->ctx, f, app, argc, argv);
    int res = 0;
    if (JS_IsException(r)) reportExc(a);
    else JS_ToInt32(a->ctx, &res, r);
    JS_FreeValue(a->ctx, r);
    JS_FreeValue(a->ctx, f);
    JS_FreeValue(a->ctx, app);
    JS_FreeValue(a->ctx, g);
    runJobs(a);
    a->deadline = 0;
    return res;
}

void fire(App* a, int h, const char* kind, JSValue x = JS_UNDEFINED, JSValue y = JS_UNDEFINED, JSValue z = JS_UNDEFINED) {
    if (!a->ctx) return;
    JSValue argv[5] = { JS_NewInt32(a->ctx, h), JS_NewString(a->ctx, kind), x, y, z };
    callApp(a, "fire", 5, argv);
    for (JSValue& v : argv) JS_FreeValue(a->ctx, v);
}

class AppWin : public Form {
public:
    App* app;
    Widget* ws[96] = {};
    int kinds[96] = {};
    ListData lists[96];
    int n = 0;

    AppWin(App* a, const char* title, int w, int h, u32 flags = WF_NORMAL) : Form(title, w, h, flags), app(a) { setTimer(15); }

    ~AppWin() override {
        for (int i = 0; i < n; ++i) {
            for (int k = 0; k < lists[i].n; ++k) heap::kfree(lists[i].items[k]);
            if (lists[i].items) heap::kfree(lists[i].items);
            if (kinds[i] == 6) static_cast<CanvasW*>(ws[i])->s.release();
        }
        App* a = app;
        app = nullptr;
        if (a) {
            deskApiForget(a);
            api2Forget(a);
            a->win = nullptr;
            if (a->ctx) { JS_FreeValue(a->ctx, a->api); JS_FreeContext(a->ctx); }
            if (a->rt) JS_FreeRuntime(a->rt);
            heap::kfree(a);
        }
    }

    void onTimer() override {
        Form::onTimer();
        if (app && !dead) { api2Tick(app); callApp(app, "tick", 0, nullptr); }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!app || !e.down) return false;
        char k[16] = {};
        static const char* SPECIAL[] = { "Escape", "Enter", "Tab", "Backspace", "Delete", "Insert", "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "Home", "End", "PageUp", "PageDown" };
        if (e.key >= keyboard::K_ESC && e.key <= keyboard::K_PGDN) scopy(k, SPECIAL[e.key - keyboard::K_ESC], sizeof(k));
        else if (e.cp >= 32 && e.cp < 128) { k[0] = (char)e.cp; }
        else if (e.cp >= 128) {
            u32 c = e.cp;
            if (c < 0x800) { k[0] = (char)(0xC0 | (c >> 6)); k[1] = (char)(0x80 | (c & 63)); }
            else { k[0] = (char)(0xE0 | (c >> 12)); k[1] = (char)(0x80 | ((c >> 6) & 63)); k[2] = (char)(0x80 | (c & 63)); }
        }
        fire(app, -1, "key", JS_NewString(app->ctx, k), JS_NewInt32(app->ctx, e.key), JS_NewInt32(app->ctx, e.mods));
        return true;
    }

    bool onCloseRequest() override {
        if (app) fire(app, -1, "close");
        return true;
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        for (int i = 0; i < n; ++i) {
            if (kinds[i] != 3 || !ws[i]->visible) continue;
            Rect r = ws[i]->r.inset(-2);
            p.fillRound(r, RADIUS_S, t.window);
            p.strokeRound(r, RADIUS_S, 2, t.ink);
        }
    }

    void onResize() override {
        Form::onResize();
        if (app) fire(app, -1, "resize", JS_NewInt32(app->ctx, clientW()), JS_NewInt32(app->ctx, clientH()));
    }
};

App* appOf(JSContext* ctx) { return static_cast<App*>(JS_GetContextOpaque(ctx)); }

char* str(JSContext* ctx, JSValueConst v) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, v);
    if (!s) return nullptr;
    char* r = static_cast<char*>(heap::kmalloc(len + 1));
    if (r) { memcpy(r, s, len); r[len] = 0; }
    JS_FreeCString(ctx, s);
    return r;
}

int i32(JSContext* ctx, JSValueConst v, int def = 0) {
    if (JS_IsUndefined(v)) return def;
    double d; if (JS_ToFloat64(ctx, &d, v)) return def;
    return (int)d;
}

u32 color(JSContext* ctx, JSValueConst v, u32 def) {
    if (JS_IsNumber(v)) { int64_t x; JS_ToInt64(ctx, &x, v); return (u32)x > 0xFFFFFF ? (u32)x : 0xFF000000u | (u32)x; }
    char* s = str(ctx, v);
    if (!s) return def;
    u32 c = def;
    if (!web::cssColor(s, (int)strlen(s), c)) c = def;
    heap::kfree(s);
    return c;
}

Widget* widget(App* a, int h) {
    if (!a->win || h < 0 || h >= a->win->n) return nullptr;
    return a->win->ws[h];
}

fs::Node* appDir(App* a) { return a->dir[0] ? fs::resolve(a->dir, nullptr) : desk::homeDir(); }

#define NATIVE(name) JSValue name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
#define ARG(i) (i < argc ? argv[i] : JS_UNDEFINED)

NATIVE(nLog) {
    App* a = appOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { if (a->out) { a->out(s); a->out("\n"); } else klog::f("%s: %s\n", a->name, s); heap::kfree(s); }
    return JS_UNDEFINED;
}
NATIVE(nError) { App* a = appOf(ctx); char* s = str(ctx, ARG(0)); if (s) { report(a, s); heap::kfree(s); } return JS_UNDEFINED; }
NATIVE(nNow) { return JS_NewFloat64(ctx, (double)now()); }

NATIVE(nWindow) {
    App* a = appOf(ctx);
    if (a->win) return JS_UNDEFINED;
    char* t = str(ctx, ARG(0));
    int w = imax(i32(ctx, ARG(1), 480), 160), h = imax(i32(ctx, ARG(2), 360), 100);
    bool below = a->trusted && JS_ToBool(ctx, ARG(3)) > 0;
    AppWin* win = new AppWin(a, t ? t : a->name, w, h, below ? u32(WF_POPUP | WF_NOTASKBAR | WF_BELOW | WF_NOSHADOW) : WF_NORMAL);
    if (t) heap::kfree(t);
    win->setIcon(a->icon[0] ? a->icon : "app-hello");
    if (below) win->moveTo(i32(ctx, ARG(4), 80), i32(ctx, ARG(5), 80));
    else win->centerOn(nullptr);
    wm::add(win, !below);
    a->win = win;
    return JS_UNDEFINED;
}

NATIVE(nMake) {
    App* a = appOf(ctx);
    AppWin* w = a->win;
    if (!w || w->n >= 96) return JS_ThrowRangeError(ctx, "слишком много элементов или нет окна (ui.window)");
    int kind = i32(ctx, ARG(0));
    Rect r(i32(ctx, ARG(1)), i32(ctx, ARG(2)), i32(ctx, ARG(3), 100), i32(ctx, ARG(4), 32));
    char* text = str(ctx, ARG(5));
    const char* t = text ? text : "";
    int h = w->n;
    Widget* wd = nullptr;
    switch (kind) {
        case 0: case 7: {
            Label* l = new Label(t, kind == 7 ? fonts().sub : nullptr);
            l->wrap = true;
            wd = l;
            break;
        }
        case 1: case 8: {
            Button* b = new Button(t, kind == 8 ? BTN_PRIMARY : BTN_SECONDARY);
            b->onClick = [a, h]() { fire(a, h, "click"); };
            wd = b;
            break;
        }
        case 2: {
            TextField* f = new TextField(t);
            f->onEnter = [a, h]() { fire(a, h, "enter"); };
            f->onChange = [a, h]() { fire(a, h, "change"); };
            wd = f;
            break;
        }
        case 3: {
            ListView* lv = new ListView();
            ListData* ld = &w->lists[h];
            lv->count = [ld]() { return ld->n; };
            lv->paintRow = [ld](Painter& p, int i, Rect rr, bool sel, bool) {
                const Theme& th = theme();
                p.textIn(Rect(rr.x + 12, rr.y, rr.w - 24, rr.h), ld->items[i], fonts().body, th.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            };
            lv->onSelect = [a, h](int i) { fire(a, h, "select", JS_NewInt32(a->ctx, i)); };
            lv->onActivate = [a, h](int i) { fire(a, h, "activate", JS_NewInt32(a->ctx, i)); };
            scopy(lv->emptyText, "", sizeof(lv->emptyText));
            wd = lv;
            break;
        }
        case 4: {
            CheckBox* c = new CheckBox(t);
            c->onChange = [a, h]() { fire(a, h, "change"); };
            wd = c;
            break;
        }
        case 5: {
            Slider* s = new Slider(i32(ctx, ARG(6), 0), i32(ctx, ARG(7), 100), i32(ctx, ARG(8), 0));
            s->onChange = [a, h]() { fire(a, h, "change"); };
            wd = s;
            break;
        }
        case 6: {
            CanvasW* c = new CanvasW();
            c->onEvent = [a, h](int k, int x, int y, int b) {
                const char* names[5] = { "", "mousedown", "mouseup", "mousemove", "wheel" };
                fire(a, h, names[k], JS_NewInt32(a->ctx, x), JS_NewInt32(a->ctx, y), JS_NewInt32(a->ctx, b));
                if (k == 2) fire(a, h, "click", JS_NewInt32(a->ctx, x), JS_NewInt32(a->ctx, y));
            };
            wd = c;
            break;
        }
        default: break;
    }
    if (text) heap::kfree(text);
    if (!wd) return JS_ThrowTypeError(ctx, "неизвестный элемент");
    wd->r = r;
    w->add(wd);
    w->ws[h] = wd; w->kinds[h] = kind;
    w->n = h + 1;
    if (kind == 6) static_cast<CanvasW*>(wd)->ensure();
    w->invalidate();
    return JS_NewInt32(ctx, h);
}

NATIVE(nGet) {
    App* a = appOf(ctx);
    int h = i32(ctx, ARG(0), -2);
    char* p = str(ctx, ARG(1));
    if (!p) return JS_UNDEFINED;
    JSValue r = JS_UNDEFINED;
    if (h == -1 && a->win) {
        if (!strcmp(p, "title")) r = JS_NewString(ctx, a->win->title);
        else if (!strcmp(p, "w")) r = JS_NewInt32(ctx, a->win->clientW());
        else if (!strcmp(p, "h")) r = JS_NewInt32(ctx, a->win->clientH());
    } else if (Widget* w = widget(a, h)) {
        int k = a->win->kinds[h];
        if (!strcmp(p, "text")) {
            if (k == 0 || k == 7) r = JS_NewString(ctx, static_cast<Label*>(w)->text);
            else if (k == 1 || k == 8) r = JS_NewString(ctx, static_cast<Button*>(w)->text);
            else if (k == 2) r = JS_NewString(ctx, static_cast<TextField*>(w)->value());
            else if (k == 4) r = JS_NewString(ctx, static_cast<CheckBox*>(w)->text);
        }
        else if (!strcmp(p, "checked") && k == 4) r = JS_NewBool(ctx, static_cast<CheckBox*>(w)->on);
        else if (!strcmp(p, "value") && k == 5) r = JS_NewInt32(ctx, static_cast<Slider*>(w)->value);
        else if (!strcmp(p, "selected") && k == 3) r = JS_NewInt32(ctx, static_cast<ListView*>(w)->selected);
        else if (!strcmp(p, "enabled")) r = JS_NewBool(ctx, w->enabled);
        else if (!strcmp(p, "visible")) r = JS_NewBool(ctx, w->visible);
        else if (!strcmp(p, "w")) r = JS_NewInt32(ctx, w->r.w);
        else if (!strcmp(p, "h")) r = JS_NewInt32(ctx, w->r.h);
    }
    heap::kfree(p);
    return r;
}

NATIVE(nSet) {
    App* a = appOf(ctx);
    int h = i32(ctx, ARG(0), -2);
    char* p = str(ctx, ARG(1));
    if (!p) return JS_UNDEFINED;
    if (h == -1 && a->win) {
        if (!strcmp(p, "title")) { char* t = str(ctx, ARG(2)); if (t) { a->win->setTitle(t); heap::kfree(t); } }
    } else if (Widget* w = widget(a, h)) {
        int k = a->win->kinds[h];
        if (!strcmp(p, "text")) {
            char* t = str(ctx, ARG(2));
            if (t) {
                if (k == 0 || k == 7) static_cast<Label*>(w)->setText(t);
                else if (k == 1 || k == 8) static_cast<Button*>(w)->setText(t);
                else if (k == 2) static_cast<TextField*>(w)->setText(t);
                else if (k == 4) scopy(static_cast<CheckBox*>(w)->text, t, sizeof(static_cast<CheckBox*>(w)->text));
                heap::kfree(t);
            }
        }
        else if (!strcmp(p, "checked") && k == 4) static_cast<CheckBox*>(w)->on = JS_ToBool(ctx, ARG(2));
        else if (!strcmp(p, "value") && k == 5) { Slider* s = static_cast<Slider*>(w); s->value = iclamp(i32(ctx, ARG(2)), s->minV, s->maxV); }
        else if (!strcmp(p, "selected") && k == 3) static_cast<ListView*>(w)->select(i32(ctx, ARG(2), -1), false);
        else if (!strcmp(p, "enabled")) w->enabled = JS_ToBool(ctx, ARG(2));
        else if (!strcmp(p, "visible")) w->visible = JS_ToBool(ctx, ARG(2));
        w->invalidate();
    }
    heap::kfree(p);
    return JS_UNDEFINED;
}

NATIVE(nMove) {
    App* a = appOf(ctx);
    if (Widget* w = widget(a, i32(ctx, ARG(0), -2))) { w->setRect(Rect(i32(ctx, ARG(1)), i32(ctx, ARG(2)), i32(ctx, ARG(3), w->r.w), i32(ctx, ARG(4), w->r.h))); a->win->invalidate(); }
    return JS_UNDEFINED;
}
NATIVE(nFocusW) { App* a = appOf(ctx); if (Widget* w = widget(a, i32(ctx, ARG(0), -2))) w->focus(); return JS_UNDEFINED; }
NATIVE(nClose) { App* a = appOf(ctx); if (a->win) a->win->close(); return JS_UNDEFINED; }

ListData* listOf(App* a, int h) {
    if (!widget(a, h) || a->win->kinds[h] != 3) return nullptr;
    return &a->win->lists[h];
}

NATIVE(nListAdd) {
    App* a = appOf(ctx);
    ListData* l = listOf(a, i32(ctx, ARG(0), -2));
    if (!l) return JS_UNDEFINED;
    if (l->n >= l->cap) {
        int nc = l->cap ? l->cap * 2 : 16;
        char** ni = static_cast<char**>(heap::kmalloc(sizeof(char*) * (u64)nc));
        if (!ni) return JS_UNDEFINED;
        if (l->items) { memcpy(ni, l->items, sizeof(char*) * (u64)l->n); heap::kfree(l->items); }
        l->items = ni; l->cap = nc;
    }
    char* s = str(ctx, ARG(1));
    if (s) l->items[l->n++] = s;
    a->win->ws[i32(ctx, ARG(0))]->invalidate();
    return JS_UNDEFINED;
}
NATIVE(nListSet) {
    App* a = appOf(ctx);
    ListData* l = listOf(a, i32(ctx, ARG(0), -2));
    int i = i32(ctx, ARG(1), -1);
    if (!l || i < 0 || i >= l->n) return JS_UNDEFINED;
    char* s = str(ctx, ARG(2));
    if (s) { heap::kfree(l->items[i]); l->items[i] = s; }
    a->win->ws[i32(ctx, ARG(0))]->invalidate();
    return JS_UNDEFINED;
}
NATIVE(nListRemove) {
    App* a = appOf(ctx);
    int h = i32(ctx, ARG(0), -2);
    ListData* l = listOf(a, h);
    int i = i32(ctx, ARG(1), -1);
    if (!l || i < 0 || i >= l->n) return JS_UNDEFINED;
    heap::kfree(l->items[i]);
    for (int k = i; k + 1 < l->n; ++k) l->items[k] = l->items[k + 1];
    --l->n;
    ListView* lv = static_cast<ListView*>(a->win->ws[h]);
    if (lv->selected >= l->n) lv->selected = l->n - 1;
    lv->invalidate();
    return JS_UNDEFINED;
}
NATIVE(nListClear) {
    App* a = appOf(ctx);
    int h = i32(ctx, ARG(0), -2);
    ListData* l = listOf(a, h);
    if (!l) return JS_UNDEFINED;
    for (int k = 0; k < l->n; ++k) heap::kfree(l->items[k]);
    l->n = 0;
    static_cast<ListView*>(a->win->ws[h])->reset();
    return JS_UNDEFINED;
}
NATIVE(nListCount) { App* a = appOf(ctx); ListData* l = listOf(a, i32(ctx, ARG(0), -2)); return JS_NewInt32(ctx, l ? l->n : 0); }
NATIVE(nListItem) {
    App* a = appOf(ctx);
    ListData* l = listOf(a, i32(ctx, ARG(0), -2));
    int i = i32(ctx, ARG(1), -1);
    if (!l || i < 0 || i >= l->n) return JS_UNDEFINED;
    return JS_NewString(ctx, l->items[i]);
}

CanvasW* canvasOf(App* a, int h) {
    if (!widget(a, h) || a->win->kinds[h] != 6) return nullptr;
    CanvasW* c = static_cast<CanvasW*>(a->win->ws[h]);
    c->ensure();
    return c->s.px ? c : nullptr;
}

double num(JSContext* ctx, JSValueConst v) { double d = 0; JS_ToFloat64(ctx, &d, v); return d; }

NATIVE(nDraw) {
    App* a = appOf(ctx);
    CanvasW* c = canvasOf(a, i32(ctx, ARG(0), -2));
    if (!c) return JS_UNDEFINED;
    int op = i32(ctx, ARG(1));
    u32 col = color(ctx, ARG(2), 0xFF000000);
    Painter p(c->s);
    float x = (float)num(ctx, ARG(3)), y = (float)num(ctx, ARG(4)), z = (float)num(ctx, ARG(5)), w = (float)num(ctx, ARG(6)), v = (float)num(ctx, ARG(7));
    switch (op) {
        case 0: c->s.clear(premul(col)); break;
        case 1: p.fill(Rect((int)x, (int)y, (int)z, (int)w), col); break;
        case 2: p.fillRound(Rect((int)x, (int)y, (int)z, (int)w), v, col); break;
        case 3: p.fillCircle(x, y, z, col); break;
        case 4: p.line(x, y, z, w, v > 0 ? v : 1, col); break;
        default: break;
    }
    c->invalidate();
    return JS_UNDEFINED;
}

NATIVE(nDrawText) {
    App* a = appOf(ctx);
    CanvasW* c = canvasOf(a, i32(ctx, ARG(0), -2));
    if (!c) return JS_UNDEFINED;
    char* s = str(ctx, ARG(3));
    if (!s) return JS_UNDEFINED;
    int size = iclamp(i32(ctx, ARG(5), 15), 8, 96);
    Painter p(c->s);
    p.text(i32(ctx, ARG(1)), i32(ctx, ARG(2)), s, ui::font(size, ui::REGULAR, ui::SANS), color(ctx, ARG(4), 0xFF000000));
    heap::kfree(s);
    c->invalidate();
    return JS_UNDEFINED;
}

NATIVE(nNotify) {
    App* a = appOf(ctx);
    char* t = str(ctx, ARG(0)); char* b = str(ctx, ARG(1));
    desk::notify(t ? t : a->name, b ? b : "", a->icon[0] ? a->icon : "app-hello");
    if (t) heap::kfree(t);
    if (b) heap::kfree(b);
    return JS_UNDEFINED;
}
NATIVE(nOpen) {
    char* p = str(ctx, ARG(0));
    bool ok = p && desk::openPath(p);
    if (p) heap::kfree(p);
    return JS_NewBool(ctx, ok);
}

// "." и ".." убираем на месте: проверки прав ниже сравнивают начало строки, а fs::resolve
// ".." понимает. Без этого "../../что угодно" читалось мимо своей папки, а "./app.ini"
// проходил проверку как не app.ini, и приложение выдавало себе права.
void normalizePath(char* full, int cap) {
    char out[512];
    int o = 0;
    int starts[64]; int depth = 0;
    const char* q = full;
    while (*q) {
        while (*q == '/') ++q;
        if (!*q) break;
        const char* e = q;
        while (*e && *e != '/') ++e;
        int len = (int)(e - q);
        if (len == 1 && q[0] == '.') { q = e; continue; }
        if (len == 2 && q[0] == '.' && q[1] == '.') { if (depth) o = starts[--depth]; q = e; continue; }
        if (depth < 64) starts[depth++] = o;
        if (o + 1 + len >= (int)sizeof(out) || o + 1 + len >= cap) break;
        out[o++] = '/';
        for (int i = 0; i < len; ++i) out[o++] = q[i];
        q = e;
    }
    if (!o) out[o++] = '/';
    out[o] = 0;
    for (int i = 0; i <= o; ++i) full[i] = out[i];
}

void fullPath(App* a, const char* p, char* full, int cap) {
    if (p[0] == '~' && (p[1] == '/' || !p[1])) { fs::pathOf(desk::homeDir(), full, cap); scat(full, p + 1, cap); }
    else if (p[0] == '/') scopy(full, p, cap);
    else { fs::pathOf(appDir(a), full, cap); scat(full, "/", cap); scat(full, p, cap); }
    normalizePath(full, cap);
}

// Разрешение desk живёт в app.ini, а доверенный код в ~/Приложения. Дай обычному
// приложению туда писать, и оно выдаст разрешение себе или подменит main.js у
// соседа с разрешением. Своя папка остаётся доступной, кроме самого app.ini.
bool protectedPath(App* a, const char* full) {
    if (a->trusted) return false;
    if (inAutostart(full)) return true;
    char apps[220];
    fs::pathOf(desk::homeDir(), apps, sizeof(apps));
    scat(apps, "/Приложения/", sizeof(apps));
    if (strncmp(full, apps, strlen(apps))) return false;
    int dl = (int)strlen(a->dir);
    if (!dl || strncmp(full, a->dir, (u64)dl) || full[dl] != '/') return true;
    return !strcmp(full + dl + 1, "app.ini");
}

bool telegramSecret(const char* full) {
    for (const char* s = full; *s; ++s)
        if (!strncmp(s, "/.telegram", 10) && (s[10] == '/' || !s[10])) return true;
    return false;
}

bool baseMayWrite(App* a, const char* full) {
    if (telegramSecret(full) || protectedPath(a, full)) return false;
    char t[300]; scopy(t, full, sizeof(t));
    for (;;) {
        fs::Node* n = fs::resolve(t, nullptr);
        if (n) return n->isDir ? fs::canCreateIn(n, fs::UID_USER) : fs::canWrite(n, fs::UID_USER);
        int l = (int)strlen(t);
        while (l > 0 && t[l - 1] != '/') --l;
        if (l <= 1) return fs::canCreateIn(fs::root(), fs::UID_USER);
        t[l - 1] = 0;
    }
}

// У приложений api=2 без права files своя папка и выбранное в диалоге (appapi.cpp).
bool mayWrite(App* a, const char* full) { return baseMayWrite(a, full) && api2MayWrite(a, full); }

fs::Node* lookupPath(App* a, JSContext* ctx, JSValueConst v) {
    char* p = str(ctx, v);
    if (!p) return nullptr;
    char full[300]; fullPath(a, p, full, sizeof(full));
    heap::kfree(p);
    // Ключи Телеграма дают полный доступ к аккаунту. Их не получит никто, даже
    // приложение с правом desk: такое право про оформление, а не про переписку.
    if (telegramSecret(full) || !api2MayRead(a, full)) return nullptr;
    return fs::resolve(full, nullptr);
}

NATIVE(nFsRead) {
    App* a = appOf(ctx);
    fs::Node* n = lookupPath(a, ctx, ARG(0));
    if (!n || n->isDir || !fs::load(n)) return JS_NULL;
    return JS_NewStringLen(ctx, n->data ? n->data : "", n->data ? (size_t)n->size : 0);
}
NATIVE(nFsWrite) {
    App* a = appOf(ctx);
    char* p = str(ctx, ARG(0));
    if (!p) return JS_FALSE;
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, ARG(1));
    bool ok = false;
    if (s) {
        char full[300]; fullPath(a, p, full, sizeof(full));
        fs::Node* n = fs::resolve(full, nullptr);
        if (!mayWrite(a, full)) ok = false;
        else if (!n) ok = fs::writePath(full, s, len) != nullptr;
        else ok = !n->isDir && fs::write(n, s, len, false);
        JS_FreeCString(ctx, s);
    }
    heap::kfree(p);
    return JS_NewBool(ctx, ok);
}
NATIVE(nFsList) {
    App* a = appOf(ctx);
    fs::Node* d = lookupPath(a, ctx, ARG(0));
    JSValue arr = JS_NewArray(ctx);
    if (!d || !d->isDir) return arr;
    fs::list(d);
    int i = 0;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) JS_SetPropertyUint32(ctx, arr, (u32)i++, JS_NewString(ctx, c->name));
    return arr;
}
NATIVE(nFsExists) { App* a = appOf(ctx); return JS_NewBool(ctx, lookupPath(a, ctx, ARG(0)) != nullptr); }
NATIVE(nFsMkdir) {
    App* a = appOf(ctx);
    char* p = str(ctx, ARG(0));
    if (!p) return JS_FALSE;
    char full[300]; fullPath(a, p, full, sizeof(full));
    heap::kfree(p);
    return JS_NewBool(ctx, mayWrite(a, full) && fs::mkdirs(full) != nullptr);
}
NATIVE(nFsRemove) {
    App* a = appOf(ctx);
    fs::Node* n = lookupPath(a, ctx, ARG(0));
    char full[300];
    if (n) fs::pathOf(n, full, sizeof(full));
    return JS_NewBool(ctx, n && !protectedPath(a, full) && fs::canChange(n, fs::UID_USER) && fs::remove(n));
}

const JSCFunctionListEntry API[] = {
    JS_CFUNC_DEF("log", 1, nLog), JS_CFUNC_DEF("error", 1, nError), JS_CFUNC_DEF("now", 0, nNow),
    JS_CFUNC_DEF("window", 3, nWindow), JS_CFUNC_DEF("make", 9, nMake), JS_CFUNC_DEF("get", 2, nGet), JS_CFUNC_DEF("set", 3, nSet),
    JS_CFUNC_DEF("move", 5, nMove), JS_CFUNC_DEF("focusW", 1, nFocusW), JS_CFUNC_DEF("close", 0, nClose),
    JS_CFUNC_DEF("listAdd", 2, nListAdd), JS_CFUNC_DEF("listSet", 3, nListSet), JS_CFUNC_DEF("listRemove", 2, nListRemove),
    JS_CFUNC_DEF("listClear", 1, nListClear), JS_CFUNC_DEF("listCount", 1, nListCount), JS_CFUNC_DEF("listItem", 2, nListItem),
    JS_CFUNC_DEF("draw", 8, nDraw), JS_CFUNC_DEF("drawText", 6, nDrawText),
    JS_CFUNC_DEF("notify", 2, nNotify), JS_CFUNC_DEF("open", 1, nOpen),
    JS_CFUNC_DEF("fsRead", 1, nFsRead), JS_CFUNC_DEF("fsWrite", 2, nFsWrite), JS_CFUNC_DEF("fsList", 1, nFsList),
    JS_CFUNC_DEF("fsExists", 1, nFsExists), JS_CFUNC_DEF("fsMkdir", 1, nFsMkdir), JS_CFUNC_DEF("fsRemove", 1, nFsRemove),
};

void iniValue(const char* ini, const char* key, char* out, int cap) {
    int kl = (int)strlen(key);
    for (const char* s = ini; s && *s;) {
        while (*s == ' ' || *s == '\t') ++s;
        if (!strncmp(s, key, (u64)kl)) {
            const char* v = s + kl;
            while (*v == ' ') ++v;
            if (*v == '=') {
                ++v; while (*v == ' ') ++v;
                int k = 0; while (v[k] && v[k] != '\n' && v[k] != '\r' && k < cap - 1) { out[k] = v[k]; ++k; }
                while (k && out[k - 1] == ' ') --k;
                out[k] = 0;
                return;
            }
        }
        while (*s && *s != '\n') ++s;
        if (*s) ++s;
    }
}

bool hasSuffix(const char* s, const char* suf) {
    int n = (int)strlen(s), m = (int)strlen(suf);
    return n >= m && !strcmp(s + n - m, suf);
}

} // namespace

void appHotkey(void* app, int id) {
    App* a = static_cast<App*>(app);
    JSValue argv[1] = { JS_NewInt32(a->ctx, id) };
    callApp(a, "hotkey", 1, argv);
}

// Что нужно модулю appapi.cpp от приложения.
void hookFullPath(void* app, const char* p, char* full, int cap) { fullPath(static_cast<App*>(app), p, full, cap); }
bool hookMayWrite(void* app, const char* full) { return baseMayWrite(static_cast<App*>(app), full); }
Surface* hookCanvas(void* app, int h) { CanvasW* c = canvasOf(static_cast<App*>(app), h); return c ? &c->s : nullptr; }
void hookCanvasDirty(void* app, int h) { if (CanvasW* c = canvasOf(static_cast<App*>(app), h)) c->invalidate(); }
ui::Window* hookWindow(void* app) { return static_cast<App*>(app)->win; }
void hookCall(void* app, const char* fn, int argc, JSValue* argv) { callApp(static_cast<App*>(app), fn, argc, argv); }
const char* hookDir(void* app) { return static_cast<App*>(app)->dir; }
JSContext* hookContext(void* app) { return static_cast<App*>(app)->ctx; }
const AppHooks HOOKS = { hookFullPath, hookMayWrite, hookCanvas, hookCanvasDirty, hookWindow, hookCall, hookDir, hookContext };

u32 g_nextPerms = 0;
int g_nextApi = 1;

ui::Window* runSource(const char* src, const char* name, const char* dir, const char* icon, AppOut out, bool trusted) {
    App* a = static_cast<App*>(heap::kmalloc(sizeof(App)));
    if (!a) return nullptr;
    new (a) App();
    scopy(a->name, name && *name ? name : "Приложение", sizeof(a->name));
    scopy(a->dir, dir ? dir : "", sizeof(a->dir));
    scopy(a->icon, icon && *icon && icons::has(icon) ? icon : "app-hello", sizeof(a->icon));
    a->out = out;
    a->trusted = trusted;
    a->perms = g_nextPerms | (trusted ? PERM_DESK : 0);
    a->apiVersion = g_nextApi;
    g_nextPerms = 0; g_nextApi = 1;
    a->rt = JS_NewRuntime();
    if (!a->rt) { heap::kfree(a); return nullptr; }
    JS_SetMemoryLimit(a->rt, 64ull << 20);
    JS_SetMaxStackSize(a->rt, 160 * 1024);
    JS_SetInterruptHandler(a->rt, interrupt, a);
    a->ctx = JS_NewContext(a->rt);
    if (!a->ctx) { JS_FreeRuntime(a->rt); heap::kfree(a); return nullptr; }
    JS_SetContextOpaque(a->ctx, a);
    a->api = JS_NewObject(a->ctx);
    JS_SetPropertyFunctionList(a->ctx, a->api, API, sizeof(API) / sizeof(API[0]));
    if (trusted) installDeskApi(a->ctx, a->api, a);
    installApi2(a->ctx, a->api, a, a->perms, a->apiVersion, HOOKS);
    JSValue g = JS_GetGlobalObject(a->ctx);
    JS_SetPropertyStr(a->ctx, g, "__a", JS_DupValue(a->ctx, a->api));
    JS_FreeValue(a->ctx, g);

    enter(a);
    JSValue r = JS_Eval(a->ctx, PRELUDE, strlen(PRELUDE), "app-prelude.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) reportExc(a);
    JS_FreeValue(a->ctx, r);
    r = JS_Eval(a->ctx, PRELUDE2, strlen(PRELUDE2), "app-prelude2.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) reportExc(a);
    JS_FreeValue(a->ctx, r);
    char fname[128]; scopy(fname, a->name, sizeof(fname)); scat(fname, ".js", sizeof(fname));
    r = JS_Eval(a->ctx, src, strlen(src), fname, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) reportExc(a);
    JS_FreeValue(a->ctx, r);
    runJobs(a);
    a->deadline = 0;

    if (a->win) return a->win;
    int pending = callApp(a, "tick", 0, nullptr);
    if (pending > 0 || deskApiHolds(a)) {
        // Скрипту автозапуска окно не нужно, но таймерам и клавишам нужен хозяин.
        bool bg = g_background;
        AppWin* w = new AppWin(a, a->name, bg ? 1 : 320, bg ? 1 : 120, bg ? u32(WF_POPUP | WF_NOTASKBAR | WF_NOFOCUS | WF_NOSHADOW) : WF_NORMAL);
        w->setIcon(a->icon);
        if (bg) w->moveTo(-16, -16);
        else w->centerOn(nullptr);
        wm::add(w, !bg);
        a->win = w;
        return w;
    }
    JS_FreeValue(a->ctx, a->api);
    JS_FreeContext(a->ctx);
    JS_FreeRuntime(a->rt);
    heap::kfree(a);
    return nullptr;
}

// Согласие на права хранится по папке приложения: ключ - хеш пути, значение - маска.
void consentKey(const char* dir, char* key, int cap) {
    u32 h = 2166136261u;
    for (const char* c = dir; *c; ++c) { h ^= (u8)*c; h *= 16777619u; }
    scopy(key, "app.perm.", cap);
    char hex[9];
    for (int i = 0; i < 8; ++i) hex[i] = "0123456789abcdef"[(h >> (28 - 4 * i)) & 15];
    hex[8] = 0;
    scat(key, hex, cap);
}
bool consented(const char* dir, u32 perms) {
    char key[32]; consentKey(dir, key, sizeof(key));
    u32 have = (u32)desk::cfgInt(key, 0);
    return (have & perms) == perms;
}

void askConsent(const char* path, const char* name, u32 perms) {
    char text[700] = "Приложение просит:\n";
    for (int i = 0; i < PERM_COUNT; ++i)
        if ((perms & (1u << i)) && (1u << i) != PERM_DESK) { scat(text, "  - ", sizeof(text)); scat(text, permTitle(i), sizeof(text)); scat(text, "\n", sizeof(text)); }
    scat(text, "\nРазрешить и запустить?", sizeof(text));
    char* p = static_cast<char*>(heap::kmalloc(strlen(path) + 1));
    if (!p) return;
    scopy(p, path, (int)strlen(path) + 1);
    char title[128]; scopy(title, name, sizeof(title));
    ui::messageBox(nullptr, title, text, "Разрешить|Отмена", ui::DLG_QUESTION, [p, perms](int pick) {
        if (pick == 0) {
            char dir[256];
            fs::Node* n = fs::resolve(p, nullptr);
            if (n) {
                fs::pathOf(n, dir, sizeof(dir));
                char key[32]; consentKey(dir, key, sizeof(key));
                desk::setCfgInt(key, (int)perms);
                runApp(p);
            }
        }
        heap::kfree(p);
    });
}

namespace { constexpr const char* LAYER_DIR = "/linux/apps/"; }

ui::Window* runApp(const char* path, AppOut out) {
    if (!strncmp(path, LAYER_DIR, strlen(LAYER_DIR))) { desk::launchLayerApp(path + strlen(LAYER_DIR)); return nullptr; }
    fs::Node* n = fs::resolve(path, nullptr);
    if (!n) return nullptr;
    char dir[256], name[96] = {}, icon[32] = {}, main[96] = "main.js";
    bool trusted = false;
    u32 perms = 0;
    int api = 1;
    char linuxRun[160] = {};
    bool x11 = true;
    fs::Node* mainF = nullptr;
    if (n->isDir) {
        fs::list(n);
        fs::pathOf(n, dir, sizeof(dir));
        fs::Node* ini = fs::find(n, "app.ini");
        if (ini && fs::load(ini) && ini->data) {
            char* t = static_cast<char*>(heap::kmalloc(ini->size + 1));
            if (t) {
                memcpy(t, ini->data, ini->size); t[ini->size] = 0;
                iniValue(t, "name", name, sizeof(name));
                iniValue(t, "icon", icon, sizeof(icon));
                char m[96] = {}; iniValue(t, "main", m, sizeof(m));
                if (m[0]) scopy(main, m, sizeof(main));
                trusted = wantsDesk(t);
                char pl[160] = {}; iniValue(t, "permissions", pl, sizeof(pl));
                perms = parsePermissions(pl);
                char av[8] = {}; iniValue(t, "api", av, sizeof(av));
                api = av[0] >= '2' && av[0] <= '9' ? av[0] - '0' : 1;
                iniValue(t, "linux", linuxRun, sizeof(linuxRun));
                char xv[8] = {}; iniValue(t, "x11", xv, sizeof(xv));
                x11 = xv[0] != '0';
                heap::kfree(t);
            }
        }
        if (!name[0]) {
            scopy(name, n->name, sizeof(name));
            if (hasSuffix(name, ".yapp")) name[strlen(name) - 5] = 0;
        }
        // Программа Linux в папке приложения: своё окно через слой Linux, JS не нужен.
        if (linuxRun[0]) { desk::launchLinuxApp(dir, linuxRun, x11, name, icons::has(icon) ? icon : nullptr); return nullptr; }
        mainF = fs::find(n, main);
    } else {
        mainF = n;
        fs::pathOf(n->parent, dir, sizeof(dir));
        scopy(name, n->name, sizeof(name));
        if (hasSuffix(name, ".js")) name[strlen(name) - 3] = 0;
    }
    if (!mainF || !fs::load(mainF) || !mainF->data) {
        desk::notify(name[0] ? name : "Приложение", "Не найден главный файл (main.js).", "shield-alert", desk::N_WARN);
        return nullptr;
    }
    // Новые права спрашиваем один раз: что приложение просит, человек видит до запуска.
    // desk у старых приложений и автозапуск остаются как были.
    u32 risky = perms & ~(u32)PERM_DESK;
    if (api >= 2 && risky && !consented(dir, perms)) {
        askConsent(path, name, perms);
        return nullptr;
    }
    char* src = static_cast<char*>(heap::kmalloc(mainF->size + 1));
    if (!src) return nullptr;
    memcpy(src, mainF->data, mainF->size); src[mainF->size] = 0;
    g_nextPerms = perms;
    g_nextApi = api;
    ui::Window* w = runSource(src, name, dir, icon, out, trusted || inAutostart(dir));
    heap::kfree(src);
    return w;
}

ui::Window* runFromEditor(const char* src, const char* name, const char* dir, const char* icon, AppOut out) {
    u32 perms = 0;
    int api = 1;
    bool trusted = false;
    fs::Node* d = dir && *dir ? fs::resolve(dir, nullptr) : nullptr;
    fs::Node* ini = d ? fs::find(d, "app.ini") : nullptr;
    if (ini && fs::load(ini) && ini->data) {
        char* t = static_cast<char*>(heap::kmalloc(ini->size + 1));
        if (t) {
            memcpy(t, ini->data, ini->size); t[ini->size] = 0;
            char pl[160] = {}; iniValue(t, "permissions", pl, sizeof(pl));
            perms = parsePermissions(pl);
            char av[8] = {}; iniValue(t, "api", av, sizeof(av));
            api = av[0] >= '2' && av[0] <= '9' ? av[0] - '0' : 1;
            trusted = wantsDesk(t);
            heap::kfree(t);
        }
    }
    g_nextPerms = perms;
    g_nextApi = api;
    return runSource(src, name, dir, icon, out, trusted);
}

bool inAutostart(const char* full) {
    char home[200];
    fs::pathOf(desk::homeDir(), home, sizeof(home));
    scat(home, "/", sizeof(home));
    scat(home, AUTOSTART, sizeof(home));
    int n = (int)strlen(home);
    return !strncmp(full, home, (u64)n) && (!full[n] || full[n] == '/');
}

bool wantsDesk(const char* ini) {
    char v[64] = {};
    iniValue(ini, "permissions", v, sizeof(v));
    for (const char* p = v; *p; ++p) if (!strncmp(p, "desk", 4)) return true;
    return false;
}

void runAutostart() {
    fs::Node* d = fs::find(desk::homeDir(), AUTOSTART);
    if (!d || !d->isDir) return;
    fs::list(d);
    g_background = true;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (!hasSuffix(c->name, ".js") && !isAppPath(c->name)) continue;
        char path[256];
        fs::pathOf(c, path, sizeof(path));
        runApp(path);
    }
    g_background = false;
}

fs::Node* appsDir() {
    fs::Node* h = desk::homeDir();
    fs::Node* d = fs::find(h, "Приложения");
    if (!d) d = fs::mkdir(h, "Приложения");
    return d && d->isDir ? d : nullptr;
}

bool installApp(const char* path, char* nameOut, int cap) {
    fs::Node* n = fs::resolve(path, nullptr);
    fs::Node* dst = appsDir();
    if (!n || !n->isDir || !dst) return false;
    if (n->parent == dst) { if (nameOut) scopy(nameOut, n->name, cap); return true; }
    fs::list(n);
    if (fs::Node* old = fs::find(dst, n->name)) fs::remove(old);
    fs::Node* c = fs::copy(n, dst);
    if (c && nameOut) scopy(nameOut, c->name, cap);
    return c != nullptr;
}

namespace {
// Программы Linux из окна "Программы Linux" стоят в Пуске рядом со своими.
int layerApps(InstalledApp* out, int cap) {
    int n = 0;
    for (int i = 0; i < linuxpack::MAX_LAYERS && n < cap; ++i) {
        const char* id = linuxpack::layerId(i);
        lxstore::LaunchInfo info;
        if (!*id || !lxstore::launchInfo(id, info)) continue;
        InstalledApp& a = out[n++];
        scopy(a.path, LAYER_DIR, sizeof(a.path));
        scopy(a.path + strlen(LAYER_DIR), id, (int)(sizeof(a.path) - strlen(LAYER_DIR)));
        scopy(a.name, info.name, sizeof(a.name));
        scopy(a.icon, info.icon, sizeof(a.icon));
    }
    return n;
}

int ownApps(InstalledApp* out, int cap) {
    fs::Node* d = fs::find(desk::homeDir(), "Приложения");
    if (!d || !d->isDir) return 0;
    fs::list(d);
    int n = 0;
    for (fs::Node* c = d->firstChild; c && n < cap; c = c->nextSibling) {
        if (!c->isDir || !hasSuffix(c->name, ".yapp")) continue;
        InstalledApp& a = out[n];
        fs::pathOf(c, a.path, sizeof(a.path));
        scopy(a.name, c->name, sizeof(a.name));
        a.name[strlen(a.name) - 5] = 0;
        scopy(a.icon, "app-hello", sizeof(a.icon));
        fs::Node* ini = fs::find(c, "app.ini");
        if (ini && fs::load(ini) && ini->data) {
            char* t = static_cast<char*>(heap::kmalloc(ini->size + 1));
            if (t) {
                memcpy(t, ini->data, ini->size); t[ini->size] = 0;
                char v[96] = {};
                iniValue(t, "name", v, sizeof(v)); if (v[0]) scopy(a.name, v, sizeof(a.name));
                v[0] = 0; iniValue(t, "icon", v, sizeof(v)); if (v[0] && icons::has(v)) scopy(a.icon, v, sizeof(a.icon));
                heap::kfree(t);
            }
        }
        ++n;
    }
    return n;
}

}

int installedApps(InstalledApp* out, int cap) {
    int n = ownApps(out, cap);
    return n + layerApps(out + n, cap - n);
}

bool isAppPath(const char* name) { return hasSuffix(name, ".yapp"); }

bool checkSource(const char* src, AppOut out) {
    JSRuntime* rt = JS_NewRuntime();
    if (!rt) return false;
    JSContext* ctx = JS_NewContext(rt);
    bool ok = false;
    if (ctx) {
        JSValue r = JS_Eval(ctx, src, strlen(src), "main.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        ok = !JS_IsException(r);
        if (!ok && out) {
            JSValue e = JS_GetException(ctx);
            const char* s = JS_ToCString(ctx, e);
            JSValue st = JS_IsObject(e) ? JS_GetPropertyStr(ctx, e, "stack") : JS_UNDEFINED;
            const char* ss = JS_IsString(st) ? JS_ToCString(ctx, st) : nullptr;
            out(s ? s : "ошибка"); out("\n");
            if (ss) { out(ss); JS_FreeCString(ctx, ss); }
            if (s) JS_FreeCString(ctx, s);
            JS_FreeValue(ctx, st);
            JS_FreeValue(ctx, e);
        }
        JS_FreeValue(ctx, r);
        JS_FreeContext(ctx);
    }
    JS_FreeRuntime(rt);
    return ok;
}

} // namespace yvak::js
