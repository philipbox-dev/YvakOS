// ЫвакОС - копирование и перенос файлов.
//
// Раньше всё, что ехало на раздел данных (а это весь /home), копировалось одним вызовом
// в потоке интерфейса: фильм с флешки на SSD морозил экран до конца. Теперь мелочь
// (до 8 МБ) копируется сразу, как раньше, а большое уходит потоку "Копирование":
//   - дерево раскладывается в список путей, и поток каждый раз находит файл заново по
//     пути: удалили или переименовали посреди копии - он это увидит, а не полезет в
//     освобождённую память;
//   - читает кусками по 512 КБ под замком ФС, между кусками замок свободен;
//   - на exFAT пишет без общего замка: место занимается сразу, данные идут кусками по
//     4 МБ, запись в каталоге меняется в самом конце (fs::bigBegin/bigPart/bigCommit).
// Окошко с полосой только смотрит на ход и даёт "Отмену".
//
// Совпало имя - вопрос с разницей: размер, дата, что новее и больше. "Заменить" сначала
// копирует под временным именем и только после удачи убирает старое (в Корзину, если
// она на том же диске), так что оборванная копия старый файл не губит.
#include "copyjob.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "fileundo.hpp"
#include "../fs/mount.hpp"
#include "../mem/heap.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../sched/sched.hpp"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
constexpr u64 ASYNC_FROM = 8ull << 20;    // меньше копирую сразу
constexpr u64 SEGMENT = 4ull << 20;       // столько пишу за раз
constexpr u64 READ_PIECE = 512ull << 10;  // столько читаю под замком ФС
constexpr u64 BIG_FROM = 1ull << 20;      // с этого размера на exFAT пишу кусками
constexpr int MAX_ITEMS = 8192;
constexpr int MAX_JOBS = 16;
constexpr int PATH_CAP = 1024;
constexpr int POLL_MS = 100;

enum JobState { J_WAIT, J_RUN, J_OK, J_FAIL, J_CANCEL, J_GONE, J_SPACE };

struct Item { u32 rel; bool dir; u64 size; };

struct Job {
    char src[PATH_CAP] = "";      // откуда
    char dst[PATH_CAP] = "";      // корень копии, создан до старта
    Item* items = nullptr;
    int n = 0;
    char* pool = nullptr;
    u32 poolLen = 0, poolCap = 0;
    u64 total = 0;
    volatile u64 done = 0;
    volatile int cur = 0;
    volatile bool cancel = false;
    volatile int state = J_WAIT;
    // Что сделать в потоке стола после удачи.
    bool moveSource = false;
    bool quiet = false;           // едет по Ctrl+Z: в журнал отмены не писать
    char replaceName[256] = "";   // заменить этот файл копией
    Fn<void()> after;

    ~Job() { if (items) heap::kfree(items); if (pool) heap::kfree(pool); }

    bool addPath(const char* rel, bool dir, u64 size) {
        if (n >= MAX_ITEMS) return false;
        u32 len = (u32)strlen(rel) + 1;
        if (poolLen + len > poolCap) {
            u32 cap = poolCap ? poolCap * 2 : 16384;
            while (cap < poolLen + len) cap *= 2;
            char* p = static_cast<char*>(heap::kmalloc(cap));
            if (!p) return false;
            if (pool) { memcpy(p, pool, poolLen); heap::kfree(pool); }
            pool = p; poolCap = cap;
        }
        memcpy(pool + poolLen, rel, len);
        items[n++] = Item{ poolLen, dir, size };
        poolLen += len;
        total += size;
        return true;
    }
    const char* rel(int i) const { return pool + items[i].rel; }
};

void scopyN(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void join(char* out, const char* a, const char* b) {
    scopyN(out, a, PATH_CAP);
    if (!b[0]) return;
    int l = (int)strlen(out);
    if (l < PATH_CAP - 1 && (l == 0 || out[l - 1] != '/')) out[l++] = '/';
    scopyN(out + l, b, PATH_CAP - l);
}

// Разделить путь на папку и имя: "/a/b/c" -> "/a/b" и "c".
const char* splitLast(char* path) {
    int l = (int)strlen(path), k = l - 1;
    while (k > 0 && path[k] != '/') --k;
    path[k] = 0;
    return path + k + 1;
}

// Обход дерева: родитель всегда раньше детей, поэтому папки создаются по порядку.
bool plan(Job& j, fs::Node* src) {
    j.items = static_cast<Item*>(heap::kmalloc(sizeof(Item) * MAX_ITEMS));
    if (!j.items) return false;
    if (!j.addPath("", src->isDir, src->isDir ? 0 : fs::sizeOf(src))) return false;
    struct Walk { fs::Node* node; int item; };
    static Walk stack[MAX_ITEMS];
    int sp = 0;
    if (src->isDir) stack[sp++] = { src, 0 };
    char rel[PATH_CAP];
    while (sp) {
        Walk w = stack[--sp];
        if (w.node->ext) fs::list(w.node);
        for (fs::Node* c = w.node->firstChild; c; c = c->nextSibling) {
            join(rel, j.rel(w.item), c->name);
            if (!j.addPath(rel, c->isDir, c->isDir ? 0 : fs::sizeOf(c))) return false;
            if (c->isDir) { if (sp >= MAX_ITEMS) return false; stack[sp++] = { c, j.n - 1 }; }
        }
    }
    return true;
}

// --- поток "Копирование" ---

Job* g_jobs[MAX_JOBS];
int g_njobs = 0;
Mutex g_jobsLock;
int g_worker = -1;

// Кусок файла по пути: под замком ФС ровно на READ_PIECE.
bool readInto(const char* path, u64 off, char* out, u64 n) {
    for (u64 k = 0; k < n;) {
        u64 piece = n - k < READ_PIECE ? n - k : READ_PIECE;
        MutexGuard g(fs::treeLock());
        fs::Node* s = fs::lookup(path, nullptr);
        if (!s || s->isDir) return false;
        if (fs::readAt(s, off + k, out + k, piece) != (i64)piece) return false;
        k += piece;
    }
    return true;
}

// Файл на месте или создаётся. false - папку назначения уже убрали.
fs::Node* ensureFile(const char* dstPath, bool& external) {
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(dstPath, nullptr);
    if (!d) {
        char dir[PATH_CAP]; scopyN(dir, dstPath, PATH_CAP);
        const char* base = splitLast(dir);
        fs::Node* parent = fs::lookup(dir[0] ? dir : "/", nullptr);
        if (!parent) return nullptr;
        d = fs::createFile(parent, base);
    }
    if (d) external = (d->flags & fs::NF_EXTERNAL) != 0;
    return d && !d->isDir ? d : nullptr;
}

int copyBig(Job& j, const char* srcPath, const char* dstPath, u64 size, char* buf) {
    fs::BigWrite b;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* d = fs::lookup(dstPath, nullptr);
        if (!d || !fs::bigBegin(d, size, b)) return -1;      // том не умеет - целиком
    }
    for (u64 off = 0; off < size; off += SEGMENT) {
        u64 n = size - off < SEGMENT ? size - off : SEGMENT;
        if (j.cancel) { fs::bigAbort(b); return J_CANCEL; }
        if (!readInto(srcPath, off, buf, n)) { fs::bigAbort(b); return J_GONE; }
        if (!fs::bigPart(b, off, buf, n)) { fs::bigAbort(b); return J_FAIL; }
        j.done = j.done + n;
    }
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(dstPath, nullptr);
    if (!d) { fs::bigAbort(b); return J_GONE; }
    return fs::bigCommit(d, b) ? J_OK : J_FAIL;
}

int copyWhole(Job& j, const char* srcPath, const char* dstPath, u64 size, bool external) {
    char* all = static_cast<char*>(heap::kmalloc(size));
    if (!all) return J_FAIL;
    for (u64 off = 0; off < size; off += SEGMENT) {
        u64 n = size - off < SEGMENT ? size - off : SEGMENT;
        if (j.cancel) { heap::kfree(all); return J_CANCEL; }
        if (!readInto(srcPath, off, all + off, n)) { heap::kfree(all); return J_GONE; }
        j.done = j.done + n;
    }
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(dstPath, nullptr);
    if (!d) { heap::kfree(all); return J_GONE; }
    if (!external && !d->data) {
        // Буфер целиком становится содержимым файла в памяти, без второй копии.
        d->data = all; d->size = d->cap = size;
        fs::touch(d);
        return J_OK;
    }
    bool ok = fs::write(d, all, size, false);
    heap::kfree(all);
    return ok ? J_OK : J_SPACE;
}

int copyFile(Job& j, const char* srcPath, const char* dstPath, u64 size, char* buf) {
    bool external = false;
    if (!ensureFile(dstPath, external)) return J_GONE;
    if (!size) return J_OK;
    if (external && size >= BIG_FROM && buf) {
        int r = copyBig(j, srcPath, dstPath, size, buf);
        if (r >= 0) return r;
    }
    return copyWhole(j, srcPath, dstPath, size, external);
}

int runJob(Job& j) {
    char* buf = static_cast<char*>(heap::kmalloc(SEGMENT));
    char sp[PATH_CAP], dp[PATH_CAP];
    int result = J_OK;
    for (int i = 0; i < j.n && result == J_OK; ++i) {
        if (j.cancel) { result = J_CANCEL; break; }
        j.cur = i;
        join(sp, j.src, j.rel(i));
        join(dp, j.dst, j.rel(i));
        if (j.items[i].dir) {
            if (i == 0) continue;
            MutexGuard g(fs::treeLock());
            if (fs::lookup(dp, nullptr)) continue;
            char dir[PATH_CAP]; scopyN(dir, dp, PATH_CAP);
            const char* base = splitLast(dir);
            fs::Node* parent = fs::lookup(dir[0] ? dir : "/", nullptr);
            if (!parent) result = J_GONE;
            else if (!fs::mkdir(parent, base)) result = J_SPACE;
            continue;
        }
        result = copyFile(j, sp, dp, j.items[i].size, buf);
    }
    if (buf) heap::kfree(buf);
    if (result != J_OK) {
        MutexGuard g(fs::treeLock());
        if (fs::Node* r = fs::lookup(j.dst, nullptr)) fs::remove(r);
    }
    return result;
}

[[noreturn]] void worker() {
    for (;;) {
        Job* j = nullptr;
        {
            MutexGuard g(g_jobsLock);
            for (int i = 0; i < g_njobs && !j; ++i) if (g_jobs[i]->state == J_WAIT) j = g_jobs[i];
        }
        if (!j) { sched::nap(30); continue; }
        j->state = J_RUN;
        int r = runJob(*j);
        if (r != J_OK) klog::f("копирование: %s -> %s не вышло (%d)\n", j->src, j->dst, r);
        j->state = r;
    }
}

bool enqueue(Job* j) {
    if (g_worker < 0) {
        g_worker = sched::create(worker, 64 * 1024);
        if (g_worker < 0) return false;
        sched::setName(g_worker, "Копирование");
    }
    MutexGuard g(g_jobsLock);
    if (g_njobs >= MAX_JOBS) return false;
    g_jobs[g_njobs++] = j;
    return true;
}

void dequeue(Job* j) {
    MutexGuard g(g_jobsLock);
    for (int i = 0; i < g_njobs; ++i)
        if (g_jobs[i] == j) { g_jobs[i] = g_jobs[--g_njobs]; break; }
}

// --- после копии: замена, перенос ---

bool sameDisk(fs::Node* a, fs::Node* b) { return mount::find(a) == mount::find(b); }

// Заменённое уходит в Корзину, если она на том же диске (это просто переименование).
void retire(fs::Node* old) {
    fs::Node* t = trashDir();
    if (t && sameDisk(old, t)) moveToTrash(old);
    else fs::remove(old);
}

// Копия лежит под временным именем: старое убрать, копию назвать как надо.
void finishReplace(fs::Node* made, const char* name) {
    if (!made || !name[0] || !made->parent) return;
    fs::Node* old = fs::find(made->parent, name);
    if (old && old != made) { fs::keepVersion(old); retire(old); }
    fs::rename(made, name);
}

void finishJob(Job& j) {
    fs::Node* made = fs::lookup(j.dst, nullptr);
    if (j.quiet) {
        if (j.moveSource) if (fs::Node* s = fs::lookup(j.src, nullptr)) fs::remove(s);
        return;
    }
    UndoGroup g(j.replaceName[0] ? "Замена" : j.moveSource ? "Перенос" : "Копирование");
    if (j.replaceName[0]) finishReplace(made, j.replaceName);
    if (j.moveSource) if (fs::Node* s = fs::lookup(j.src, nullptr)) fs::remove(s);
    undoMoved("Копирование", j.moveSource ? j.src : "", made);
}

// --- окошко хода ---

class CopyWindow : public Window {
public:
    Job* job;
    char rootName[64] = "";
    char dirPath[PATH_CAP] = "";
    Rect cancelR;
    bool closing = false;

    explicit CopyWindow(Job* j) : Window("", 400, 128, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR), job(j) {
        Rect a = wm::primaryArea();
        frame = Rect(a.right() - 416, a.bottom() - 144, 400, 128);
        setTimer(POLL_MS);
    }

    void onTimer() override {
        if (closing) return;
        invalidate();
        int st = job->state;
        if (st == J_WAIT || st == J_RUN) return;
        closing = true;
        dequeue(job);
        if (st == J_OK) {
            finishJob(*job);
            static char path[PATH_CAP];
            scopyN(path, dirPath, PATH_CAP);
            notifyAction(job->moveSource ? "Перенесено" : "Скопировано", rootName, "copy", N_OK, "Открыть папку", []() { launch("files", path); });
        } else if (st == J_CANCEL) {
            notify("Копирование", "Отменено, недоделанная копия убрана.", "copy", N_INFO);
        } else if (st == J_GONE) {
            notify("Копирование остановлено", "Пока оно шло, файл или папку удалили или переименовали.", "copy", N_WARN);
        } else if (st == J_SPACE) {
            notify("Копирование", "Не хватило места на диске.", "shield-alert", N_WARN);
        } else {
            notify("Копирование", "Не получилось: диск не принял запись или файл не читается.", "shield-alert", N_WARN);
        }
        if (job->after) job->after();
        delete job;
        job = nullptr;
        destroy();
    }

    void paint(Painter& p) override {
        if (!job) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect r(0, 0, frame.w, frame.h);
        p.fillRound(r, (float)RADIUS_L, t.card);
        p.strokeRound(r, (float)RADIUS_L, 2, t.ink);
        p.icon("copy", 20, 18, 16, t.text);
        const char* head = job->state == J_WAIT ? "Ждёт очереди" : job->cancel ? "Отменяю" : job->moveSource ? "Перенос" : "Копирование";
        p.textIn(Rect(48, 10, frame.w - 160, 30), head, F.bold, t.text, AL_LEFT | AL_VCENTER);
        int c = job->cur;
        const char* now = c > 0 && c < job->n ? job->rel(c) : rootName;
        p.textIn(Rect(18, 42, frame.w - 36, 20), now, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Rect bar(18, 70, frame.w - 36, 12);
        p.fillRound(bar, 6, t.window);
        u64 done = job->done, total = job->total;
        int pct = total ? (int)(done * 100 / total) : 0;
        if (pct > 100) pct = 100;
        if (pct > 0) p.fillRound(Rect(bar.x, bar.y, imax(12, bar.w * pct / 100), bar.h), 6, t.accent);
        p.strokeRound(bar, 6, 1.5f, t.ink);
        char a[24], b[24], line[64];
        sizeText(done, a); sizeText(total, b);
        scopyN(line, a, sizeof(line));
        int l = (int)strlen(line); scopyN(line + l, " из ", (int)sizeof(line) - l);
        l = (int)strlen(line); scopyN(line + l, b, (int)sizeof(line) - l);
        p.textIn(Rect(18, 90, 220, 26), line, F.small, t.text, AL_LEFT | AL_VCENTER);
        cancelR = Rect(frame.w - 112, 88, 94, 30);
        p.fillRound(cancelR, RADIUS_S, t.window);
        p.strokeRound(cancelR, RADIUS_S, 2, t.ink);
        p.textIn(cancelR, "Отмена", F.small, t.text, AL_CENTER | AL_VCENTER);
    }

    void onMouse(const MouseEvent& e) override {
        if (job && e.type == MOUSE_DOWN && e.button == BTN_LEFT && cancelR.contains(e.x, e.y)) { job->cancel = true; invalidate(); }
    }
};

// Начать копию src в dstDir под именем name. Возвращает корень копии (создан сразу).
fs::Node* startCopy(fs::Node* src, fs::Node* dstDir, const char* name, bool moveSource, const char* replaceName,
                    Fn<void()> after) {
    u64 size = src->isDir ? fs::subtreeBytes(src) : fs::sizeOf(src);
    if (size < ASYNC_FROM) {
        char from[PATH_CAP] = "";
        if (moveSource) fs::pathOf(src, from, sizeof from);
        fs::Node* got = fs::copy(src, dstDir, name);
        if (!got) return nullptr;
        UndoGroup g(replaceName && replaceName[0] ? "Замена" : moveSource ? "Перенос" : "Копирование");
        if (replaceName && replaceName[0]) { finishReplace(got, replaceName); got = fs::find(dstDir, replaceName); }
        if (moveSource) fs::remove(src);
        undoMoved("Копирование", from, got);
        if (after) after();
        return got;
    }
    Job* j = new Job();
    if (!j) return nullptr;
    fs::pathOf(src, j->src, sizeof(j->src));
    if (!plan(*j, src)) { delete j; notify("Копирование", "Слишком много файлов сразу, скопируйте папку частями.", "copy", N_WARN); return nullptr; }
    fs::Node* root = src->isDir ? fs::mkdir(dstDir, name) : fs::createFile(dstDir, name);
    if (!root) { delete j; return nullptr; }
    fs::pathOf(root, j->dst, sizeof(j->dst));
    j->moveSource = moveSource;
    j->quiet = undoMuted();
    if (replaceName) scopyN(j->replaceName, replaceName, sizeof(j->replaceName));
    j->after = after;
    CopyWindow* w = new CopyWindow(j);
    scopyN(w->rootName, replaceName && replaceName[0] ? replaceName : name, sizeof(w->rootName));
    fs::pathOf(dstDir, w->dirPath, sizeof(w->dirPath));
    if (!enqueue(j)) { delete w; fs::remove(root); delete j; return fs::copy(src, dstDir, name); }
    wm::add(w, false);
    return root;
}

// --- вопрос о замене ---

int dayOf(u32 stamp) { return (int)(stamp / 86400); }

void appendStr(char* out, int cap, int& k, const char* s) { while (*s && k < cap - 1) out[k++] = *s++; out[k] = 0; }
void appendNum(char* out, int cap, int& k, u64 v) {
    char d[24]; int q = 0;
    do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v && q < 23);
    while (q && k < cap - 1) out[k++] = d[--q];
    out[k] = 0;
}

void describe(fs::Node* n, char* out, int cap, int& k) {
    char s[32];
    if (n->isDir) {
        appendStr(out, cap, k, "папка, файлов ");
        appendNum(out, cap, k, (u64)fs::childCount(n));
        appendStr(out, cap, k, ", ");
        sizeText(fs::subtreeBytes(n), s);
    } else {
        sizeText(fs::sizeOf(n), s);
    }
    appendStr(out, cap, k, s);
    appendStr(out, cap, k, ", изменён ");
    dateText(n->mtime, s);
    appendStr(out, cap, k, s);
}

void sameNameAsk(Window* owner, fs::Node* f, fs::Node* dest, fs::Node* have, bool move, Fn<void()> after);
}

void compareText(fs::Node* have, fs::Node* incoming, char* out, int cap) {
    int k = 0;
    out[0] = 0;
    appendStr(out, cap, k, "Здесь сейчас: ");
    describe(have, out, cap, k);
    appendStr(out, cap, k, "\nВставляется: ");
    describe(incoming, out, cap, k);
    appendStr(out, cap, k, "\n\n");
    u64 a = have->isDir ? fs::subtreeBytes(have) : fs::sizeOf(have);
    u64 b = incoming->isDir ? fs::subtreeBytes(incoming) : fs::sizeOf(incoming);
    int days = dayOf(incoming->mtime) - dayOf(have->mtime);
    char s[32];
    if (a == b && incoming->mtime == have->mtime) appendStr(out, cap, k, "Размер и дата совпадают: скорее всего, это тот же файл.");
    else {
        if (incoming->mtime > have->mtime) appendStr(out, cap, k, "Вставляемый новее");
        else if (incoming->mtime < have->mtime) appendStr(out, cap, k, "Вставляемый старше");
        else appendStr(out, cap, k, "Дата та же");
        if (days > 0 || days < 0) {
            appendStr(out, cap, k, " на ");
            appendNum(out, cap, k, (u64)(days > 0 ? days : -days));
            appendStr(out, cap, k, " дн.");
        }
        if (a == b) appendStr(out, cap, k, ", размер тот же.");
        else {
            sizeText(a > b ? a - b : b - a, s);
            appendStr(out, cap, k, a < b ? ", больше на " : ", меньше на ");
            appendStr(out, cap, k, s);
            appendStr(out, cap, k, ".");
        }
    }
}

namespace {
void sameNameAsk(Window* owner, fs::Node* f, fs::Node* dest, fs::Node* have, bool move, Fn<void()> after) {
    char text[1000];
    int k = 0;
    appendStr(text, sizeof text, k, have->isDir ? "В этой папке уже есть папка " : "В этой папке уже есть файл ");
    appendStr(text, sizeof text, k, have->name);
    appendStr(text, sizeof text, k, ".\n\n");
    compareText(have, f, text + k, (int)sizeof text - k);
    if (have->isDir) {
        k = (int)strlen(text);
        appendStr(text, sizeof text, k, "\n\nЗаменить - старая папка целиком уйдёт в Корзину.");
    }
    char srcPath[PATH_CAP], dstPath[PATH_CAP];
    fs::pathOf(f, srcPath, sizeof srcPath);
    fs::pathOf(dest, dstPath, sizeof dstPath);
    // Ответ придёт позже: узлы ищу заново по путям, их могли успеть удалить.
    struct Ask { char src[PATH_CAP], dst[PATH_CAP]; bool move; Fn<void()> after; };
    Ask* a = new Ask();
    scopyN(a->src, srcPath, PATH_CAP);
    scopyN(a->dst, dstPath, PATH_CAP);
    a->move = move;
    a->after = after;
    messageBox(owner, "Такое имя уже есть", text, "Заменить|Оставить оба|Отмена", DLG_QUESTION, [a](int r) {
        fs::Node* src = fs::lookup(a->src, nullptr);
        fs::Node* dir = fs::lookup(a->dst, nullptr);
        if (r < 2 && src && dir) {
            char nm[256];
            fs::uniqueName(dir, src->name, nullptr, nm, sizeof nm);
            bool cheapMove = a->move && sameDisk(src, dir) && fs::canChange(src, fs::UID_USER);
            UndoGroup g(r == 0 ? "Замена" : "Перенос");
            if (r == 0) {
                char keep[256]; scopyN(keep, src->name, sizeof keep);
                if (cheapMove) {
                    fs::Node* old = fs::find(dir, keep);
                    if (old && old != src) retire(old);
                    if (fs::move(src, dir)) undoMoved("Перенос", a->src, src);
                    if (a->after) a->after();
                } else {
                    startCopy(src, dir, nm, a->move, keep, a->after);
                }
            } else if (cheapMove) {
                if (relocate(src, dir, nm)) undoMoved("Перенос", a->src, src);
                if (a->after) a->after();
            } else {
                startCopy(src, dir, nm, a->move, nullptr, a->after);
            }
        }
        delete a;
    });
}
}

fs::Node* transfer(Window* owner, fs::Node* f, fs::Node* dest, bool move, Fn<void()> after) {
    if (!f || !dest || !dest->isDir || f == dest) return nullptr;
    if (f->isDir && fs::isAncestor(f, dest)) {
        messageBox(owner, "Нельзя", "Папку нельзя положить внутрь неё самой.", "ОК", DLG_WARN, nullptr);
        return nullptr;
    }
    if (move && f->parent == dest) return nullptr;
    if (move && !fs::canChange(f, fs::UID_USER)) move = false;
    fs::Node* have = fs::find(dest, f->name);
    if (have && have != f) { sameNameAsk(owner, f, dest, have, move, after); return nullptr; }
    if (have == f) {
        // Копия в ту же папку: просто "имя (2)", спрашивать нечего.
        char nm[256];
        fs::uniqueName(dest, f->name, nullptr, nm, sizeof nm);
        return startCopy(f, dest, nm, false, nullptr, after);
    }
    if (move && sameDisk(f, dest)) {
        char from[PATH_CAP];
        fs::pathOf(f, from, sizeof from);
        bool ok = fs::move(f, dest);
        if (ok) undoMoved("Перенос", from, f);
        if (after) after();
        return ok ? f : nullptr;
    }
    return startCopy(f, dest, f->name, move, nullptr, after);
}

void renameAsk(Window* owner, fs::Node* f, const char* name, Fn<void(fs::Node*)> after) {
    if (!f || !f->parent || !name) return;
    if (!fs::validName(name)) {
        messageBox(owner, "Нельзя", "Имя не должно быть пустым или содержать \"/\".", "ОК", DLG_WARN, nullptr);
        return;
    }
    fs::Node* have = fs::find(f->parent, name);
    if (!have || have == f) {
        char was[PATH_CAP];
        fs::pathOf(f, was, sizeof was);
        if (fs::rename(f, name)) { undoMoved("Переименование", was, f); if (after) after(f); }
        else messageBox(owner, "Не получилось", "Это имя здесь нельзя: диск только для чтения или нет прав.", "ОК", DLG_WARN, nullptr);
        return;
    }
    char text[1000];
    int k = 0;
    appendStr(text, sizeof text, k, "Имя ");
    appendStr(text, sizeof text, k, name);
    appendStr(text, sizeof text, k, " уже занято.\n\n");
    compareText(have, f, text + k, (int)sizeof text - k);
    k = (int)strlen(text);
    char spare[256];
    fs::uniqueName(f->parent, name, nullptr, spare, sizeof spare);
    appendStr(text, sizeof text, k, "\n\nСвободное имя: ");
    appendStr(text, sizeof text, k, spare);
    char path[PATH_CAP];
    fs::pathOf(f, path, sizeof path);
    struct Ask { char path[PATH_CAP], name[256], free[256]; Fn<void(fs::Node*)> after; };
    Ask* a = new Ask();
    scopyN(a->path, path, PATH_CAP);
    scopyN(a->name, name, sizeof a->name);
    scopyN(a->free, spare, sizeof a->free);
    a->after = after;
    messageBox(owner, "Такое имя уже есть", text, "Заменить тот|Взять свободное|Отмена", DLG_QUESTION, [a](int r) {
        fs::Node* n = fs::lookup(a->path, nullptr);
        if (n && n->parent && r < 2) {
            UndoGroup g("Переименование");
            if (r == 0) { fs::Node* old = fs::find(n->parent, a->name); if (old && old != n) retire(old); }
            bool ok = fs::rename(n, r == 0 ? a->name : a->free);
            if (ok) undoMoved("Переименование", a->path, n);
            if (ok && a->after) a->after(n);
        }
        delete a;
    });
}

fs::Node* copyWithProgress(fs::Node* src, fs::Node* dstDir, const char* name) {
    if (!src || !dstDir || !name) return nullptr;
    return startCopy(src, dstDir, name, false, nullptr, nullptr);
}
}
