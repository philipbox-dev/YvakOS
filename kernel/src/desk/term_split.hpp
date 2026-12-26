// ЫвакОС - раскладка панелей Терминала: дерево разделений, до четырёх панелей
// во вкладке, как в Konsole и Terminator. Модель без окон и шелла, её гоняет
// тест (tests/test_term_split.cpp).
#pragma once

namespace yvak::desk {

struct SplitRect { int x = 0, y = 0, w = 0, h = 0; };

class SplitTree {
public:
    static constexpr int MAX_PANES = 4;
    static constexpr int MAX_NODES = 2 * MAX_PANES - 1;

    // Лист держит панель, разделение - две половины. vert: половины слева и
    // справа (черта вертикальная), иначе сверху и снизу.
    struct Node { bool used = false, leaf = true, vert = false; int a = -1, b = -1, pane = -1, parent = -1; };

    Node node[MAX_NODES];
    bool paneUsed[MAX_PANES] = {};
    int root = 0;

    SplitTree() { reset(); }

    void reset() {
        for (Node& n : node) n = Node();
        for (bool& u : paneUsed) u = false;
        node[0].used = true; node[0].pane = 0;
        paneUsed[0] = true;
        root = 0;
    }

    int count() const { int n = 0; for (bool u : paneUsed) n += u; return n; }
    bool has(int pane) const { return pane >= 0 && pane < MAX_PANES && paneUsed[pane]; }

    // Разделить панель пополам. Новая панель встаёт справа или снизу.
    // Номер новой панели или -1, если места нет.
    int split(int pane, bool vert) {
        int leaf = leafOf(pane);
        int np = freePane(), na = freeNode(-1), nb = freeNode(na);
        if (leaf < 0 || np < 0 || na < 0 || nb < 0) return -1;
        node[na] = Node(); node[na].used = true; node[na].pane = pane; node[na].parent = leaf;
        node[nb] = Node(); node[nb].used = true; node[nb].pane = np; node[nb].parent = leaf;
        Node& s = node[leaf];
        s.leaf = false; s.vert = vert; s.a = na; s.b = nb; s.pane = -1;
        paneUsed[np] = true;
        return np;
    }

    // Закрыть панель: её место занимает соседка. Возвращает панель соседки, куда
    // перейти фокусу, или -1 (последнюю панель не закрывает).
    int close(int pane) {
        int leaf = leafOf(pane);
        if (leaf < 0 || node[leaf].parent < 0) return -1;
        int par = node[leaf].parent;
        int sib = node[par].a == leaf ? node[par].b : node[par].a;
        int keepParent = node[par].parent;
        node[par] = node[sib];
        node[par].parent = keepParent;
        if (!node[par].leaf) { node[node[par].a].parent = par; node[node[par].b].parent = par; }
        node[leaf] = Node();
        node[sib] = Node();
        paneUsed[pane] = false;
        int n = par;
        while (!node[n].leaf) n = node[n].a;
        return node[n].pane;
    }

    // Прямоугольник каждой панели в out[pane]; между половинами зазор gap.
    void layout(SplitRect r, int gap, SplitRect* out) const { place(root, r, gap, out); }

    // Соседняя панель в сторону (dx, dy) от центра текущей: для Alt+стрелок.
    int neighbour(int pane, int dx, int dy, const SplitRect* rects) const {
        const SplitRect& c = rects[pane];
        int cx = c.x + c.w / 2, cy = c.y + c.h / 2, best = -1;
        long bestD = 0;
        for (int i = 0; i < MAX_PANES; ++i) {
            if (!paneUsed[i] || i == pane) continue;
            const SplitRect& o = rects[i];
            int ox = o.x + o.w / 2, oy = o.y + o.h / 2;
            int ddx = ox - cx, ddy = oy - cy;
            if ((dx > 0 && o.x < c.x + c.w) || (dx < 0 && o.x + o.w > c.x)) continue;
            if ((dy > 0 && o.y < c.y + c.h) || (dy < 0 && o.y + o.h > c.y)) continue;
            long d = (long)ddx * ddx + (long)ddy * ddy;
            if (best < 0 || d < bestD) { best = i; bestD = d; }
        }
        return best;
    }

private:
    int leafOf(int pane) const {
        for (int i = 0; i < MAX_NODES; ++i) if (node[i].used && node[i].leaf && node[i].pane == pane) return i;
        return -1;
    }
    int freePane() const { for (int i = 0; i < MAX_PANES; ++i) if (!paneUsed[i]) return i; return -1; }
    int freeNode(int skip) const { for (int i = 0; i < MAX_NODES; ++i) if (!node[i].used && i != skip) return i; return -1; }

    void place(int n, SplitRect r, int gap, SplitRect* out) const {
        const Node& nd = node[n];
        if (nd.leaf) { out[nd.pane] = r; return; }
        SplitRect a = r, b = r;
        if (nd.vert) {
            a.w = (r.w - gap) / 2;
            b.x = r.x + a.w + gap; b.w = r.w - a.w - gap;
        } else {
            a.h = (r.h - gap) / 2;
            b.y = r.y + a.h + gap; b.h = r.h - a.h - gap;
        }
        place(nd.a, a, gap, out);
        place(nd.b, b, gap, out);
    }
};

}
