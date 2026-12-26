// ЫвакОС - Шестерни 3D: две зацепленные шестерни, свой растеризатор в целых числах,
// буфер глубины и освещение. Мышь с нажатой кнопкой - вращать, колесо - ближе/дальше,
// пробел - пауза, +/- - скорость, 1/2/3 - число зубьев. Ни одной видеокарты не пострадало.
#include "yvui.h"

#define W 640
#define H 400
#define MAXV 1200
#define MAXT 2400
#define FOCAL 520

typedef struct { int x, y, z; } v3;
typedef struct { short a, b, c; char gear; } tri;

static u32 px[W * H];
static unsigned short zb[W * H];
static v3 mv[MAXV];          // вершины моделей
static tri mt[MAXT];
static int nv, nt;
static v3 tv[MAXV];          // после поворота, в координатах камеры
static yg_v sv[MAXV];        // на экране

static int teeth1 = 16, teeth2 = 10;
static int gearStart2;       // первая вершина второй шестерни
static int yaw = 80, pitch = -120, dist = 2600, speed = 3, paused;

// Шестерня: контур с зубьями, отверстие в центре, толщина. r - радиус по впадинам,
// всё в условных единицах (1000 - около трети экрана).
static void buildGear(int teeth, int r, int hole, int thick) {
    int base = nv, P = teeth * 4;
    for (int side = 0; side < 2; ++side) {
        int z = side ? thick / 2 : -thick / 2;
        for (int i = 0; i < P; ++i) {
            int k = i & 3, tooth = i >> 2;
            // 4 точки на зуб: впадина, вершина, вершина, впадина - зуб трапецией.
            static const int OFF[4] = { 0, 64, 128, 192 };
            int a = (tooth * 1024) / teeth + OFF[k] * 1024 / (teeth * 256);
            int rr = (k == 1 || k == 2) ? r + r / 6 + 40 : r;
            mv[nv++] = (v3){ yg_cos(a) * rr >> 14, yg_sin(a) * rr >> 14, z };
            mv[nv++] = (v3){ yg_cos(a) * hole >> 14, yg_sin(a) * hole >> 14, z };
        }
    }
    // Индексы: front[i] = base + 2i (контур), base + 2i + 1 (отверстие); back - со сдвигом 2P.
    for (int i = 0; i < P; ++i) {
        int j = (i + 1) % P;
        int fo = base + 2 * i, fh = fo + 1, fo2 = base + 2 * j, fh2 = fo2 + 1;
        int bo = fo + 2 * P, bh = fh + 2 * P, bo2 = fo2 + 2 * P, bh2 = fh2 + 2 * P;
        char g = base ? 1 : 0;
        mt[nt++] = (tri){ fh, fo, fo2, g };  mt[nt++] = (tri){ fh, fo2, fh2, g };   // лицо
        mt[nt++] = (tri){ bh, bo2, bo, g };  mt[nt++] = (tri){ bh, bh2, bo2, g };   // спина
        mt[nt++] = (tri){ fo, bo, bo2, g };  mt[nt++] = (tri){ fo, bo2, fo2, g };   // зубья снаружи
        mt[nt++] = (tri){ fh, fh2, bh2, g }; mt[nt++] = (tri){ fh, bh2, bh, g };    // стенка отверстия
    }
}

static void build(void) {
    nv = nt = 0;
    buildGear(teeth1, 600, 160, 220);
    gearStart2 = nv;
    // Радиус второй - по числу зубьев, чтобы шаг зуба совпал и они честно цеплялись.
    buildGear(teeth2, 600 * teeth2 / teeth1, 120, 220);
}

static void render(int spin) {
    yg_fb f; yg_fb_init(&f, px, W, H, zb);
    yg_vgrad(&f, 0, H, 0x1B2436, 0x0B0F1A);
    yg_zclear(&f);
    int r1 = 600, r2 = 600 * teeth2 / teeth1;
    int centre = r1 + r2 + r1 / 6 + 40;            // межосевое: радиусы плюс высота зуба
    int sy = yg_sin(yaw), cy = yg_cos(yaw), sp = yg_sin(pitch), cp = yg_cos(pitch);
    // Вторая крутится навстречу и быстрее во столько раз, во сколько меньше зубьев.
    int a1 = spin, a2 = -spin * teeth1 / teeth2 + 512 / teeth2;
    for (int i = 0; i < nv; ++i) {
        int second = i >= gearStart2;
        int a = second ? a2 : a1, s = yg_sin(a), c = yg_cos(a);
        int x = (mv[i].x * c - mv[i].y * s) >> 14, y = (mv[i].x * s + mv[i].y * c) >> 14, z = mv[i].z;
        x += second ? centre / 2 : -centre / 2;
        // Взгляд: поворот вокруг вертикали (yaw), потом наклон (pitch).
        int x1 = (x * cy + z * sy) >> 14, z1 = (-x * sy + z * cy) >> 14;
        int y2 = (y * cp - z1 * sp) >> 14, z2 = (y * sp + z1 * cp) >> 14;
        tv[i] = (v3){ x1, y2, z2 + dist };
        int zz = tv[i].z < 100 ? 100 : tv[i].z;
        sv[i] = (yg_v){ W / 2 + x1 * FOCAL / zz, H / 2 - y2 * FOCAL / zz, zz * 8 };   // глубина до 8000 влезает в 16 бит
    }
    // Свет сверху-слева-спереди. Яркость грани - косинус угла с нормалью.
    const int LX = -5000, LY = 7000, LZ = -11000;
    for (int i = 0; i < nt; ++i) {
        v3 A = tv[mt[i].a], B = tv[mt[i].b], C = tv[mt[i].c];
        long long ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z, wx = C.x - A.x, wy = C.y - A.y, wz = C.z - A.z;
        long long nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
        long long len = yg_isqrt((u64)(nx * nx + ny * ny + nz * nz));
        if (!len) continue;
        long long dot = (nx * LX + ny * LY + nz * LZ) / len;          // ~ -14000..14000
        if (dot < 0) dot = -dot;
        int k = 70 + (int)(dot * 190 / 14000);
        u32 base = mt[i].gear ? 0xE0A040 : 0xC1121F;
        yg_tri(&f, sv[mt[i].a], sv[mt[i].b], sv[mt[i].c], yg_shade(base, k));
    }
    yu_bar(&f);
    yg_present(&f);
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_canvas(W, H);
    yv_title("Шестерни 3D");
    build();
    int spin = 0, dragging = 0, lx = 0, ly = 0;
    u64 fpsT = yv_ticks_ms();
    int frames = 0, fps = 0;
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_MOUSE) {
                if (e.code & 1) {
                    if (dragging) { yaw += (e.x - lx) * 2; pitch += (e.y - ly) * 2; }
                    dragging = 1; lx = e.x; ly = e.y;
                } else dragging = 0;
            }
            if (e.type == YV_EV_WHEEL) dist = yg_clamp(dist - e.x * 150, 1200, 6000);
            if (e.type == YV_EV_KEY) {
                if (e.code == ' ') paused = !paused;
                if (e.code == '+' || e.code == '=') speed = yg_min(speed + 1, 12);
                if (e.code == '-') speed = yg_max(speed - 1, 0);
                if (e.code >= '1' && e.code <= '3') {
                    static const int T1[3] = { 16, 20, 12 }, T2[3] = { 10, 8, 12 };
                    teeth1 = T1[e.code - '1']; teeth2 = T2[e.code - '1'];
                    build();
                }
                if (e.x == YV_KEY_LEFT) yaw -= 16;
                if (e.x == YV_KEY_RIGHT) yaw += 16;
                if (e.x == YV_KEY_UP) pitch -= 16;
                if (e.x == YV_KEY_DOWN) pitch += 16;
            }
        }
        if (!paused) spin += speed;
        render(spin);
        ++frames;
        u64 now = yv_ticks_ms();
        if (now - fpsT >= 1000) { fps = frames; frames = 0; fpsT = now; }
        char right[64] = "";
        yu_catn(right, (u32)nt); yu_cat(right, " треуг.  ");
        yu_catn(right, (u32)fps); yu_cat(right, " кадров/с");
        yu_bar_text(W, "мышь  колесо  1-3  +/-", right);
        yv_flush();
        yv_wait();
    }
}
