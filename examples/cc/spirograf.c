// Спирограф на ЫвакСС: дробные числа (double), sin, cos и указатели на функции.
// Запуск: cc ~/Примеры/spirograf.c     (или открыть в ЫвакIDE и нажать Запустить)
//
// Каждая кривая - формула, которую выбирает массив указателей на функции.

#define W YV_CANVAS_W
#define H YV_CANVAS_H

typedef double (*Formula)(double t, double k);

double gipotrohoida(double t, double k) { return cos(t) + k * cos(t * 7 / 3); }
double rosa(double t, double k) { return cos(k * t) * cos(t); }
double lissazhu(double t, double k) { return sin(3 * t + k); }

Formula po_x[] = { gipotrohoida, rosa, lissazhu };
unsigned cveta[] = { 0xE04A33, 0xF2B229, 0x3D6FE0 };

int main() {
    double k = 0.5;
    long nachalo = ticks_ms();
    for (int kadr = 0; kadr < 600; kadr++) {
        clear(0x10131C);
        for (int f = 0; f < 3; f++) {
            double cx = W / 6.0 + f * W / 3.0, cy = H / 2.0, r = W / 9.0;
            double px = cx, py = cy;
            for (int i = 0; i <= 400; i++) {
                double t = i * 2 * M_PI / 400 * 3;
                double x = cx + r * po_x[f](t, k) / (1 + k);
                double y = cy + r * sin(t * (f + 2) / 3.0 + k);
                if (i) line((int)px, (int)py, (int)x, (int)y, cveta[f]);
                px = x; py = y;
            }
        }
        char stroka[64];
        sprintf(stroka, "k = %.3f, кадр %d", k, kadr + 1);
        text(10, 10, stroka, 0xFBF7EE);
        flush();
        wait();
        k = k + 0.005;
    }
    printf("Готово: 600 кадров за %.1f с\n", (ticks_ms() - nachalo) / 1000.0);
    return 0;
}
