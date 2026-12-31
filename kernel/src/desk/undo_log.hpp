// ЫвакОС - что умеет вернуть Ctrl+Z в Файлах. Любое действие здесь это список переездов
// "было тут - стало тут"; у созданного и скопированного "было" пустое, и отмена уносит его
// в Корзину. Сама работа с файлами снаружи (fileundo.cpp), поэтому порядок шагов,
// повтор и отказы проверяет тест на хосте (tests/test_undo.cpp).
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::desk {
class UndoLog {
public:
    static constexpr int DEPTH = 40;          // действий, которые можно вернуть
    struct Step { char* from = nullptr; char* to = nullptr; Step* next = nullptr; };
    struct Op { const char* what = nullptr; Step* steps = nullptr; int n = 0; u32 id = 0; };
    // Чем двигать. trash уносит path в Корзину и пишет в out, где он теперь.
    struct Files {
        bool (*move)(const char* from, const char* to);
        bool (*trash)(const char* path, char* out, int cap);
    };
    struct Result { const char* what = nullptr; int done = 0, failed = 0; };

    UndoLog(void* (*alloc)(u64), void (*release)(void*)) : alloc_(alloc), release_(release) {}

    // Пачка: всё между begin и end отменяется одним нажатием. Вложенные входят во внешнюю.
    void begin(const char* what) { if (depth_++ == 0) { open_ = Op{}; open_.what = what; } }
    u32 end() {
        if (depth_ == 0 || --depth_ > 0) return 0;
        if (!open_.n) return 0;
        open_.id = ++lastId_;
        push(undo_, nu_, open_);
        clear(redo_, nr_);
        open_ = Op{};
        return lastId_;
    }
    void add(const char* what, const char* from, const char* to) {
        begin(what);
        Step* s = make(from, to);
        if (s) { s->next = open_.steps; open_.steps = s; ++open_.n; }   // последний шаг первым
        end();
    }

    const char* undoName() const { return nu_ ? undo_[nu_ - 1].what : nullptr; }
    const char* redoName() const { return nr_ ? redo_[nr_ - 1].what : nullptr; }
    u32 lastId() const { return nu_ ? undo_[nu_ - 1].id : 0; }

    Result undo(const Files& f) { return step(f, undo_, nu_, redo_, nr_, true); }
    Result redo(const Files& f) { return step(f, redo_, nr_, undo_, nu_, false); }
    void reset() { clear(undo_, nu_); clear(redo_, nr_); }

private:
    static constexpr int PATH_CAP = 1024;
    void* (*alloc_)(u64);
    void (*release_)(void*);
    Op undo_[DEPTH], redo_[DEPTH], open_;
    int nu_ = 0, nr_ = 0, depth_ = 0;
    u32 lastId_ = 0;

    char* dup(const char* s) {
        u64 n = strlen(s) + 1;
        char* d = (char*)alloc_(n);
        if (d) memcpy(d, s, n);
        return d;
    }
    Step* make(const char* from, const char* to) {
        Step* s = (Step*)alloc_(sizeof(Step));
        if (!s) return nullptr;
        s->from = dup(from); s->to = dup(to); s->next = nullptr;
        if (s->from && s->to) return s;
        drop(s);
        return nullptr;
    }
    void drop(Step* s) { if (s->from) release_(s->from); if (s->to) release_(s->to); release_(s); }
    void drop(Op& o) { while (o.steps) { Step* s = o.steps; o.steps = s->next; drop(s); } o = Op{}; }
    void clear(Op* list, int& n) { while (n) drop(list[--n]); }
    void push(Op* list, int& n, const Op& o) {
        if (n == DEPTH) { drop(list[0]); for (int i = 1; i < n; ++i) list[i - 1] = list[i]; --n; }
        list[n++] = o;
    }

    // Шаги идут в обратном порядке, и новый список получается развёрнутым сам: для повтора
    // это как раз прямой порядок. Что не вышло, в повтор не попадает.
    Result step(const Files& f, Op* src, int& ns, Op* dst, int& nd, bool back) {
        Result r;
        if (!ns) return r;
        Op o = src[--ns];
        src[ns] = Op{};
        r.what = o.what;
        Op made; made.what = o.what; made.id = o.id;
        while (o.steps) {
            Step* s = o.steps;
            o.steps = s->next;
            bool ok;
            if (back && !s->from[0]) {
                char where[PATH_CAP];
                ok = f.trash(s->to, where, sizeof(where));
                char* d = ok ? dup(where) : nullptr;
                if (d) { release_(s->from); s->from = d; } else if (ok) { drop(s); ++r.done; continue; }
            } else ok = back ? f.move(s->to, s->from) : f.move(s->from, s->to);
            if (!ok) { ++r.failed; drop(s); continue; }
            ++r.done;
            s->next = made.steps; made.steps = s; ++made.n;
        }
        if (made.n) push(dst, nd, made);
        return r;
    }
};
}
