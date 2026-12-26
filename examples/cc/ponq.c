// Понг на ЫвакСС: мяч летает между двумя ракетками, которые ведут себя сами.
// Запуск: cc ~/Примеры/ponq.c

func ogranich(int v, int lo, int hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

// Ракетка тянется к мячу, но не мгновенно: иначе она никогда не промахнётся.
func dogonyay(int y, int cel, int shag) {
    if (cel > y + 6) {
        return y + shag;
    }
    if (cel < y - 6) {
        return y - shag;
    }
    return y;
}

func raketka(int x, int y, int cvet) {
    rect(x, y, 12, 70, cvet);
    return 0;
}

func main() {
    int mx = 320;
    int my = 200;
    int dx = 4;
    int dy = 3;
    int ly = 165;
    int ry = 165;
    int schetL = 0;
    int schetR = 0;
    int kadr = 0;

    while (kadr < 3000) {
        mx = mx + dx;
        my = my + dy;

        if (my < 8) {
            my = 8;
            dy = 0 - dy;
        }
        if (my > 384) {
            my = 384;
            dy = 0 - dy;
        }

        // Левая ракетка стоит на x = 30, правая на x = 598.
        if (mx < 46 && mx > 30 && my + 8 > ly && my < ly + 70) {
            dx = 0 - dx;
            mx = 46;
        }
        if (mx > 586 && mx < 598 && my + 8 > ry && my < ry + 70) {
            dx = 0 - dx;
            mx = 586;
        }

        if (mx < 4) {
            schetR = schetR + 1;
            mx = 320;
            my = 200;
            dx = 4;
        }
        if (mx > 630) {
            schetL = schetL + 1;
            mx = 320;
            my = 200;
            dx = 0 - 4;
        }

        ly = ogranich(dogonyay(ly, my - 35, 4), 0, 330);
        ry = ogranich(dogonyay(ry, my - 35, 3), 0, 330);

        clear(0x14171C);
        rect(318, 0, 4, 400, 0x2A2F3A);
        raketka(30, ly, 0x3D6FE0);
        raketka(598, ry, 0xE04A33);
        rect(mx, my, 10, 10, 0xF2B229);

        // Счёт рисуем полосками: чисел в строку язык превращать не умеет.
        int i = 0;
        while (i < schetL) {
            rect(240 - i * 10, 20, 6, 18, 0x3D6FE0);
            i = i + 1;
        }
        i = 0;
        while (i < schetR) {
            rect(400 + i * 10, 20, 6, 18, 0xE04A33);
            i = i + 1;
        }

        text(250, 380, "Понг на ЫвакСС", 0x8894A8);
        flush();
        wait();
        kadr = kadr + 1;
    }
    exit();
}
