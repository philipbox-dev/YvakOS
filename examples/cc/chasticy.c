// Частицы на ЫвакСС: структуры, массивы, malloc, printf и графика в одном примере.
// Запуск: cc ~/Примеры/chasticy.c     (или открыть в ЫвакIDE и нажать Запустить)
//
// С этой версии ЫвакСС понимает почти весь Си: типы char, int, long, unsigned,
// указатели, массивы, struct, enum, typedef, for, switch и #define.

#define N 160
#define W YV_CANVAS_W
#define H YV_CANVAS_H

typedef struct {
    int x, y;           // в 1/16 точки, чтобы движение было плавным
    int vx, vy;
    unsigned color;
} Chastica;

unsigned palitra[] = { 0xE04A33, 0xF2B229, 0x3D6FE0, 0x22AFC4, 0xFBF7EE };

void zapustit(Chastica* c) {
    c->x = W / 2 * 16;
    c->y = H / 2 * 16;
    c->vx = rand() % 97 - 48;
    c->vy = rand() % 97 - 64;
    c->color = palitra[rand() % 5];
}

int main() {
    Chastica* roy = malloc(sizeof(Chastica) * N);
    if (!roy) { puts("не хватило памяти"); return 1; }
    srand(ticks_ms());
    for (int i = 0; i < N; i++) zapustit(&roy[i]);

    long nachalo = ticks_ms();
    for (int kadr = 0; kadr < 900; kadr++) {
        clear(0x10131C);
        for (int i = 0; i < N; i++) {
            Chastica* c = roy + i;
            c->vy += 2;                         // тяжесть
            c->x += c->vx;
            c->y += c->vy;
            if (c->y / 16 > H - 4) { c->y = (H - 4) * 16; c->vy = -c->vy * 3 / 4; }
            if (c->x < 0 || c->x / 16 >= W || c->vy > 400) zapustit(c);
            rect(c->x / 16, c->y / 16, 3, 3, c->color);
        }
        char stroka[64];
        sprintf(stroka, "кадр %d из 900", kadr + 1);
        text(10, 10, stroka, 0xFBF7EE);
        flush();
        wait();
    }
    printf("Готово: 900 кадров за %d мс\n", (int)(ticks_ms() - nachalo));
    free(roy);
    return 0;
}
