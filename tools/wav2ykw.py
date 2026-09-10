#!/usr/bin/env python3
# ЫвакОС - конвертер звука WAV -> внутренний формат "YKW1".
#
# Ядру нельзя давать что попало: разбирать заголовки WAV, пересчитывать частоту
# и сводить каналы прямо в ядре - это лишний код там, где его сложнее всего
# отлаживать. Поэтому всю грязную работу делаем здесь, а ядро получает готовый
# поток ровно того формата, в котором работает микшер.
#
# Только стандартная библиотека (wave + array). Namely без audioop: его выпилили
# из Python 3.13, и полагаться на сторонний пакет в системе сборки не хочется.
#
# Формат YKW1:
#   'Y' 'K' 'W' '1'      (4 байта magic)
#   u32 frames           (число кадров, little-endian)
#   u32 rate             (частота, всегда RATE)
#   u16 channels         (всегда 2)
#   u16 reserved
#   frames * 2 * int16le (переплетённое стерео)
#
# Использование:
#   python3 tools/wav2ykw.py вход.wav выход.ykw
import sys
import wave
from array import array

RATE = 48000          # должно совпадать с audio::RATE в ядре
CHANNELS = 2
MAX_SECONDS = 10      # защита от случайно положенного часового трека


def fail(msg):
    print("wav2ykw: " + msg, file=sys.stderr)
    return 1


def to_int16(data, width, nch, frames):
    """Любую разрядность -> список int16 по каналам, переплетённый."""
    n = frames * nch
    if width == 2:
        a = array("h")
        a.frombytes(data[: n * 2])
        if sys.byteorder == "big":
            a.byteswap()
        return a
    out = array("h", bytes(n * 2))
    if width == 1:
        # 8-битный WAV беззнаковый, середина - 128
        for i in range(n):
            out[i] = (data[i] - 128) << 8
    elif width == 3:
        for i in range(n):
            b = data[i * 3: i * 3 + 3]
            v = b[0] | (b[1] << 8) | (b[2] << 16)
            if v & 0x800000:
                v -= 1 << 24
            out[i] = v >> 8
    elif width == 4:
        for i in range(n):
            b = data[i * 4: i * 4 + 4]
            v = b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24)
            if v & 0x80000000:
                v -= 1 << 32
            out[i] = v >> 16
    return out


def main():
    if len(sys.argv) < 3:
        return fail("использование: wav2ykw.py <вход.wav> <выход.ykw>")
    src, dst = sys.argv[1], sys.argv[2]

    try:
        w = wave.open(src, "rb")
    except (wave.Error, EOFError) as e:
        # Самая частая причина - файл сохранён со сжатием (MP3 внутри .wav и т.п.).
        return fail("%s: не читается как несжатый WAV (%s). Пересохрани как PCM 16 бит." % (src, e))

    with w:
        nch, width, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        if width not in (1, 2, 3, 4):
            return fail("%s: разрядность %d бит не поддерживается" % (src, width * 8))
        if nch not in (1, 2):
            return fail("%s: %d каналов; нужен моно или стерео" % (src, nch))
        if frames == 0:
            return fail("%s: пустой файл" % src)
        if frames / float(rate) > MAX_SECONDS:
            return fail("%s: длиннее %d с - это системный звук, а не трек" % (src, MAX_SECONDS))
        raw = w.readframes(frames)

    src_s = to_int16(raw, width, nch, frames)

    # Пересчёт частоты линейной интерполяцией + разведение в стерео за один проход.
    out_frames = max(1, int(frames * RATE / rate))
    out = array("h", bytes(out_frames * CHANNELS * 2))
    step = frames / float(out_frames)
    for i in range(out_frames):
        pos = i * step
        i0 = int(pos)
        i1 = i0 + 1 if i0 + 1 < frames else i0
        t = pos - i0
        for c in range(CHANNELS):
            sc = c if nch == 2 else 0          # моно -> в оба канала
            a = src_s[i0 * nch + sc]
            b = src_s[i1 * nch + sc]
            v = int(a + (b - a) * t)
            if v > 32767:
                v = 32767
            elif v < -32768:
                v = -32768
            out[i * CHANNELS + c] = v

    if sys.byteorder == "big":
        out.byteswap()

    hdr = bytearray(b"YKW1")
    hdr += out_frames.to_bytes(4, "little")
    hdr += RATE.to_bytes(4, "little")
    hdr += CHANNELS.to_bytes(2, "little")
    hdr += (0).to_bytes(2, "little")

    with open(dst, "wb") as f:
        f.write(bytes(hdr))
        f.write(out.tobytes())

    print("%s -> %s  (%.2f с, %d Гц стерео, %d байт)"
          % (src, dst, out_frames / float(RATE), RATE, len(hdr) + out_frames * 4))
    return 0


if __name__ == "__main__":
    sys.exit(main())
