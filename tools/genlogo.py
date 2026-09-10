#!/usr/bin/env python3
# ЫвакОС - генератор логотипа по умолчанию (красная звезда в советском стиле)
# на ПРОЗРАЧНОМ фоне. Создаёт images/logo.png. Пользователь может заменить этот
# файл своим лого (тоже PNG с прозрачностью) - сборка подхватит его автоматически.
import math, os
from PIL import Image, ImageDraw

SIZE = 200
CX = CY = SIZE / 2
R_OUT = SIZE * 0.46
R_IN = R_OUT * 0.42

def star_points(cx, cy, r_out, r_in, n=5, rot=-math.pi / 2):
    pts = []
    for i in range(n * 2):
        r = r_out if i % 2 == 0 else r_in
        a = rot + i * math.pi / n
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts

def main():
    os.makedirs("images", exist_ok=True)
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # золотая окантовка
    d.polygon(star_points(CX, CY, R_OUT + 8, R_IN + 8), fill=(232, 185, 35, 255))
    # красная звезда
    d.polygon(star_points(CX, CY, R_OUT, R_IN), fill=(190, 58, 43, 255))
    # лёгкий блик слева сверху
    d.polygon(star_points(CX - 6, CY - 6, R_OUT * 0.6, R_IN * 0.6), fill=(212, 96, 80, 200))
    img.save("images/logo.png")
    print(f"создан images/logo.png ({SIZE}x{SIZE}, прозрачный фон)")

if __name__ == "__main__":
    main()
