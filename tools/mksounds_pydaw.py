#!/usr/bin/env python3
# ЫвакОС - тема звуков "Ывак" и гимн, собранные в Resona Studio (бывший PyDAW).
# Каждый звук - настоящий проект .pydaw.json: его можно открыть в DAW и поправить.
# Все звуки держатся одного мотива ре-мажор (ре - фа-диез - ля - ре), с него же
# начинается гимн. Старая тема из tools/mksounds.py теперь "Ывак Legacy".
#
#   ~/pydaw/.venv/bin/python tools/mksounds_pydaw.py [папка pydaw] [выход звуков]
#   ONLY=готово,набросок ...   пересобрать только эти
#
# Пишет: sounds/*.wav (48 кГц, моно), проекты в <pydaw>/Projects/ЫвакОС/.
# Гимн системы - "yvak main march" (PbFC), sounds/anthem/гимн.opus, сделан вручную в
# Resona. Здесь остался только первый набросок, по ONLY=набросок -> anthem/набросок.opus.
import os
import subprocess
import sys
import wave
from pathlib import Path

import numpy as np
from scipy.signal import resample_poly

ROOT = Path(__file__).resolve().parents[1]
PYDAW = Path(sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser('~/pydaw')).resolve()
OUT = Path(sys.argv[2] if len(sys.argv) > 2 else ROOT / 'sounds').resolve()
sys.path.insert(0, str(PYDAW))
from model import Project, Note, Clip, SYNTH_PRESETS, synth_defaults  # noqa: E402
from engine import AudioEngine  # noqa: E402

PROJECTS = PYDAW / 'Projects' / 'ЫвакОС'
SR_DAW, SR_OS = 44100, 48000
# Громкость как у прежней темы: выравнивание по RMS, пик не выше 30%.
PEAK_CAP = 0.30
SILENCE = 10 ** (-45 / 20)

# Ноты мотива и аккорды ре-мажора.
D4, E4, Fs4, G4, A4, B4, Cs5, D5, E5, Fs5, G5, A5, D6 = 62, 64, 66, 67, 69, 71, 73, 74, 76, 78, 79, 81, 86
CHORDS = {
    'D': ([62, 66, 69], 38), 'G': ([59, 62, 67], 43), 'A': ([61, 64, 69], 33),
    'Bm': ([62, 66, 71], 35), 'Em': ([59, 64, 67], 40),
}
KICK, SNARE, CLAP, HAT, HAT_OPEN, TOM_LO, TOM_HI, CRASH = range(8)


def synth(**kw):
    d = synth_defaults()
    d.update(kw)
    return d


BELL = synth(wave='sine', sub=0.0, attack=0.002, decay=0.9, sustain=0.0, release=0.6)
SHIMMER = synth(wave='triangle', attack=0.002, decay=0.35, sustain=0.0, release=0.3)
BRASS = synth(wave='saw', unison=3, detune=0.10, attack=0.035, decay=0.3, sustain=0.75, release=0.22,
              f_on=True, f_cutoff=1700, f_res=1.1, f_amt=0.45, f_dec=0.28)
STRINGS = synth(wave='saw', unison=5, detune=0.22, attack=0.30, decay=0.4, sustain=0.85, release=0.7,
                f_on=True, f_cutoff=2600, f_res=0.8, f_amt=0.0)
HORNS = synth(wave='square', unison=2, detune=0.06, attack=0.02, decay=0.18, sustain=0.45, release=0.15,
              f_on=True, f_cutoff=1400, f_res=0.9, f_amt=0.2, f_dec=0.15)
BASS = synth(wave='saw', octave=0, attack=0.01, decay=0.25, sustain=0.6, release=0.2,
             f_on=True, f_cutoff=520, f_res=1.0, f_amt=0.3, f_dec=0.2)
PLUCK = dict(SYNTH_PRESETS['Плак'])
NOISE = synth(wave='noise', attack=0.004, decay=0.26, sustain=0.0, release=0.08,
              f_on=True, f_cutoff=700, f_res=2.0, f_amt=0.85, f_dec=0.18)


class Song:
    """Проект pydaw: дорожки по имени, ноты в долях, каждая партия одним клипом с нуля."""

    def __init__(self, name, bpm, bars):
        self.name, self.bars = name, bars
        self.pr = Project()
        self.pr.bpm = bpm
        self.pr.master_volume = 0.85
        self.parts = {}

    def track(self, key, kind, title, sound=None, vol=0.5, pan=0.0, reverb=None, lowcut=None, pads=None):
        t = self.pr.add_track(kind, title)
        t.volume, t.pan = vol, pan
        if sound is not None:
            t.synth = dict(sound)
        if reverb:
            t.fx['reverb'].update(on=True, size=reverb[0], mix=reverb[1])
        if lowcut:
            t.fx['lowcut'].update(on=True, cutoff=lowcut)
        for i, tweak in (pads or {}).items():
            t.pads[i].update(tweak)
        # add_track сам заводит пустой паттерн: заменяем его своим нужной длины.
        self.pr.patterns = [p for p in self.pr.patterns if p.track_id != t.id]
        p = self.pr.add_pattern(t.id, self.bars)
        p.name = title
        self.pr.clips.append(Clip(t.id, p.id, 0))
        self.parts[key] = p
        return t

    def note(self, key, pitch, beat, dur, vel=100):
        self.parts[key].notes.append(Note(pitch, round(beat, 5), dur, vel))

    def notes(self, key, seq, vel=100, shift=0.0):
        for pitch, beat, dur in seq:
            self.note(key, pitch, beat + shift, dur, vel)

    def chord(self, key, pitches, beat, dur, vel=90):
        for i, p in enumerate(pitches):
            self.note(key, p, beat + i * 0.006, dur, vel - i * 3)

    def render(self):
        PROJECTS.mkdir(parents=True, exist_ok=True)
        self.pr.save(str(PROJECTS / (self.name + '.pydaw.json')))
        tmp = PROJECTS / (self.name + '.render.wav')
        AudioEngine(self.pr).render_song_wav(str(tmp))
        with wave.open(str(tmp), 'rb') as w:
            ch, n = w.getnchannels(), w.getnframes()
            y = np.frombuffer(w.readframes(n), '<i2').astype(np.float64).reshape(-1, ch) / 32768.0
        tmp.unlink()
        return y


def trim(y, max_s=None):
    # Хвост рендера (2 с) срезаем по уровню -45 дБ и по длине звука, конец плавно гасим:
    # реверб длиннее нужного, системный звук не должен тянуться.
    peak = max(1e-9, float(np.max(np.abs(y))))
    loud = np.nonzero(np.max(np.abs(y), axis=1) > SILENCE * peak)[0]
    end = int(loud[-1]) + 1 if len(loud) else len(y)
    if max_s:
        end = min(end, int(SR_DAW * max_s))
    y = y[:end].copy()
    fade = min(len(y) // 3, int(SR_DAW * (0.03 if not max_s else min(0.6, max_s / 3))))
    y[-fade:] *= (np.linspace(1, 0, fade) ** 2)[:, None]
    return y


def to_os(y):
    return resample_poly(y, SR_OS // 300, SR_DAW // 300, axis=0)


def write_wav(path, y, channels):
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(SR_OS)
        w.writeframes((np.clip(y, -1, 1) * 32767).astype('<i2').tobytes())


def rms16(y):
    return float(np.sqrt(np.mean((y * 32767.0) ** 2)))


def save_sound(name, song, rms_target, max_s):
    y = to_os(trim(song.render(), max_s)).mean(axis=1)
    y /= max(1e-9, float(np.max(np.abs(y))))
    y *= min(PEAK_CAP, rms_target / max(1e-9, rms16(y)))
    write_wav(OUT / (name + '.wav'), y, 1)
    print('%-24s %5.2f с  пик %2.0f%%  rms %5.0f' % (name, len(y) / SR_OS, 100 * float(np.max(np.abs(y))), rms16(y)),
          flush=True)


# ── Звуки ──────────────────────────────────────────────────────────────────

def bells(s, reverb=(0.6, 0.28), vol=0.55):
    s.track('bell', 'synth', 'Колокол', BELL, vol, -0.1, reverb=reverb)
    s.track('shim', 'synth', 'Звон сверху', SHIMMER, vol * 0.35, 0.15, reverb=reverb)


def ring(s, seq, vel=100):
    s.notes('bell', seq, vel)
    s.notes('shim', [(p + 12, b, d) for p, b, d in seq], vel - 20)


def start():
    s = Song('Ывак - старт', 120, 1)
    bells(s)
    s.track('brass', 'synth', 'Медь', BRASS, 0.32, 0.0, reverb=(0.7, 0.3), lowcut=140)
    s.track('str', 'synth', 'Струнные', STRINGS, 0.22, 0.0, reverb=(0.8, 0.35), lowcut=180)
    s.track('dr', 'drums', 'Литавры', vol=0.5, reverb=(0.6, 0.2), pads={TOM_LO: dict(pitch=-5, decay=1.3)})
    ring(s, [(D5, 0, 0.3), (Fs5, 0.25, 0.3), (A5, 0.5, 0.3), (D6, 0.75, 1.6)])
    s.notes('brass', [(D4, 0, 0.25), (Fs4, 0.25, 0.25), (A4, 0.5, 0.25), (D5, 0.75, 1.3)], 92)
    s.chord('str', [D4, Fs4, A4], 0.75, 1.5, 80)
    s.note('dr', TOM_LO, 0.75, 0.5, 105)
    return s


def login():
    # Голова гимна: ре - фа-диез - ля - ре, и аккорд.
    s = Song('Ывак - вход', 112, 2)
    bells(s, vol=0.45)
    s.track('brass', 'synth', 'Медь', dict(BRASS, f_cutoff=2400), 0.38, 0.0, reverb=(0.75, 0.3), lowcut=150)
    s.track('str', 'synth', 'Струнные', STRINGS, 0.22, 0.0, reverb=(0.85, 0.38), lowcut=200)
    s.track('bass', 'synth', 'Бас', BASS, 0.16, 0.0, reverb=(0.5, 0.15))
    s.track('dr', 'drums', 'Литавры', vol=0.3, reverb=(0.7, 0.22),
            pads={TOM_LO: dict(pitch=-5, decay=1.4), CRASH: dict(gain=0.35, decay=1.2)})
    s.notes('brass', [(D4, 0, 0.7), (Fs4, 0.75, 0.25), (A4, 1, 1), (D5, 2, 2.6)], 96)
    s.chord('str', [D4, Fs4, A4, D5], 2, 2.6, 82)
    s.note('bass', 38, 0, 1.9, 90)
    s.note('bass', 38, 2, 2.6, 96)
    ring(s, [(D5, 2, 1), (Fs5, 2.5, 1), (A5, 3, 1.6)], 88)
    s.note('dr', TOM_LO, 0, 0.5, 90)
    s.note('dr', TOM_LO, 2, 0.5, 112)
    s.note('dr', CRASH, 2, 1, 70)
    return s


def shutdown():
    s = Song('Ывак - выключение', 100, 2)
    bells(s, reverb=(0.8, 0.35), vol=0.4)
    s.track('brass', 'synth', 'Медь', dict(BRASS, f_cutoff=1100), 0.3, 0.0, reverb=(0.8, 0.35), lowcut=110)
    s.track('str', 'synth', 'Струнные', dict(STRINGS, f_cutoff=1500), 0.24, 0.0, reverb=(0.9, 0.4), lowcut=100)
    s.track('dr', 'drums', 'Литавры', vol=0.45, reverb=(0.8, 0.3), pads={TOM_LO: dict(pitch=-7, decay=1.6)})
    s.notes('brass', [(D5, 0, 0.45), (A4, 0.5, 0.45), (Fs4, 1, 0.45), (D4, 1.5, 2.2)], 84)
    s.chord('str', [50, 57, 62, 66], 1.5, 2.3, 74)
    ring(s, [(A5, 0, 0.5), (Fs5, 0.5, 0.5), (D5, 1, 0.5), (D5 - 12, 1.5, 2)], 78)
    s.note('dr', TOM_LO, 1.5, 0.5, 92)
    return s


def done():
    s = Song('Ывак - готово', 120, 1)
    bells(s, reverb=(0.5, 0.2))
    ring(s, [(A5, 0, 0.25), (D6, 0.22, 0.7)], 100)
    return s


def notify():
    s = Song('Ывак - уведомление', 120, 1)
    bells(s, reverb=(0.5, 0.2))
    s.track('pluck', 'synth', 'Щипок', PLUCK, 0.3, 0.0, reverb=(0.4, 0.15))
    ring(s, [(Fs5, 0, 0.2), (A5, 0.2, 0.6)], 96)
    s.notes('pluck', [(D5, 0, 0.2), (Fs5, 0.2, 0.4)], 80)
    return s


def error():
    # Глухо и низко: ля - соль-диез, без колоколов.
    s = Song('Ывак - ошибка', 120, 1)
    s.track('horn', 'synth', 'Валторны', dict(HORNS, f_cutoff=1300), 0.5, 0.0, reverb=(0.4, 0.12), lowcut=180)
    s.track('pluck', 'synth', 'Щипок', PLUCK, 0.35, 0.0)
    s.notes('horn', [(69, 0, 0.22), (68, 0.28, 0.4)], 100)
    s.notes('pluck', [(57, 0, 0.22), (56, 0.28, 0.4)], 90)
    return s


def warn():
    s = Song('Ывак - внимание', 120, 1)
    bells(s, reverb=(0.45, 0.18))
    s.track('horn', 'synth', 'Валторны', HORNS, 0.3, 0.0, reverb=(0.4, 0.12), lowcut=120)
    ring(s, [(A5, 0, 0.22), (A5, 0.32, 0.45)], 100)
    s.notes('horn', [(57, 0, 0.22), (57, 0.32, 0.4)], 86)
    return s


def plucks(name, seq, vol=0.45):
    s = Song(name, 120, 1)
    s.track('pluck', 'synth', 'Щипок', dict(PLUCK, decay=0.12, release=0.06), vol, 0.0, reverb=(0.3, 0.1))
    s.notes('pluck', seq, 100)
    return s


def device(name, a, b):
    s = Song(name, 120, 1)
    bells(s, reverb=(0.45, 0.18), vol=0.5)
    s.track('pluck', 'synth', 'Щипок', PLUCK, 0.3, 0.0)
    ring(s, [(a, 0, 0.2), (b, 0.2, 0.5)], 94)
    s.notes('pluck', [(a - 12, 0, 0.2), (b - 12, 0.2, 0.4)], 80)
    return s


def trash():
    s = Song('Ывак - корзина', 120, 1)
    s.track('noise', 'synth', 'Шорох', NOISE, 0.5, 0.0, reverb=(0.3, 0.1))
    s.track('dr', 'drums', 'Удар', vol=0.45, pads={TOM_LO: dict(pitch=-3, decay=0.5)})
    s.note('noise', 72, 0, 0.35, 100)
    s.note('dr', TOM_LO, 0.42, 0.3, 90)
    return s


def shot():
    s = Song('Ывак - снимок', 120, 1)
    s.track('dr', 'drums', 'Затвор', vol=0.6, pads={CLAP: dict(pitch=5, decay=0.25), HAT: dict(pitch=-2, decay=0.4)})
    s.note('dr', CLAP, 0, 0.1, 100)
    s.note('dr', HAT, 0.14, 0.1, 110)
    return s


def click():
    s = Song('Ывак - клик', 120, 1)
    s.track('dr', 'drums', 'Щелчок', vol=0.6, pads={HAT: dict(pitch=7, decay=0.12)})
    s.note('dr', HAT, 0, 0.05, 110)
    return s


SOUNDS = [
    # имя файла, проект, громкость (RMS), предельная длина в секундах
    # вход.wav - "startupsound" (PbFC), свой микс из Resona; отсюда только по ONLY=вход.
    ('старт', start, 1500, 2.4), ('выключение', shutdown, 1700, 3.4),
    ('готово', done, 1300, 1.0), ('уведомление', notify, 1200, 0.9), ('ошибка', error, 1400, 0.7),
    ('внимание', warn, 1300, 0.9), ('устройство', lambda: device('Ывак - устройство', D5, A5), 1200, 0.9),
    ('устройство-ушло', lambda: device('Ывак - устройство ушло', A5, D5), 1200, 0.9),
    ('корзина', trash, 1100, 0.6), ('снимок', shot, 1100, 0.2), ('клик', click, 400, 0.03),
    ('окно-открыть', lambda: plucks('Ывак - окно открыть', [(A5, 0, 0.06), (D6, 0.07, 0.1)]), 520, 0.16),
    ('окно-закрыть', lambda: plucks('Ывак - окно закрыть', [(D6, 0, 0.06), (A5, 0.07, 0.1)]), 470, 0.16),
]


# ── Гимн ───────────────────────────────────────────────────────────────────
# 80 ударов в минуту, 4/4. Вступление 2 такта, A, B, C по 4, кода 2.
MELODY = [
    [(D4, 0, 1.5), (Fs4, 1.5, 0.5), (A4, 2, 2)],
    [(D5, 0, 2), (Cs5, 2, 1), (B4, 3, 1)],
    [(A4, 0, 1.5), (G4, 1.5, 0.5), (Fs4, 2, 1), (E4, 3, 1)],
    [(Fs4, 0, 3), (A4, 3, 1)],
    [(B4, 0, 1.5), (A4, 1.5, 0.5), (G4, 2, 1), (B4, 3, 1)],
    [(D5, 0, 2), (A4, 2, 2)],
    [(G4, 0, 1), (A4, 1, 1), (B4, 2, 1), (Cs5, 3, 1)],
    [(A4, 0, 3), (A4, 3, 1)],
    [(D5, 0, 1.5), (Fs5, 1.5, 0.5), (A5, 2, 2)],
    [(G5, 0, 1), (Fs5, 1, 1), (E5, 2, 1), (D5, 3, 1)],
    [(B4, 0, 1.5), (D5, 1.5, 0.5), (E5, 2, 1), (Cs5, 3, 1)],
    [(D5, 0, 4)],
]
HARMONY = ['D D', 'Bm Bm', 'G A', 'D D', 'Em Em', 'D D', 'G A', 'A A', 'D D', 'G Bm', 'Em A', 'D D']
INTRO, CODA = 2, 2


def anthem_intro(s):
    # Фанфара на литаврах: ре - ля.
    s.notes('lead', [(D4, 0, 0.75), (Fs4, 0.75, 0.25), (A4, 1, 1), (D5, 2, 2), (Cs5, 4, 1), (E5, 5, 1), (A4, 6, 2)], 92)
    s.chord('str', CHORDS['D'][0], 0, 4, 70)
    s.chord('str', CHORDS['A'][0], 4, 4, 74)
    s.note('bass', 38, 0, 4, 85)
    s.note('bass', 33, 4, 4, 88)
    s.note('dr', TOM_LO, 0, 0.5, 110)
    for i in range(16):
        s.note('dr', TOM_LO, 4 + i * 0.25, 0.2, 55 + i * 3)


def anthem_bar(s, bar, phrase, harm):
    at = (INTRO + bar) * 4
    climax = bar >= 8
    s.notes('lead', phrase, 104 if climax else 94, shift=at)
    if climax:
        s.notes('bell', [(p + 12, b, d) for p, b, d in phrase], 84, shift=at)
    for half, name in enumerate(harm.split()):
        pitches, root = CHORDS[name]
        b0 = at + half * 2
        s.chord('str', pitches, b0, 2, 78 if climax else 70)
        s.note('bass', root, b0, 0.9, 92)
        s.note('bass', root + 7 if root < 40 else root - 5, b0 + 1, 0.9, 84)
        if bar >= 4:
            # Марш: валторны на слабые доли.
            for k in (0.5, 1, 1.5) if half == 0 else (0, 0.5, 1, 1.5):
                s.chord('horn', pitches, b0 + k, 0.35, 72)
    s.note('dr', TOM_LO, at, 0.5, 108 if bar % 4 == 0 else 92)
    s.note('dr', TOM_HI, at + 2, 0.5, 80)
    if bar >= 4:
        for k in (1, 3, 3.5):
            s.note('dr', SNARE, at + k, 0.2, 70)
    if bar % 4 == 0 and bar >= 4:
        s.note('dr', CRASH, at, 1, 90)
    if bar == 7:
        for i in range(8):
            s.note('dr', SNARE, at + 2 + i * 0.25, 0.1, 60 + i * 6)


def anthem_coda(s):
    # Долгий ре-мажор, колокола и последний удар.
    at = (INTRO + len(MELODY)) * 4
    s.chord('str', [50, 57, 62, 66, 69, 74], at, 7, 86)
    s.chord('lead', [D4, Fs4, A4], at, 7, 92)
    s.notes('bell', [(D5, at, 1), (Fs5, at + 1, 1), (A5, at + 2, 1), (D6, at + 3, 4)], 86)
    s.note('bass', 26, at, 7, 96)
    s.note('dr', CRASH, at, 1, 100)
    for i in range(12):
        s.note('dr', TOM_LO, at + 4 + i * 0.25, 0.2, 60 + i * 4)
    s.note('dr', TOM_LO, at + 7, 0.5, 120)


def anthem():
    s = Song('Гимн ЫвакОС - набросок', 80, INTRO + len(MELODY) + CODA)
    s.track('lead', 'synth', 'Медь: мелодия', dict(BRASS, f_cutoff=2600), 0.36, 0.0, reverb=(0.8, 0.3), lowcut=160)
    s.track('horn', 'synth', 'Валторны', HORNS, 0.13, -0.25, reverb=(0.8, 0.3), lowcut=150)
    s.track('str', 'synth', 'Струнные', STRINGS, 0.16, 0.25, reverb=(0.9, 0.38), lowcut=220)
    s.track('bass', 'synth', 'Бас', BASS, 0.15, 0.0, reverb=(0.6, 0.15))
    s.track('bell', 'synth', 'Колокола', BELL, 0.2, 0.1, reverb=(0.8, 0.32))
    s.track('dr', 'drums', 'Литавры и малый', vol=0.3, reverb=(0.75, 0.22),
            pads={TOM_LO: dict(pitch=-5, decay=1.4), TOM_HI: dict(pitch=-8, decay=1.0),
                  SNARE: dict(gain=0.45, decay=0.5), CRASH: dict(gain=0.4, decay=1.4)})
    anthem_intro(s)
    for bar, (phrase, harm) in enumerate(zip(MELODY, HARMONY)):
        anthem_bar(s, bar, phrase, harm)
    anthem_coda(s)
    return s


def save_anthem():
    y = to_os(trim(anthem().render()))
    y *= 0.89 / max(1e-9, float(np.max(np.abs(y))))
    dst = OUT / 'anthem'
    dst.mkdir(parents=True, exist_ok=True)
    tmp = dst / 'набросок.wav'
    write_wav(tmp, y, 2)
    opus = dst / 'набросок.opus'
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-i', str(tmp),
                    '-c:a', 'libopus', '-b:a', '112k', '-metadata', 'title=Гимн ЫвакОС',
                    '-metadata', 'artist=Philipbox', str(opus)], check=True)
    tmp.unlink()
    print('%-24s %5.1f с  %d КиБ' % ('набросок.opus', len(y) / SR_OS, opus.stat().st_size // 1024), flush=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    only = set(os.environ.get('ONLY', '').split(',')) - {''}
    for name, make, rms, max_s in SOUNDS:
        if not only or name in only:
            save_sound(name, make(), rms, max_s)
    if 'вход' in only:
        save_sound('вход', login(), 1800, 3.4)
    if 'набросок' in only:
        save_anthem()


if __name__ == '__main__':
    main()
