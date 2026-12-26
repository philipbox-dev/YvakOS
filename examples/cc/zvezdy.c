// Звёздное небо на ЫвакСС: точки разлетаются из середины окна.
// Запуск: cc ~/Примеры/zvezdy.c     (или открыть в ЫвакIDE и нажать Запустить)

// Своего генератора случайных чисел в языке нет, поэтому берём простую
// формулу: следующее число считается из предыдущего.
func rnd(int seed) {
    return (seed * 1103515245 + 12345) % 2147483647;
}

func pos(int v, int range) {
    int r = v % range;
    if (r < 0) {
        r = 0 - r;
    }
    return r;
}

func zvezda(int x, int y, int yarkost) {
    if (yarkost > 2) {
        rect(x, y, 2, 2, 0xFFFFFF);
        return 0;
    }
    if (yarkost > 1) {
        rect(x, y, 2, 2, 0xC8D0E0);
        return 0;
    }
    pixel(x, y, 0x8894A8);
    return 0;
}

func main() {
    int kadr = 0;
    while (kadr < 600) {
        clear(0x080C14);

        int seed = 12345 + kadr;
        int i = 0;
        while (i < 90) {
            seed = rnd(seed);
            int bx = pos(seed, 320) - 160;
            seed = rnd(seed);
            int by = pos(seed, 200) - 100;
            seed = rnd(seed);
            int faza = pos(seed, 40) + kadr % 40;

            // Чем дальше точка улетела, тем она ярче и дальше от середины.
            int k = faza % 40;
            int x = 320 + (bx * k) / 20;
            int y = 200 + (by * k) / 20;

            if (x > 0 && x < 638 && y > 0 && y < 398) {
                zvezda(x, y, k / 14);
            }
            i = i + 1;
        }

        text(16, 24, "Звёздное небо на ЫвакСС", 0xF2B229);
        flush();

        int w = 0;
        while (w < 2) {
            wait();
            w = w + 1;
        }
        kadr = kadr + 1;
    }
    exit();
}
