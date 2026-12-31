// ЫвакОС - Ыграни: фигуры, текстуры, модели .obj, столкновения. Подключается из yv3d.h.
#ifndef YV3DMESH_H
#define YV3DMESH_H

// ---- сборка сетки ----
// Чертёж: место под вершины и матрица, которая действует на всё, что добавляют дальше.
// Из простых фигур складывается сложная вещь, а рисуется она потом одним вызовом.
typedef struct { y3mesh* mesh; int capv, capi; y3m m; } y3build;

static y3build y3_new(int verts, int tris) {
    y3build b;
    b.mesh = (y3mesh*)y3_alloc(sizeof(y3mesh));
    b.mesh->v = (y3vert*)y3_alloc((u64)verts * sizeof(y3vert));
    b.mesh->i = (u32*)y3_alloc((u64)tris * 12);
    b.mesh->nv = b.mesh->ni = 0;
    b.capv = verts; b.capi = tris * 3;
    b.m = y3_move(0, 0, 0);
    return b;
}
static u32 y3_vert(y3build* b, y3v p, y3v n, float u, float v) {
    if (b->mesh->nv >= b->capv) return 0;
    y3vert* d = &b->mesh->v[b->mesh->nv];
    y3v z = y3_point(&b->m, y3_v(0, 0, 0));
    d->p = y3_point(&b->m, p); d->n = y3_norm(y3_sub(y3_point(&b->m, n), z)); d->u = u; d->v = v;
    return (u32)b->mesh->nv++;
}
static void y3_tri(y3build* b, u32 i, u32 j, u32 k) {
    if (b->mesh->ni + 3 > b->capi) return;
    u32* p = &b->mesh->i[b->mesh->ni];
    p[0] = i; p[1] = j; p[2] = k;
    b->mesh->ni += 3;
}
// Закончить: посчитать шар вокруг сетки, по нему отсекается невидимое.
static const y3mesh* y3_done(y3build* b) {
    y3mesh* m = b->mesh;
    y3v lo = y3_v(1e9f, 1e9f, 1e9f), hi = y3_v(-1e9f, -1e9f, -1e9f);
    for (int i = 0; i < m->nv; ++i) {
        y3v p = m->v[i].p;
        lo = y3_v(y3_min(lo.x, p.x), y3_min(lo.y, p.y), y3_min(lo.z, p.z));
        hi = y3_v(y3_max(hi.x, p.x), y3_max(hi.y, p.y), y3_max(hi.z, p.z));
    }
    m->c = y3_mul(y3_add(lo, hi), .5f); m->half = y3_mul(y3_sub(hi, lo), .5f);
    float r = 0;
    for (int i = 0; i < m->nv; ++i) r = y3_max(r, y3_len(y3_sub(m->v[i].p, m->c)));
    m->r = r;
    return m;
}

// Закончить и освободить черновик для следующей сетки. Когда сеток много, а размер заранее
// неизвестен, один большой черновик на всех дешевле, чем запас в каждой. Пустая даёт 0.
static const y3mesh* y3_keep(y3build* b) {
    y3mesh* m = b->mesh;
    const y3mesh* r = 0;
    if (m->ni) {
        y3build c = y3_new(m->nv, m->ni / 3);
        for (int i = 0; i < m->nv; ++i) c.mesh->v[i] = m->v[i];
        for (int i = 0; i < m->ni; ++i) c.mesh->i[i] = m->i[i];
        c.mesh->nv = m->nv; c.mesh->ni = m->ni;
        r = y3_done(&c);
    }
    m->nv = m->ni = 0;
    return r;
}

// ---- фигуры ----
// Четырёхугольник: углы по часовой стрелке, если смотреть на лицо. su, sv - сколько раз
// ложится текстура вдоль a-b и a-d.
static void y3_quad(y3build* b, y3v p0, y3v p1, y3v p2, y3v p3, float su, float sv) {
    y3v n = y3_norm(y3_cross(y3_sub(p1, p0), y3_sub(p2, p0)));
    u32 i = y3_vert(b, p0, n, 0, 0), j = y3_vert(b, p1, n, su, 0), k = y3_vert(b, p2, n, su, sv), l = y3_vert(b, p3, n, 0, sv);
    y3_tri(b, i, j, k); y3_tri(b, i, k, l);
}
// Ящик с размерами x, y, z вокруг нуля. uv - повторов текстуры на метр.
static void y3_add_box(y3build* b, float x, float y, float z, float uv) {
    float a = x / 2, h = y / 2, c = z / 2;
    // Первый угол слева сверху: ряды кирпичей и доски лежат на стенах ровно.
    y3_quad(b, y3_v(-a, h, -c), y3_v(a, h, -c), y3_v(a, -h, -c), y3_v(-a, -h, -c), x * uv, y * uv);
    y3_quad(b, y3_v(a, h, c), y3_v(-a, h, c), y3_v(-a, -h, c), y3_v(a, -h, c), x * uv, y * uv);
    y3_quad(b, y3_v(-a, h, c), y3_v(-a, h, -c), y3_v(-a, -h, -c), y3_v(-a, -h, c), z * uv, y * uv);
    y3_quad(b, y3_v(a, h, -c), y3_v(a, h, c), y3_v(a, -h, c), y3_v(a, -h, -c), z * uv, y * uv);
    y3_quad(b, y3_v(-a, h, c), y3_v(a, h, c), y3_v(a, h, -c), y3_v(-a, h, -c), x * uv, z * uv);
    y3_quad(b, y3_v(-a, -h, -c), y3_v(a, -h, -c), y3_v(a, -h, c), y3_v(-a, -h, c), x * uv, z * uv);
}
// Цилиндр или конус вдоль y: радиус снизу и сверху, высота от нуля вверх.
static void y3_add_cyl(y3build* b, float r0, float r1, float h, int seg, int caps) {
    float slope = (r0 - r1) / h;
    u32 first = (u32)b->mesh->nv;
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / (float)seg * 2 * Y3_PI, s = y3_sin(a), c = y3_cos(a), u = (float)i / (float)seg * 2;
        y3v n = y3_v(s, slope, c);
        y3_vert(b, y3_v(s * r0, 0, c * r0), n, u, 0);
        y3_vert(b, y3_v(s * r1, h, c * r1), n, u, 1);
    }
    for (int i = 0; i < seg; ++i) {
        u32 k = first + (u32)i * 2;
        y3_tri(b, k, k + 3, k + 1); y3_tri(b, k, k + 2, k + 3);
    }
    for (int top = 0; caps && top < 2; ++top) {
        float r = top ? r1 : r0, y = top ? h : 0;
        if (r <= 0) continue;
        y3v n = y3_v(0, top ? 1 : -1, 0);
        u32 mid = y3_vert(b, y3_v(0, y, 0), n, .5f, .5f);
        for (int i = 0; i <= seg; ++i) {
            float a = (float)i / (float)seg * 2 * Y3_PI, s = y3_sin(a), c = y3_cos(a);
            y3_vert(b, y3_v(s * r, y, c * r), n, .5f + s * .5f, .5f + c * .5f);
        }
        for (int i = 0; i < seg; ++i) {
            u32 k = mid + 1 + (u32)i;
            if (top) y3_tri(b, mid, k, k + 1); else y3_tri(b, mid, k + 1, k);
        }
    }
}
static void y3_add_sphere(y3build* b, float r, int seg) {
    int rows = seg / 2;
    u32 first = (u32)b->mesh->nv;
    for (int j = 0; j <= rows; ++j)
        for (int i = 0; i <= seg; ++i) {
            float a = (float)i / (float)seg * 2 * Y3_PI, t = (float)j / (float)rows * Y3_PI;
            y3v n = y3_v(y3_sin(a) * y3_sin(t), y3_cos(t), y3_cos(a) * y3_sin(t));
            y3_vert(b, y3_mul(n, r), n, (float)i / (float)seg * 2, (float)j / (float)rows);
        }
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < seg; ++i) {
            u32 k = first + (u32)(j * (seg + 1) + i), d = k + (u32)seg + 1;
            if (j) y3_tri(b, k, d + 1, k + 1);
            if (j + 1 < rows) y3_tri(b, k, d, d + 1);
        }
}
// Бублик вокруг оси y: R до середины трубки, r - толщина трубки.
static void y3_add_torus(y3build* b, float R, float r, int seg, int side) {
    u32 first = (u32)b->mesh->nv;
    for (int i = 0; i <= seg; ++i)
        for (int j = 0; j <= side; ++j) {
            float a = (float)i / (float)seg * 2 * Y3_PI, t = (float)j / (float)side * 2 * Y3_PI;
            y3v n = y3_v(y3_sin(a) * y3_cos(t), y3_sin(t), y3_cos(a) * y3_cos(t));
            y3_vert(b, y3_add(y3_v(y3_sin(a) * R, 0, y3_cos(a) * R), y3_mul(n, r)), n, (float)i / (float)seg * 6, (float)j / (float)side);
        }
    for (int i = 0; i < seg; ++i)
        for (int j = 0; j < side; ++j) {
            u32 k = first + (u32)(i * (side + 1) + j), d = k + (u32)side + 1;
            y3_tri(b, k, d + 1, k + 1); y3_tri(b, k, d, d + 1);
        }
}
// Шестерня вдоль y: зубьев teeth, радиус по серединам зубьев r, толщина t, ступица с дырой
// и спицы. Две шестерни сцепляются, когда расстояние между осями r1 + r2, а r / teeth одинаковое.
static void y3_add_gear(y3build* b, int teeth, float r, float t, int spokes) {
    float add = r / (float)teeth * 1.8f, ro = r + add, ri = r - add * 1.15f, rim = ri - r * .16f, hub = r * .24f, h = t / 2;
    float step = 2 * Y3_PI / (float)teeth;
    // Зуб - трапеция: четыре точки контура на шаг.
    static const float at[4] = { -.27f, -.12f, .12f, .27f };
    for (int i = 0; i < teeth; ++i)
        for (int k = 0; k < 4; ++k) {
            float a0 = ((float)i + at[k]) * step, a1 = k < 3 ? ((float)i + at[k + 1]) * step : ((float)i + 1 + at[0]) * step;
            float q0 = k == 1 || k == 2 ? ro : ri, q1 = k == 0 || k == 1 ? ro : ri;
            y3v p0 = y3_v(y3_sin(a0) * q0, 0, y3_cos(a0) * q0), p1 = y3_v(y3_sin(a1) * q1, 0, y3_cos(a1) * q1);
            y3v i0 = y3_v(y3_sin(a0) * rim, 0, y3_cos(a0) * rim), i1 = y3_v(y3_sin(a1) * rim, 0, y3_cos(a1) * rim), H = y3_v(0, h, 0);
            y3_quad(b, y3_sub(p0, H), y3_sub(p1, H), y3_add(p1, H), y3_add(p0, H), .3f, .3f);
            y3_quad(b, y3_add(i0, H), y3_add(p0, H), y3_add(p1, H), y3_add(i1, H), .4f, .2f);
            y3_quad(b, y3_sub(p0, H), y3_sub(i0, H), y3_sub(i1, H), y3_sub(p1, H), .4f, .2f);
            y3_quad(b, y3_sub(i1, H), y3_sub(i0, H), y3_add(i0, H), y3_add(i1, H), .3f, .3f);
        }
    y3m keep = b->m;
    b->m = y3_mm(keep, y3_move(0, -h * 1.5f, 0));
    y3_add_cyl(b, hub, hub, t * 1.5f, 20, 1);
    for (int i = 0; i < spokes; ++i) {
        b->m = y3_mm(keep, y3_mm(y3_roty((float)i / (float)spokes * 2 * Y3_PI), y3_move(0, 0, (hub + rim) / 2 * .98f)));
        y3_add_box(b, r * .13f, t * .6f, rim - hub * .8f, 1);
    }
    b->m = keep;
}
// Угол, под которым шестерня входит зубом во впадину соседней. phase и teeth - соседней,
// dir - куда от неё смотрит линия центров, если шестерни стоят лицом к зрителю.
static float y3_gear_phase(float phase, int teeth, int mine, float dir) {
    float a = Y3_PI / 2 - dir, ps = 2 * Y3_PI / (float)teeth, u = (a - phase) / ps;
    u -= (float)y3_floor(u);
    return a + Y3_PI + (u + .5f) * 2 * Y3_PI / (float)mine;
}
// Земля по сетке n x n клеток размером cell, высота из функции. Края остаются открытыми.
static void y3_add_ground(y3build* b, int n, float cell, float uv, float (*height)(float, float)) {
    u32 first = (u32)b->mesh->nv;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            float x = ((float)i - (float)n / 2) * cell, z = ((float)j - (float)n / 2) * cell, e = cell * .5f;
            y3v nn = y3_norm(y3_v(height(x - e, z) - height(x + e, z), 2 * e, height(x, z - e) - height(x, z + e)));
            y3_vert(b, y3_v(x, height(x, z), z), nn, x * uv, z * uv);
        }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            u32 k = first + (u32)(j * (n + 1) + i), d = k + (u32)n + 1;
            y3_tri(b, k, d, d + 1); y3_tri(b, k, d + 1, k + 1);
        }
}

// ---- модель из файла .obj ----
// Понимает v, vt, vn и f с любым числом углов. Материалы пропускает. Без нормалей считает
// плоские сама. text с нулём на конце. 0 - в файле нет ни одной грани.
static const char* y3_num(const char* s, float* out) {
    while (*s == ' ' || *s == '\t') ++s;
    float sg = 1, v = 0, k = 1;
    if (*s == '-' || *s == '+') sg = *s++ == '-' ? -1.f : 1.f;
    while (*s >= '0' && *s <= '9') v = v * 10 + (float)(*s++ - '0');
    if (*s == '.') { ++s; while (*s >= '0' && *s <= '9') { k *= .1f; v += (float)(*s++ - '0') * k; } }
    if (*s == 'e' || *s == 'E') {
        ++s; int neg = 0, e = 0;
        if (*s == '-' || *s == '+') neg = *s++ == '-';
        while (*s >= '0' && *s <= '9') { if (e < 60) e = e * 10 + (*s - '0'); ++s; }
        if (e > 60) e = 60;
        while (e--) v *= neg ? .1f : 10.f;
    }
    *out = v * sg;
    return s;
}
static const char* y3_int(const char* s, int* out) {
    int neg = 0, v = 0;
    if (*s == '-') { neg = 1; ++s; }
    while (*s >= '0' && *s <= '9') { if (v < 100000000) v = v * 10 + (*s - '0'); ++s; }
    *out = neg ? -v : v;
    return s;
}
static const y3mesh* y3_obj(const char* text) {
    int nv = 0, nt = 0, nn = 0, corners = 0, tris = 0;
    for (int pass = 0;; ++pass) {
        static y3v *P, *N; static float* T; static y3build b;
        if (pass) {
            if (!tris || !nv) return 0;
            P = (y3v*)y3_alloc((u64)nv * sizeof(y3v)); N = (y3v*)y3_alloc((u64)(nn + 1) * sizeof(y3v)); T = (float*)y3_alloc((u64)(nt + 1) * 8);
            b = y3_new(corners, tris);
            nv = nt = nn = 0;
        }
        for (const char* s = text; *s;) {
            while (*s == ' ' || *s == '\t') ++s;
            if (s[0] == 'v' && (s[1] == ' ' || s[1] == '\t')) {
                if (pass) { const char* q = y3_num(s + 1, &P[nv].x); q = y3_num(q, &P[nv].y); y3_num(q, &P[nv].z); P[nv].z = -P[nv].z; }
                ++nv;
            } else if (s[0] == 'v' && s[1] == 't') {
                if (pass) { const char* q = y3_num(s + 2, &T[nt * 2]); y3_num(q, &T[nt * 2 + 1]); T[nt * 2 + 1] = 1 - T[nt * 2 + 1]; }
                ++nt;
            } else if (s[0] == 'v' && s[1] == 'n') {
                if (pass) { const char* q = y3_num(s + 2, &N[nn].x); q = y3_num(q, &N[nn].y); y3_num(q, &N[nn].z); N[nn].z = -N[nn].z; }
                ++nn;
            } else if (s[0] == 'f' && (s[1] == ' ' || s[1] == '\t')) {
                const char* q = s + 1;
                int k = 0, c[3][3];
                for (;;) {
                    while (*q == ' ' || *q == '\t') ++q;
                    if (!((*q >= '0' && *q <= '9') || *q == '-')) break;
                    int e[3] = { 0, 0, 0 };
                    q = y3_int(q, &e[0]);
                    if (*q == '/') { ++q; q = y3_int(q, &e[1]); if (*q == '/') { ++q; q = y3_int(q, &e[2]); } }
                    while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') ++q;
                    if (k < 2) { for (int i = 0; i < 3; ++i) c[k][i] = e[i]; ++k; continue; }
                    for (int i = 0; i < 3; ++i) c[2][i] = e[i];
                    ++k;
                    if (!pass) { corners += 3; ++tris; }
                    else {
                        y3v p[3]; int ok = 1;
                        for (int i = 0; i < 3; ++i) {
                            int j = c[i][0] < 0 ? nv + c[i][0] : c[i][0] - 1;
                            if (j < 0 || j >= nv) { ok = 0; break; }
                            p[i] = P[j];
                        }
                        if (ok) {       // z перевёрнут, поэтому и порядок углов обратный
                            y3v flat = y3_norm(y3_cross(y3_sub(p[2], p[0]), y3_sub(p[1], p[0])));
                            u32 id[3];
                            for (int i = 0; i < 3; ++i) {
                                int t = c[i][1] < 0 ? nt + c[i][1] : c[i][1] - 1, n = c[i][2] < 0 ? nn + c[i][2] : c[i][2] - 1;
                                int ht = t >= 0 && t < nt, hn = n >= 0 && n < nn;
                                id[i] = y3_vert(&b, p[i], hn ? N[n] : flat, ht ? T[t * 2] : 0, ht ? T[t * 2 + 1] : 0);
                            }
                            y3_tri(&b, id[0], id[2], id[1]);
                        }
                    }
                    for (int i = 0; i < 3; ++i) c[1][i] = c[2][i];
                }
            }
            while (*s && *s != '\n') ++s;
            if (*s) ++s;
        }
        if (pass) return y3_done(&b);
    }
}

// ---- текстуры ----
static inline u32 y3_hash(u32 x, u32 y, u32 s) {
    u32 h = x * 374761393u + y * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
// Плавный шум, который повторяется через period клеток: у текстуры не видно швов.
static float y3_noise(float x, float y, int period, u32 seed) {
    int ix = y3_floor(x), iy = y3_floor(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    float c[4];
    for (int k = 0; k < 4; ++k) {
        int ax = (ix + (k & 1)) % period, ay = (iy + (k >> 1)) % period;
        if (ax < 0) ax += period;
        if (ay < 0) ay += period;
        c[k] = (float)(y3_hash((u32)ax, (u32)ay, seed) & 0xFFFF) / 65535;
    }
    return y3_mix(y3_mix(c[0], c[1], fx), y3_mix(c[2], c[3], fx), fy);
}
static float y3_fbm(float x, float y, int period, u32 seed) {
    float s = 0, a = .5f;
    for (int i = 0; i < 5; ++i) { s += a * y3_noise(x, y, period, seed + (u32)i); x *= 2; y *= 2; period *= 2; a *= .5f; }
    return s;
}
static inline u32 y3_tint(u32 c, float k) {
    u32 o = 0;
    for (int s = 0; s < 24; s += 8) o |= (u32)y3_clamp((float)((c >> s) & 255) * k, 0, 255) << s;
    return o;
}
static inline u32 y3_blend(u32 a, u32 b, float t) {
    u32 o = 0;
    for (int s = 0; s < 24; s += 8) o |= (u32)y3_clamp(y3_mix((float)((a >> s) & 255), (float)((b >> s) & 255), t), 0, 255) << s;
    return o;
}
// Пустая текстура 2^bits: заполнить lv[0] и вызвать y3_tex_done, он сделает уменьшенные копии.
static y3tex* y3_tex_new(int bits) {
    y3tex* t = (y3tex*)y3_alloc(sizeof(y3tex));
    if (bits < 1) bits = 1;
    if (bits > 10) bits = 10;
    t->bits = bits; t->mips = bits + 1;
    for (int i = 0; i <= bits; ++i) t->lv[i] = (u32*)y3_alloc((u64)4 << (2 * (bits - i)));
    return t;
}
static void y3_tex_done(y3tex* t) {
    for (int l = 1; l < t->mips; ++l) {
        int n = 1 << (t->bits - l);
        const u32* s = t->lv[l - 1];
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                u32 o = 0;
                for (int sh = 0; sh < 24; sh += 8) {
                    float q = 0;                 // среднее в линейном свете: решётка вдали не темнеет
                    for (int k = 0; k < 4; ++k) { float v = (float)((s[(y * 2 + (k >> 1)) * n * 2 + x * 2 + (k & 1)] >> sh) & 255); q += v * v; }
                    o |= (u32)(y3_sqrt(q * .25f) + .5f) << sh;
                }
                t->lv[l][y * n + x] = o;
            }
    }
}
enum { Y3_BRICK, Y3_CONCRETE, Y3_WOOD, Y3_METAL, Y3_SNOW, Y3_CHECK, Y3_PLATES };
// Готовый рисунок: a - основной цвет, b - второй (шов, пятна, вторая клетка).
static const y3tex* y3_texture(int kind, int bits, u32 a, u32 b, u32 seed) {
    y3tex* t = y3_tex_new(bits);
    int n = 1 << t->bits;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            float u = (float)x / (float)n, v = (float)y / (float)n, big = y3_fbm(u * 8, v * 8, 8, seed), fine = (float)(y3_hash((u32)x, (u32)y, seed) & 255) / 255;
            u32 c = a;
            switch (kind) {
            case Y3_BRICK: {            // кладка вперевязку: 4 кирпича на 8 рядов
                float ry = v * 8; int row = (int)ry; float rx = u * 4 + (row & 1 ? .5f : 0); int col = (int)rx & 3;
                float ex = rx - (float)(int)rx, ey = ry - (float)row;
                float edge = y3_min(y3_min(ex, 1 - ex) * 2, y3_min(ey, 1 - ey)) + (big - .5f) * .08f;
                float shade = .72f + .5f * (float)(y3_hash((u32)col, (u32)row, seed + 9) & 255) / 255;
                c = y3_blend(y3_tint(b, .8f + .3f * fine), y3_tint(a, shade * (.75f + .3f * big + .15f * fine)), y3_clamp((edge - .05f) * 22, 0, 1));
                break;
            }
            case Y3_CONCRETE: {
                float crack = y3_abs(y3_fbm(u * 4 + big * .6f, v * 4, 4, seed + 5) - .48f);
                c = y3_tint(y3_blend(a, b, y3_clamp(big * 1.6f - .4f, 0, 1)), .86f + .16f * fine);
                if (crack < .006f) c = y3_tint(c, .62f);
                break;
            }
            case Y3_WOOD: {             // четыре доски с волокнами
                float ry = v * 4; int plank = (int)ry; float ey = ry - (float)plank;
                float g = y3_fbm(u * 4 + (float)plank * 2, v * 64, 64, seed + (u32)plank);
                c = y3_tint(y3_blend(a, b, y3_clamp(g * 1.5f - .3f, 0, 1)), .8f + .35f * (float)(y3_hash((u32)plank, 3, seed) & 255) / 255);
                if (ey < .025f || ey > .975f) c = y3_tint(c, .4f);
                break;
            }
            case Y3_METAL: c = y3_tint(y3_blend(a, b, y3_clamp(big * 2.4f - 1, 0, 1)), .9f + .12f * fine); break;
            case Y3_SNOW: c = y3_tint(y3_blend(b, a, y3_clamp(big * 1.5f, 0, 1)), .97f + .05f * fine); break;
            case Y3_CHECK: c = y3_tint((x * 2 / n + y * 2 / n) & 1 ? b : a, .92f + .1f * big); break;
            case Y3_PLATES: {           // листы с заклёпками
                float ex = u * 2 - (float)(int)(u * 2), ey = v * 2 - (float)(int)(v * 2), e = y3_min(y3_min(ex, 1 - ex), y3_min(ey, 1 - ey));
                float px = ex * 6 - (float)(int)(ex * 6) - .5f, py = ey * 6 - (float)(int)(ey * 6) - .5f;
                c = y3_tint(y3_blend(a, b, y3_clamp(big * 2.2f - .8f, 0, 1)), .9f + .1f * fine);
                if (e < .012f) c = y3_tint(c, .45f);
                else if (e < .16f && px * px + py * py < .05f) c = y3_tint(c, 1.2f - (py + .2f) * .9f);
                break;
            }
            }
            t->lv[0][y * n + x] = c;
        }
    y3_tex_done(t);
    return t;
}

// ---- столкновения ----
static inline y3box y3_box(float x0, float y0, float z0, float x1, float y1, float z1) { y3box b = { { x0, y0, z0 }, { x1, y1, z1 } }; return b; }
// Луч в ящик: расстояние до входа или -1. Из n сторона, в которую попал.
static float y3_hit_box(const y3box* b, y3v o, y3v d, float far, y3v* n) {
    const float *lo = &b->lo.x, *hi = &b->hi.x, *p = &o.x, *q = &d.x;
    float t0 = 0, t1 = far; int ax = -1;
    for (int i = 0; i < 3; ++i) {
        if (y3_abs(q[i]) < 1e-9f) { if (p[i] < lo[i] || p[i] > hi[i]) return -1; continue; }
        float a = (lo[i] - p[i]) / q[i], c = (hi[i] - p[i]) / q[i];
        if (a > c) { float s = a; a = c; c = s; }
        if (a > t0) { t0 = a; ax = i; }
        if (c < t1) t1 = c;
        if (t0 > t1) return -1;
    }
    if (n) { *n = y3_v(0, 0, 0); if (ax >= 0) (&n->x)[ax] = q[ax] > 0 ? -1.f : 1.f; }
    return t0;
}
static float y3_ray(const y3box* b, int n, y3v o, y3v d, float far, y3v* nor, int* which) {
    float best = -1; y3v m;
    for (int i = 0; i < n; ++i) {
        float t = y3_hit_box(&b[i], o, d, best < 0 ? far : best, &m);
        if (t < 0 || (best >= 0 && t >= best)) continue;
        best = t;
        if (nor) *nor = m;
        if (which) *which = i;
    }
    return best;
}
// Шаг человека: pos - ступни, r - полуширина, h - рост. Вдоль стен скользит, на высоту step
// заходит сам. Вернёт 1, если стоит на чём-то; на полу y = 0 стоит всегда.
static int y3_overlap(const y3box* b, int n, y3v p, float r, float h) {
    for (int i = 0; i < n; ++i)
        if (p.x + r > b[i].lo.x && p.x - r < b[i].hi.x && p.z + r > b[i].lo.z && p.z - r < b[i].hi.z && p.y + h > b[i].lo.y && p.y < b[i].hi.y - 1e-4f) return i;
    return -1;
}
static int y3_walk(const y3box* b, int n, y3v* pos, y3v move, float r, float h, float step) {
    for (int ax = 0; ax < 3; ax += 2) {
        float d = ax ? move.z : move.x;
        // Быстрый шаг делим, чтобы не проскочить тонкую стену.
        int parts = 1 + (int)(y3_abs(d) / (r * .9f));
        for (int k = 0; k < parts; ++k) {
            y3v p = *pos;
            (&p.x)[ax] += d / (float)parts;
            int i = y3_overlap(b, n, p, r, h);
            if (i >= 0 && b[i].hi.y - pos->y <= step) {
                y3v up = p; up.y = b[i].hi.y;
                if (y3_overlap(b, n, up, r, h) < 0) { *pos = up; continue; }
            }
            if (i >= 0) break;
            *pos = p;
        }
    }
    y3v p = *pos; p.y += move.y;
    int i = y3_overlap(b, n, p, r, h), stands = 0;
    if (i >= 0) {
        if (move.y <= 0) { pos->y = b[i].hi.y; stands = 1; }
    } else pos->y = p.y;
    if (pos->y <= 0) { pos->y = 0; stands = 1; }
    return stands;
}
#endif
