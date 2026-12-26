// ЫвакОС - хранение задач и событий: ~/.ывак/задачи/*.txt (простой текст,

#include "../ui/locale.hpp"
#include "tasksdata.hpp"
#include "fileutil.hpp"
#include "applist.hpp"
#include "../drivers/rtc.hpp"
#include "../audio/audio.hpp"
#include "../lib/string.h"

namespace yvak::desk::data {
namespace {
Task* g_tasks = nullptr;
int g_nt = 0;
Event* g_events = nullptr;
int g_ne = 0;
char g_lists[MAX_LISTS][48];
int g_nl = 0;
u32 g_nextId = 1;
bool g_loaded = false;
u64 g_lastTick = 0;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

bool ensure() {
    if (!g_tasks) g_tasks = (Task*)allocBytes(sizeof(Task) * MAX_TASKS);
    if (!g_events) g_events = (Event*)allocBytes(sizeof(Event) * MAX_EVENTS);
    return g_tasks && g_events;
}

struct Out { char* b; int n, cap; };
void put(Out& o, const char* s) { s = ui::locale::part(s);
    for (; *s; ++s) {
        if (o.n + 4 >= o.cap) {
            int nc = o.cap ? o.cap * 2 : 8192;
            char* nb = (char*)allocBytes((u64)nc);
            if (!nb) return;
            if (o.b) { memcpy(nb, o.b, (u64)o.n); freeBytes(o.b); }
            o.b = nb; o.cap = nc;
        }
        o.b[o.n++] = *s;
    }
}
void putEsc(Out& o, const char* s) {
    char t[3] = { 0, 0, 0 };
    for (; *s; ++s) {
        if (*s == '\n') put(o, "\\n");
        else if (*s == '|') put(o, "\\p");
        else if (*s == '\\') put(o, "\\\\");
        else { t[0] = *s; put(o, t); }
    }
}
void putNum(Out& o, i64 v) {
    char t[24]; int k = 0; bool neg = v < 0; u64 u = neg ? (u64)-v : (u64)v;
    do { t[k++] = (char)('0' + u % 10); u /= 10; } while (u);
    char r[24]; int j = 0; if (neg) r[j++] = '-'; while (k) r[j++] = t[--k]; r[j] = 0;
    put(o, r);
}

const char* field(const char* p, const char* end, char* out, int cap) {
    int k = 0;
    while (p < end && *p != '|') {
        char c = *p++;
        if (c == '\\' && p < end) { char e = *p++; c = e == 'n' ? '\n' : e == 'p' ? '|' : e; }
        if (k < cap - 1) out[k++] = c;
    }
    out[k] = 0;
    if (p < end && *p == '|') ++p;
    return p;
}
i64 num(const char* s) { i64 v = 0; bool neg = *s == '-'; if (neg) ++s; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return neg ? -v : v; }

fs::Node* dir() { return appDataDir("задачи"); }
}

u32 nowLocal() { i64 v = (i64)rtc::epoch() + (i64)rtc::tzOffset() * 60; return v < 0 ? 0 : (u32)v; }
int dayOf(int y, int m, int d) { rtc::DateTime t{ y, m, d, 0, 0, 0, 0 }; return (int)(rtc::toEpoch(t) / 86400); }
int today() { return (int)(nowLocal() / 86400); }
void dayDate(int day, int& y, int& m, int& d) { rtc::DateTime t = rtc::fromEpoch((u64)day * 86400); y = t.year; m = t.month; d = t.day; }

void dayText(int day, char* out) {
    int t = today();
    if (day == t) { scopy(out, "Сегодня", 32); return; }
    if (day == t + 1) { scopy(out, "Завтра", 32); return; }
    if (day == t - 1) { scopy(out, "Вчера", 32); return; }
    int y, m, d; dayDate(day, y, m, d);
    int k = 0;
    const char* wd = rtc::weekdayShort(rtc::weekdayOf(y, m, d));
    for (; *wd; ++wd) out[k++] = *wd;
    out[k++] = ','; out[k++] = ' ';
    if (d >= 10) out[k++] = (char)('0' + d / 10);
    out[k++] = (char)('0' + d % 10); out[k++] = ' ';
    const char* mn = rtc::monthName(m);
    for (int i = 0; mn[i] && i < 6; ++i) out[k++] = mn[i];
    if (y != (int)(rtc::fromEpoch((u64)t * 86400).year)) { out[k++] = ' '; int yy = y; char b[6]; int q = 0; do { b[q++] = (char)('0' + yy % 10); yy /= 10; } while (yy); while (q) out[k++] = b[--q]; }
    out[k] = 0;
}

void load() {
    g_loaded = true;
    if (!ensure()) return;
    g_nt = g_ne = g_nl = 0;
    fs::Node* d = dir();
    char buf[700];
    if (fs::Node* f = fs::find(d, "списки.txt")) {
        const char* p = f->data; const char* e = p + f->size;
        while (p < e && g_nl < MAX_LISTS) {
            const char* le = p; while (le < e && *le != '\n') ++le;
            if (le > p) { field(p, le, buf, 48); scopy(g_lists[g_nl++], buf, 48); }
            p = le + 1;
        }
    }
    if (fs::Node* f = fs::find(d, "задачи.txt")) {
        const char* p = f->data; const char* e = p + f->size;
        while (p < e && g_nt < MAX_TASKS) {
            const char* le = p; while (le < e && *le != '\n') ++le;
            if (le > p) {
                Task& t = g_tasks[g_nt];
                const char* q = p;
                q = field(q, le, buf, 32); t.id = (u32)num(buf);
                q = field(q, le, buf, 32); t.list = (int)num(buf);
                q = field(q, le, buf, 32); t.done = buf[0] == '1';
                q = field(q, le, buf, 32); t.star = buf[0] == '1';
                q = field(q, le, buf, 32); t.myDay = buf[0] == '1';
                q = field(q, le, buf, 32); t.due = (int)num(buf);
                q = field(q, le, buf, 32); t.remind = (u32)num(buf);
                q = field(q, le, buf, 32); t.reminded = buf[0] == '1';
                q = field(q, le, buf, 32); t.created = (u32)num(buf);
                q = field(q, le, buf, 32); t.doneAt = (u32)num(buf);
                q = field(q, le, t.title, sizeof(t.title));
                q = field(q, le, t.notes, sizeof(t.notes));
                if (t.list >= g_nl) t.list = -1;
                if (t.id >= g_nextId) g_nextId = t.id + 1;
                ++g_nt;
            }
            p = le + 1;
        }
    }
    if (fs::Node* f = fs::find(d, "события.txt")) {
        const char* p = f->data; const char* e = p + f->size;
        while (p < e && g_ne < MAX_EVENTS) {
            const char* le = p; while (le < e && *le != '\n') ++le;
            if (le > p) {
                Event& v = g_events[g_ne];
                const char* q = p;
                q = field(q, le, buf, 32); v.id = (u32)num(buf);
                q = field(q, le, buf, 32); v.day = (int)num(buf);
                q = field(q, le, buf, 32); v.start = (int)num(buf);
                q = field(q, le, buf, 32); v.dur = (int)num(buf);
                q = field(q, le, buf, 32); v.color = (int)num(buf);
                q = field(q, le, buf, 32); v.reminded = buf[0] == '1';
                q = field(q, le, v.title, sizeof(v.title));
                q = field(q, le, v.place, sizeof(v.place));
                if (v.id >= g_nextId) g_nextId = v.id + 1;
                ++g_ne;
            }
            p = le + 1;
        }
    }
}

void save() {
    if (!ensure()) return;
    fs::Node* d = dir();
    Out o{ nullptr, 0, 0 };
    for (int i = 0; i < g_nl; ++i) { putEsc(o, g_lists[i]); put(o, "\n"); }
    writeAll(d, "списки.txt", o.b ? o.b : "", o.n);
    o.n = 0;
    for (int i = 0; i < g_nt; ++i) {
        Task& t = g_tasks[i];
        putNum(o, t.id); put(o, "|"); putNum(o, t.list); put(o, "|"); put(o, t.done ? "1" : "0"); put(o, "|");
        put(o, t.star ? "1" : "0"); put(o, "|"); put(o, t.myDay ? "1" : "0"); put(o, "|"); putNum(o, t.due); put(o, "|");
        putNum(o, t.remind); put(o, "|"); put(o, t.reminded ? "1" : "0"); put(o, "|"); putNum(o, t.created); put(o, "|");
        putNum(o, t.doneAt); put(o, "|"); putEsc(o, t.title); put(o, "|"); putEsc(o, t.notes); put(o, "\n");
    }
    writeAll(d, "задачи.txt", o.b ? o.b : "", o.n);
    o.n = 0;
    for (int i = 0; i < g_ne; ++i) {
        Event& v = g_events[i];
        putNum(o, v.id); put(o, "|"); putNum(o, v.day); put(o, "|"); putNum(o, v.start); put(o, "|"); putNum(o, v.dur); put(o, "|");
        putNum(o, v.color); put(o, "|"); put(o, v.reminded ? "1" : "0"); put(o, "|"); putEsc(o, v.title); put(o, "|"); putEsc(o, v.place); put(o, "\n");
    }
    writeAll(d, "события.txt", o.b ? o.b : "", o.n);
    if (o.b) freeBytes(o.b);
}

int taskCount() { if (!g_loaded) load(); return g_nt; }
Task* task(int i) { return (i >= 0 && i < g_nt) ? &g_tasks[i] : nullptr; }

Task* addTask(const char* title, int list) {
    if (!g_loaded) load();
    if (!ensure() || g_nt >= MAX_TASKS) return nullptr;
    Task& t = g_tasks[g_nt++];
    memset(&t, 0, sizeof(t));
    t.id = g_nextId++;
    t.list = list;
    t.created = nowLocal();
    scopy(t.title, title, sizeof(t.title));
    save();
    return &t;
}

Task* findTask(u32 id) { for (int i = 0; i < g_nt; ++i) if (g_tasks[i].id == id) return &g_tasks[i]; return nullptr; }

void removeTask(u32 id) {
    for (int i = 0; i < g_nt; ++i) if (g_tasks[i].id == id) {
        for (int j = i; j + 1 < g_nt; ++j) g_tasks[j] = g_tasks[j + 1];
        --g_nt; save(); return;
    }
}

int listCount() { if (!g_loaded) load(); return g_nl; }
const char* listName(int i) { return (i >= 0 && i < g_nl) ? g_lists[i] : "Задачи"; }
int addList(const char* name) { if (!g_loaded) load(); if (g_nl >= MAX_LISTS) return -1; scopy(g_lists[g_nl], name, 48); ++g_nl; save(); return g_nl - 1; }
void renameList(int i, const char* name) { if (i >= 0 && i < g_nl) { scopy(g_lists[i], name, 48); save(); } }
void removeList(int i) {
    if (i < 0 || i >= g_nl) return;

    int w = 0;
    for (int k = 0; k < g_nt; ++k) {
        if (g_tasks[k].list == i) continue;
        if (g_tasks[k].list > i) --g_tasks[k].list;
        g_tasks[w++] = g_tasks[k];
    }
    g_nt = w;
    for (int j = i; j + 1 < g_nl; ++j) scopy(g_lists[j], g_lists[j + 1], 48);
    --g_nl;
    save();
}

int eventCount() { if (!g_loaded) load(); return g_ne; }
Event* event(int i) { return (i >= 0 && i < g_ne) ? &g_events[i] : nullptr; }
Event* addEvent(int day, int start, int dur, const char* title) {
    if (!g_loaded) load();
    if (!ensure() || g_ne >= MAX_EVENTS) return nullptr;
    Event& v = g_events[g_ne++];
    memset(&v, 0, sizeof(v));
    v.id = g_nextId++;
    v.day = day; v.start = start; v.dur = dur;
    scopy(v.title, title, sizeof(v.title));
    save();
    return &v;
}
void removeEvent(u32 id) {
    for (int i = 0; i < g_ne; ++i) if (g_events[i].id == id) {
        for (int j = i; j + 1 < g_ne; ++j) g_events[j] = g_events[j + 1];
        --g_ne; save(); return;
    }
}

void tick() {
    u64 now = wm::nowMs();
    if (now - g_lastTick < 2000) return;
    g_lastTick = now;
    if (!g_loaded) { if (!fs::mounted() && now < 5000) return; load(); }
    u32 t = nowLocal();
    bool changed = false;
    for (int i = 0; i < g_nt; ++i) {
        Task& k = g_tasks[i];
        if (k.remind && !k.reminded && !k.done && k.remind <= t) {
            k.reminded = true; changed = true;
            notify("Напоминание", k.title, "app-tasks", N_INFO);
            audio::play(audio::SND_NOTIFY);
        }
    }
    int td = (int)(t / 86400), tm = (int)(t % 86400 / 60);
    for (int i = 0; i < g_ne; ++i) {
        Event& v = g_events[i];
        if (v.reminded || v.start < 0 || v.day != td) continue;

        if (tm >= v.start - 10 && tm <= v.start) {
            v.reminded = true; changed = true;
            char msg[160]; int k = 0;
            char hm[8] = { (char)('0' + v.start / 600), (char)('0' + v.start / 60 % 10), ':', (char)('0' + v.start % 60 / 10), (char)('0' + v.start % 10), ' ', 0 };
            for (const char* c = hm; *c; ++c) msg[k++] = *c;
            for (const char* c = v.title; *c && k < 150; ++c) msg[k++] = *c;
            msg[k] = 0;
            notify("Скоро событие", msg, "app-calendar", N_INFO);
        }
    }
    if (changed) save();
}
}

namespace yvak::desk {
void tasksTick() { data::tick(); }
}
