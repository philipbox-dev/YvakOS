#!/usr/bin/env python3
"""Ресурсы новогоднего отсчёта: kernel/assets/newyear.bin.

gennewyear.py ШРИФТ.ttf ТРЕК.mp3
Внутри: поля расстояний цифр и букв, два логотипа со светлым контуром, карта ударов трека.
"""
import struct, subprocess, sys, os
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
from scipy import ndimage as nd

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FONT, TRACK = sys.argv[1:3]
DROP = 34.53                      # вступление баса: полночь

def field(mask, down, spread):    # 128 - граница, spread - пикселей готовой картинки до края шкалы
    d = nd.distance_transform_edt(mask) - nd.distance_transform_edt(~mask)
    h, w = mask.shape
    d = d[:h // down * down, :w // down * down].reshape(h // down, down, w // down, down).mean((1, 3)) / down
    return np.clip(128 + d * 127 / spread, 0, 255).astype(np.uint8)

# --- цифры: рубленые, как буквы на вывеске ---
S = 6                                                     # запас точности
U = 24 * S                                                # клетка
SEG = {'0': 'abcdef', '1': 'bc', '2': 'abged', '3': 'abgcd', '4': 'fgbc', '5': 'afgcd', '6': 'afgedc', '7': 'abc', '8': 'abcdefg', '9': 'abcdfg'}
GW, GH, PAD, T = 6, 9, 1.5, 2
def digit(ch):
    im = np.zeros((int((GH + PAD * 2) * U), int((GW + PAD * 2) * U)), bool)
    def box(x0, y0, x1, y1): im[int((PAD + y0) * U):int((PAD + y1) * U), int((PAD + x0) * U):int((PAD + x1) * U)] = True
    m = (GH - T) / 2
    if ch == ':':
        box(2, 1.6, 4, 3.6); box(2, 5.4, 4, 7.4)
    elif ch == '1':
        box(2.4, 0, 4.4, GH); box(1.1, 0, 3, 1.7)
    else:
        for s in SEG[ch]:
            {'a': lambda: box(0, 0, GW, T), 'b': lambda: box(GW - T, 0, GW, m + T), 'c': lambda: box(GW - T, m, GW, GH), 'd': lambda: box(0, GH - T, GW, GH),
             'e': lambda: box(0, m, T, GH), 'f': lambda: box(0, 0, T, m + T), 'g': lambda: box(0, m, GW, m + T)}[s]()
    # Срезаем углы: размыкание восьмиугольником, как у букв логотипа.
    r = int(0.62 * U); f = 8                              # считаем на уменьшенной, восьмиугольник большой
    small = im[::f, ::f]; r //= f
    y, x = np.mgrid[-r:r + 1, -r:r + 1]
    cut = nd.binary_opening(small, (abs(x) + abs(y)) <= r)
    big = nd.zoom(cut.astype(np.float32), f, order=1)[:im.shape[0], :im.shape[1]] > .5
    big = np.pad(big, ((0, im.shape[0] - big.shape[0]), (0, im.shape[1] - big.shape[1])))
    return big & im
DSPREAD = 30
digits = [field(digit(c), S, DSPREAD) for c in '0123456789:']
dh, dw = digits[0].shape
print('цифры', dw, dh)

# --- буквы ---
CH = sorted(set(' !"#$%&\'()*+,-./0123456789:;<=>?@«»' + 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz' + 'АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдеёжзийклмнопрстуфхцчшщъыьэюя'))
EM, K, TS, TP = 44, 6, 7, 7
f = ImageFont.truetype(FONT, EM * K); f.set_variation_by_axes([700])
asc = int(f.getmetrics()[0] / K) + 1
glyphs, blob = [], bytearray()
for c in CH:
    box = f.getbbox(c); adv = f.getlength(c) / K
    if c == ' ': glyphs.append((ord(c), adv, 0, 0, 0, 0, 0)); continue
    x0, y0 = box[0] // K - TP, box[1] // K - TP; w, h = (box[2] + K - 1) // K + TP - x0, (box[3] + K - 1) // K + TP - y0
    im = Image.new('L', (w * K, h * K)); ImageDraw.Draw(im).text((-x0 * K, -y0 * K), c, 255, f)
    fl = field(np.array(im) > 127, K, TS)
    glyphs.append((ord(c), adv, x0, y0, w, h, len(blob))); blob += fl.tobytes()
print('буквы', len(glyphs), len(blob))

# --- логотипы ---
def logo(name, width):
    im = Image.open(os.path.join(ROOT, 'images', name)).convert('RGBA'); im = im.crop(im.split()[3].point(lambda v: 255 if v > 120 else 0).getbbox())
    h = round(im.height * width / im.width); im = im.resize((width, h), Image.LANCZOS)
    rim = max(4, width // 110); pad = rim + 4
    full = Image.new('RGBA', (width + pad * 2, h + pad * 2)); full.paste(im, (pad, pad))
    a = np.array(full.split()[3]) > 100
    d = nd.distance_transform_edt(~a)
    edge = np.clip(rim + .5 - d, 0, 1)
    px = np.array(full).astype(np.float32); al = px[..., 3:] / 255
    # Чуть светлее, чем на бумаге: вокруг ночь.
    rgb = np.clip(px[..., :3] * 1.22 + 8, 0, 255)
    cream = np.array([251, 247, 238], np.float32)
    out = rgb * al + cream * edge[..., None] * (1 - al); ao = al[..., 0] + edge * (1 - al[..., 0])
    res = np.zeros(full.size[::-1] + (4,), np.uint8)
    res[..., 0], res[..., 1], res[..., 2], res[..., 3] = out[..., 2], out[..., 1], out[..., 0], np.clip(ao * 255, 0, 255)   # BGRA, уже умножено на альфу
    print(name, res.shape); return res
los = [logo('yvakOS.png', 820), logo('yvakinc.png', 620)]

# --- трек ---
SR, HZ = 22050, 50
x = np.frombuffer(subprocess.run(['ffmpeg', '-v', 'error', '-i', TRACK, '-ac', '1', '-ar', str(SR), '-f', 'f32le', '-'], stdout=subprocess.PIPE, check=True).stdout, '<f4')
W = 1024; hop = SR // HZ; pad = np.concatenate([np.zeros(W // 2, 'f4'), x, np.zeros(W, 'f4')])
F = np.abs(np.fft.rfft(np.stack([pad[i * hop:i * hop + W] * np.hanning(W) for i in range(len(x) // hop)]), axis=1)); fr = np.fft.rfftfreq(W, 1 / SR)
env = []
for lo, hi in ((20, 140), (250, 2500), (4000, 11000)):
    e = np.log1p(F[:, (fr >= lo) & (fr < hi)].sum(1)); a, b = np.percentile(e, 15), np.percentile(e, 99.5); env.append(np.clip((e - a) / (b - a), 0, 1) ** 1.6 * 255)
env = np.stack(env, 1).astype(np.uint8)
low = np.log1p(F[:, fr < 140].sum(1)); fl = np.maximum(low[2:] - low[:-2], 0); fl = np.concatenate([[0], fl, [0]])
kicks = []
for i in range(2, len(fl) - 2):
    if fl[i] == fl[i - 2:i + 3].max() and fl[i] > 1.0 and low[min(i + 1, len(low) - 1)] > np.percentile(low, 60) and (not kicks or i - kicks[-1] > 10): kicks.append(i)
k = np.array(kicks) / HZ
print('ударов', len(k), 'у полночи', [round(float(v - DROP), 2) for v in k if abs(v - DROP) < 5])

out = bytearray(b'YNY1')
sec = [b''.join(d.tobytes() for d in digits), b''.join(struct.pack('<IfhhhhI', *g) for g in glyphs), bytes(blob), los[0].tobytes(), los[1].tobytes(), env.tobytes(), struct.pack(f'<{len(k)}f', *[float(v - DROP) for v in k])]
nums = [dw, dh, DSPREAD, len(glyphs), EM, asc, TS, los[0].shape[1], los[0].shape[0], los[1].shape[1], los[1].shape[0], len(env), HZ, len(k)]
out += struct.pack('<14i', *nums) + struct.pack('<f', DROP)
at = len(out) + 4 * len(sec)
for s in sec: out += struct.pack('<I', at); at += (len(s) + 15) & ~15
for s in sec: out += s + b'\0' * (-len(s) & 15)
open(os.path.join(ROOT, 'kernel/assets/newyear.bin'), 'wb').write(out); print('всего', len(out))
if os.environ.get('SHOW'):
    Image.fromarray(np.hstack(digits)).save(os.environ['SHOW'])
