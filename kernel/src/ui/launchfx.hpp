// ЫвакОС - отклик запуска: иконка программы прыгает мячиком у курсора, пока не открылось
// её окно (как в KDE), и мигание курсора в строке ввода. Только счёт, без рисования,
// проверяется tests/test_launchfx.cpp.
#pragma once
#include "core.hpp"

namespace yvak::ui::launchfx {
constexpr u32 BOUNCE_MS = 640;      // один прыжок
constexpr int BOUNCE_H = 12;        // высота прыжка в точках
constexpr u32 TIMEOUT_MS = 30000;   // дольше не ждём: окно так и не открылось
constexpr u32 BLINK_MS = 530;       // полупериод мигания курсора, как у большинства систем
constexpr int MAX_PENDING = 8;

// Подъём над землёй в точках: парабола, как у мяча, у земли быстрее всего.
inline int bounce(u64 elapsedMs) {
    u64 t = elapsedMs % BOUNCE_MS;
    return (int)(4 * (u64)BOUNCE_H * t * (BOUNCE_MS - t) / ((u64)BOUNCE_MS * BOUNCE_MS));
}

// Курсор виден первые BLINK_MS после правки или нажатия, потом мигает.
inline bool caretVisible(u64 sinceInputMs) { return (sinceInputMs / BLINK_MS) % 2 == 0; }

// Запуски, чьё окно ещё не открылось. app - номер приложения стола или -1, icon - иконка окна.
struct Pending { u32 tag; int app; u64 start; char icon[32]; };

struct Table {
    Pending p[MAX_PENDING] = {};
    int n = 0;
    u32 next = 1;

    // Новая метка; самый старый запуск вытесняется, если места нет.
    u32 add(int app, const char* icon, u64 now) {
        if (n == MAX_PENDING) remove(0);
        u32 tag = next++;
        if (!next) next = 1;
        Pending& e = p[n++];
        e.tag = tag; e.app = app; e.start = now;
        int i = 0;
        for (; icon && icon[i] && i < (int)sizeof(e.icon) - 1; ++i) e.icon[i] = icon[i];
        e.icon[i] = 0;
        return tag;
    }
    int find(u32 tag) const {
        for (int i = 0; i < n; ++i) if (tag && p[i].tag == tag) return i;
        return -1;
    }
    void remove(int i) {
        for (int k = i; k + 1 < n; ++k) p[k] = p[k + 1];
        --n;
    }
    // Окно с этой меткой открылось: отдать запись и забыть запуск. false - метки нет.
    bool take(u32 tag, Pending& out) {
        int i = find(tag);
        if (i < 0) return false;
        out = p[i];
        remove(i);
        return true;
    }
    // Забыть запуски, у которых вышло время или не осталось живых процессов.
    template <class Alive>
    void prune(u64 now, Alive alive) {
        for (int i = n - 1; i >= 0; --i)
            if (now - p[i].start >= TIMEOUT_MS || !alive(p[i].tag)) remove(i);
    }
};
}  // namespace yvak::ui::launchfx
