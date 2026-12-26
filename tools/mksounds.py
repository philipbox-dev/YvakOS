# Тема "Ывак Legacy": python3 tools/mksounds.py sounds/legacy
# Системные звуки ЫвакОС. Нео-брутализм: сухо, тупо, коротко. Никакой
# реверберации и блестящих обертонов - прямоугольник, низкий удар, пауза.
import numpy as np, wave, sys, os
SR = 48000

def sq(freq, dur, duty=0.5, top=5200):
    # Прямоугольник без алиасинга: только гармоники ниже top.
    t = np.arange(int(SR * dur)) / SR
    y = np.zeros(len(t))
    k = 1
    while freq * k <= top and k < 80:
        if duty == 0.5:
            if k % 2: y += np.sin(2 * np.pi * freq * k * t) / k
        else:
            y += np.sin(np.pi * k * duty) * np.sin(2 * np.pi * freq * k * t) / k
        k += 1
    return y / max(1e-9, np.max(np.abs(y)))

def env(n, attack=0.003, hold=0.0, decay=0.08, curve=2.2):
    t = np.arange(n) / SR
    a = max(1, int(SR * attack))
    h = int(SR * hold)
    e = np.ones(n)
    e[:a] = np.linspace(0, 1, a) ** 0.6
    d0 = a + h
    if d0 < n:
        td = (t[d0:] - t[d0]) / max(1e-6, decay)
        e[d0:] = np.clip(1.0 - td, 0, 1) ** curve
    r = max(1, int(SR * 0.004))
    e[-r:] *= np.linspace(1, 0, r)
    return e

def tone(freq, dur, duty=0.5, attack=0.003, hold=0.0, decay=None, amp=1.0, top=5200):
    n = int(SR * dur)
    if decay is None: decay = dur
    return sq(freq, dur, duty, top) * env(n, attack, hold, decay) * amp

def thunk(freq, dur, amp=1.0, noise=0.35):
    # Удар: низкий тон плюс короткий шумовой щёлк, как по бетону.
    n = int(SR * dur)
    t = np.arange(n) / SR
    y = np.sin(2 * np.pi * freq * t) * np.exp(-t * 26)
    y += 0.4 * np.sin(2 * np.pi * freq * 2 * t) * np.exp(-t * 48)
    rng = np.random.default_rng(7)
    nz = rng.standard_normal(n)
    # Простой однополюсный фильтр низких частот: шум глухой, не шипит.
    a = 0.055
    f = np.zeros(n); acc = 0.0
    for i in range(n):
        acc += a * (nz[i] - acc); f[i] = acc
    y += noise * f / max(1e-9, np.max(np.abs(f))) * np.exp(-t * 95)
    e = env(n, 0.0015, 0.0, dur, 1.4)
    return y / max(1e-9, np.max(np.abs(y))) * e * amp

def sqGlide(f0, f1, dur, top=4200):
    # Прямоугольник с уезжающей частотой: звук останавливающегося механизма.
    t = np.arange(int(SR * dur)) / SR
    f = f0 * (f1 / f0) ** (t / dur)
    ph = np.cumsum(f) / SR
    y = np.zeros(len(t))
    k = 1
    fmax = max(f0, f1)
    while fmax * k <= top and k < 60:
        if k % 2: y += np.sin(2 * np.pi * k * ph) / k
        k += 2
    return y / max(1e-9, np.max(np.abs(y)))

def stack(freqs, dur, attack, hold, decay, duty=0.5, top=4200):
    # Октавная стопка: масса снизу, без блеска сверху.
    n = int(SR * dur)
    y = np.zeros(n)
    for i, f in enumerate(freqs):
        y += sq(f, dur, duty, top) * (0.75 ** i)
    return y / max(1e-9, np.max(np.abs(y))) * env(n, attack, hold, decay, 1.6)

def mix(parts, dur):
    y = np.zeros(int(SR * dur))
    for off, s in parts:
        i = int(SR * off)
        m = min(len(y) - i, len(s))
        if m > 0: y[i:i + m] += s[:m]
    return y

def save(name, y, rmsTarget, peakCap=0.30):
    # Выравниваем по RMS: иначе тянущийся прямоугольник звучит вдвое громче
    # короткого удара при одинаковом пике.
    y = y / max(1e-9, np.max(np.abs(y)))
    cur = float(np.sqrt(np.mean((y * 32767.0) ** 2)))
    g = rmsTarget / max(1e-9, cur)
    if g > peakCap: g = peakCap
    y = y * g
    w = wave.open(name, 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
    w.writeframes((y * 32767).astype('<i2').tobytes()); w.close()
    print("%-22s %4.2f c  пик %2.0f%%  rms %5.0f" % (os.path.basename(name), len(y) / SR,
          100 * float(np.max(np.abs(y))), float(np.sqrt(np.mean((y * 32767.0) ** 2)))))

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
J = lambda f: os.path.join(out, f)
Q = 0.5 if len(sys.argv) < 3 else float(sys.argv[2])   # общий множитель громкости

# Старт: два тупых удара и низкая квинта. Как печать поставили.
save(J('старт.wav'), mix([
    (0.00, thunk(78, 0.26, 1.0)),
    (0.20, thunk(104, 0.30, 0.9)),
    (0.42, tone(156, 0.34, 0.5, 0.004, 0.10, 0.22, 0.85)),
    (0.42, tone(104, 0.40, 0.5, 0.004, 0.14, 0.26, 0.7)),
], 0.95), 1500 * Q / 0.5)

# Вход: один решительный удар с octave сверху.
# Самый низкий тон идёт не первым: на ноутбучных колонках он всё равно не
# звучит, а головой съедал бы весь запас по громкости.
save(J('вход.wav'), mix([
    (0.00, thunk(44, 0.95, 1.0)),
    (0.00, stack([82, 41, 164, 328], 2.10, 0.45, 0.70, 0.95) * 0.95),
    (0.95, tone(123, 0.80, 0.5, 0.012, 0.30, 0.48, 0.5)),
    (1.65, stack([82, 164, 246, 328], 1.40, 0.015, 0.45, 0.90) * 0.85),
], 3.05), 1800 * Q / 0.5)

# Готово: две короткие ноты вверх, сухо.
save(J('готово.wav'), mix([
    (0.00, tone(220, 0.10, 0.5, 0.003, 0.03, 0.07, 0.9)),
    (0.11, tone(330, 0.14, 0.5, 0.003, 0.04, 0.10, 0.8)),
], 0.3), 1300 * Q / 0.5)

# Уведомление: один прямоугольный тычок.
save(J('уведомление.wav'), tone(392, 0.13, 0.35, 0.003, 0.035, 0.09, 1.0), 1200 * Q / 0.5)

# Ошибка: два низких глухих гудка. Тупо, но не режет.
save(J('ошибка.wav'), mix([
    (0.00, tone(98, 0.11, 0.5, 0.002, 0.07, 0.04, 1.0, 2600)),
    (0.14, tone(82, 0.15, 0.5, 0.002, 0.09, 0.06, 1.0, 2600)),
], 0.32), 1400 * Q / 0.5)

# Окна: совсем короткие механические тычки, вверх и вниз.
save(J('окно-открыть.wav'), mix([(0.0, tone(300, 0.045, 0.3, 0.002, 0.012, 0.03, 1.0)),
                                 (0.03, tone(450, 0.05, 0.3, 0.002, 0.012, 0.035, 0.7))], 0.09), 520 * Q / 0.5)
save(J('окно-закрыть.wav'), mix([(0.0, tone(450, 0.045, 0.3, 0.002, 0.012, 0.03, 0.8)),
                                 (0.03, tone(300, 0.05, 0.3, 0.002, 0.012, 0.035, 1.0))], 0.09), 470 * Q / 0.5)

# Клик: сухой деревянный тик, 11 мс.
n = int(SR * 0.011); t = np.arange(n) / SR
rng = np.random.default_rng(3)
nz = rng.standard_normal(n)
acc = 0.0; f = np.zeros(n)
for i in range(n):
    acc += 0.22 * (nz[i] - acc); f[i] = acc
clk = (0.55 * np.sin(2 * np.pi * 900 * t) + f / max(1e-9, np.max(np.abs(f)))) * np.exp(-t * 520)
clk[:int(SR * 0.0006)] *= np.linspace(0, 1, int(SR * 0.0006))
clk[-24:] *= np.linspace(1, 0, 24)
save(J('клик.wav'), clk, 400 * Q / 0.5)

# Выключение: механизм встал. Три удара вниз, последний самый низкий.
# Уход мотора двумя слоями: нижний даёт массу, верхний слышно на колонках.
_lo = sqGlide(176, 41, 2.00); _lo *= env(len(_lo), 0.012, 0.95, 1.05, 1.2)
_hi = sqGlide(352, 82, 2.00); _hi *= env(len(_hi), 0.012, 0.80, 1.20, 1.4)
save(J('выключение.wav'), mix([
    (0.00, stack([164, 328], 0.55, 0.008, 0.20, 0.36) * 0.65),
    (0.00, _lo * 0.95),
    (0.00, _hi * 0.55),
    (1.98, thunk(41, 1.05, 1.0, 0.20)),
], 3.10), 1800 * Q / 0.5)
