#!/usr/bin/env python3
# Прошивальщик ЫвакОС на GTK4: исполнение "Индустриальный брутализм".
# Старый flash.py на Tk под Wayland рисует пустое окно, поэтому тут живой
# приборный пульт: кассеты флешек с серийниками, селектор режима, телеметрия
# с осциллографом скорости, сборка свежего образа и запись через pkexec
# (tools/flash_write.py). Все проверки цели остаются в помощнике: окну root не доверяет.
import json
import os
import subprocess
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gio, GLib, Gtk  # noqa: E402

try:
    gi.require_foreign("cairo")
    HAS_CAIRO = True
except (ImportError, TypeError):
    HAS_CAIRO = False

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HELPER = os.path.join(ROOT, "tools", "flash_write.py")
LOGO = os.path.join(ROOT, "images", "logo.png")
# Профили совпадают с PROFILES в Makefile. У каждого профиля свой ESP- и
# полный USB-образ, поэтому выбор здесь действительно меняет то, что будет
# собрано и записано на накопитель.
PROFILES = (
    ("full", "ЫвакОС", "Полная сборка: рабочий стол и все приложения"),
    ("aurora", "ЫвакОС Aurora", "Северное сияние, стекло и музыка"),
    ("zen", "ЫвакОС Zen", "Тихий рабочий стол у воды"),
    ("text", "ЫвакОС Текст", "Только текстовый режим для терминала"),
    ("legkaya", "ЫвакОС Лёгкая", "Облегчённая сборка для слабых машин"),
    ("yvak95", "Ывак-95", "Интерфейс в стиле ЭВМ 1995 года"),
    ("mostech", "ЫвакОС Доска", "Сборка для уроков и интерактивной доски"),
    ("kruzhok", "ЫвакОС Кружок", "Сборка кружка информатики с Python"),
    ("radio", "Радиоточка", "Медиацентр для музыки, кино и радио"),
    ("razum", "ЫвакОС Разум", "Сборка для языковой модели"),
    ("tablo", "Табло", "Одна страница на весь экран"),
)
PROFILE_INFO = {key: (title, desc) for key, title, desc in PROFILES}
SYSTEM_MOUNTS = ("/", "/boot", "/boot/efi", "/home", "/usr")
REFRESH_S = 2
SPEED_WINDOW = 3.0
WAVE_LEN = 72

# Этапы: ключ, штамп в матрице реле, доля общей шкалы.
STAGES = [
    ("build", "СБОРКА ОБРАЗА", 0.05),
    ("unmount", "ОТКЛЮЧЕНИЕ РАЗДЕЛОВ", 0.01),
    ("write", "ЗАПИСЬ НА НОСИТЕЛЬ", 0.70),
    ("sync", "СБРОС БУФЕРОВ КЭША", 0.03),
    ("verify", "КОНТРОЛЬНАЯ СВЕРКА", 0.20),
    ("eject", "ОТКЛЮЧЕНИЕ ПИТАНИЯ", 0.01),
]

BADGES = {
    "wait": "ОЖИД",
    "run": "РАБОТА",
    "ok": "НОРМА",
    "fail": "СБОЙ",
    "skip": "ПРОП",
}

CSS = """
* {
    border-radius: 0px;
}

window.yvak, window.yvak-modal {
    background-color: #ded6c6;
    color: #121c24;
    font-family: "Roboto Condensed", "Ubuntu Condensed", "PT Sans Narrow", "DejaVu Sans Condensed", sans-serif;
}

window.yvak-modal {
    border: 3px solid #121c24;
}

/* ---------- ШИЛЬДИК ШАПКИ ---------- */
.chassis-top {
    background-color: #121c24;
    color: #efe8d8;
    border-bottom: 3px solid #121c24;
}
.brand-seal {
    background-color: #c42b1c;
    color: #f7f1e6;
    padding: 12px 16px;
    border-right: 3px solid #0b1117;
}
.seal-fallback {
    font-family: monospace;
    font-size: 24px;
    font-weight: 900;
    letter-spacing: 2px;
    border: 2px solid #f7f1e6;
    padding: 6px 10px;
}
.title-plate {
    padding: 10px 18px;
}
.kicker {
    font-family: monospace;
    font-size: 10px;
    font-weight: 700;
    letter-spacing: 2px;
    color: #e09b22;
}
.main-title {
    font-size: 28px;
    font-weight: 900;
    letter-spacing: 3px;
    color: #f5efe2;
}
.stamp-box {
    background-color: #0b1117;
    border-left: 2px solid #263645;
    padding: 10px 16px;
}
.stamp-line {
    font-family: monospace;
    font-size: 11px;
    color: #c7d0d8;
    font-feature-settings: "tnum";
}
.stamp-warn {
    font-family: monospace;
    font-size: 11px;
    font-weight: 700;
    color: #e09b22;
}

/* ---------- СИГНАЛЬНЫЕ ПОЛОСЫ ---------- */
.hazard-stripe {
    background-image: repeating-linear-gradient(
        -45deg,
        #121c24 0px,
        #121c24 12px,
        #e09b22 12px,
        #e09b22 24px
    );
    min-height: 9px;
    border-bottom: 2px solid #121c24;
}
.hazard-danger {
    background-image: repeating-linear-gradient(
        -45deg,
        #121c24 0px,
        #121c24 12px,
        #c42b1c 12px,
        #c42b1c 24px
    );
    min-height: 12px;
    border-bottom: 3px solid #121c24;
}

/* ---------- ЗАГОЛОВКИ СЕКЦИЙ ---------- */
.sec-bar {
    margin-top: 2px;
}
.sec-idx {
    background-color: #121c24;
    color: #e09b22;
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    padding: 2px 7px;
}
.sec-title {
    font-size: 13px;
    font-weight: 900;
    letter-spacing: 2px;
    color: #121c24;
}
.sec-count {
    background-color: #cfc6b4;
    border: 1px solid #121c24;
    color: #121c24;
    font-family: monospace;
    font-size: 10px;
    font-weight: 700;
    padding: 1px 6px;
    font-feature-settings: "tnum";
}

/* ---------- МИКРО-КНОПКИ ИНСТРУМЕНТОВ ---------- */
button.tool-btn {
    background-image: none;
    background-color: #ebe4d6;
    color: #121c24;
    border: 2px solid #121c24;
    padding: 1px 8px;
    font-family: monospace;
    font-size: 10px;
    font-weight: 800;
    letter-spacing: 1px;
    box-shadow: 2px 2px 0px #121c24;
}
button.tool-btn:hover {
    background-color: #f7f2e7;
}
button.tool-btn:active {
    transform: translate(1px, 1px);
    box-shadow: 1px 1px 0px #121c24;
}
button.tool-btn:disabled {
    opacity: 0.45;
    box-shadow: none;
}

/* ---------- ПЛИТЫ И КАССЕТЫ НОСИТЕЛЕЙ ---------- */
.plate {
    background-color: #ebe4d6;
    border: 2px solid #121c24;
    box-shadow: 4px 4px 0px #121c24;
    padding: 10px 12px;
}
.bay-empty {
    background-color: #d2c9b7;
    border: 2px dashed #536370;
    padding: 18px 14px;
}
.bay-empty-title {
    font-family: monospace;
    font-size: 12px;
    font-weight: 800;
    color: #121c24;
    letter-spacing: 1px;
}
.bay-empty-sub {
    font-size: 12px;
    color: #465663;
}

button.drive {
    background-image: none;
    background-color: #ebe4d6;
    color: #121c24;
    border: 2px solid #121c24;
    padding: 8px 12px;
    box-shadow: 3px 3px 0px #121c24;
}
button.drive:hover {
    background-color: #f3ede1;
}
button.drive:checked {
    background-color: #fbf6ec;
    border-color: #121c24;
    box-shadow: inset 8px 0px 0px #c42b1c, 4px 4px 0px #121c24;
}
.slot-code {
    background-color: #121c24;
    color: #efe8d8;
    font-family: monospace;
    font-size: 10px;
    font-weight: 800;
    padding: 1px 5px;
}
button.drive:checked .slot-code {
    background-color: #c42b1c;
    color: #ffffff;
}
.drive-name {
    font-size: 16px;
    font-weight: 900;
    letter-spacing: 0.5px;
}
.drive-spec {
    font-family: monospace;
    font-size: 11px;
    color: #384957;
    font-feature-settings: "tnum";
}

/* ---------- КЛЕЙМА И ТЕГИ ---------- */
.tag {
    background-color: #121c24;
    color: #efe8d8;
    font-family: monospace;
    font-size: 10px;
    font-weight: 800;
    letter-spacing: 1px;
    padding: 1px 6px;
}
.tag.ok {
    background-color: #1f7a44;
    color: #f5efe2;
}
.tag.warn {
    background-color: #e09b22;
    color: #121c24;
}
.tag.danger {
    background-color: #c42b1c;
    color: #f7f1e6;
}
.tag.muted {
    background-color: #b8af9e;
    color: #2b3945;
}

/* ---------- СЕЛЕКТОРНЫЕ ПЛИТЫ РЕЖИМОВ ---------- */
button.mode-card {
    background-image: none;
    background-color: #ebe4d6;
    color: #121c24;
    border: 2px solid #121c24;
    padding: 8px 12px;
    box-shadow: 3px 3px 0px #121c24;
}
button.mode-card:hover {
    background-color: #f3ede1;
}
button.mode-card:checked {
    background-color: #fbf6ec;
    box-shadow: inset 8px 0px 0px #121c24, 3px 3px 0px #121c24;
}
button.mode-card.danger-mode:checked {
    box-shadow: inset 8px 0px 0px #c42b1c, 3px 3px 0px #121c24;
}
button.mode-card:disabled {
    background-color: #d4ccb9;
    color: #65727d;
    box-shadow: none;
    border-color: #79848c;
}
.mode-title {
    font-size: 14px;
    font-weight: 900;
    letter-spacing: 1px;
}
.mode-sub {
    font-size: 12px;
    color: #3e4f5c;
}

/* ---------- ТУМБЛЕРЫ / ЧЕКБОКСЫ ---------- */
checkbutton {
    color: #121c24;
    font-size: 13px;
    font-weight: 700;
}
checkbutton check {
    background-image: none;
    background-color: #fbf6ec;
    border: 2px solid #121c24;
    color: #c42b1c;
    min-width: 16px;
    min-height: 16px;
    margin-right: 6px;
    box-shadow: 2px 2px 0px #121c24;
}
checkbutton check:checked {
    background-color: #c42b1c;
    color: #fbf6ec;
}
checkbutton:disabled {
    opacity: 0.45;
}

/* ---------- ПУСКОВОЙ АГРЕГАТ ---------- */
.actuator-collar {
    background-image: repeating-linear-gradient(
        -45deg,
        #121c24 0px,
        #121c24 10px,
        #e09b22 10px,
        #e09b22 20px
    );
    border: 2px solid #121c24;
    padding: 5px;
    box-shadow: 4px 4px 0px #121c24;
}
.actuator-collar.locked {
    background-image: repeating-linear-gradient(
        -45deg,
        #53606b 0px,
        #53606b 10px,
        #beb5a4 10px,
        #beb5a4 20px
    );
    box-shadow: 2px 2px 0px #53606b;
}
.arm-bar {
    background-color: #121c24;
    color: #e09b22;
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    padding: 4px 8px;
    letter-spacing: 1px;
}
button.go {
    background-image: none;
    background-color: #c42b1c;
    color: #fbf6ec;
    font-size: 20px;
    font-weight: 900;
    letter-spacing: 3px;
    padding: 12px 20px;
    border: 2px solid #121c24;
}
button.go:hover {
    background-color: #d63322;
}
button.go:active {
    background-color: #a82215;
    transform: translate(2px, 2px);
}
button.go:disabled {
    background-color: #8b8375;
    color: #d6cfc0;
    border-color: #4c5863;
}

/* ---------- ПРИБОРНЫЙ ЭКРАН ТЕЛЕМЕТРИИ (VFD) ---------- */
.vfd-housing {
    background-color: #0d141b;
    color: #efe8d8;
    border: 3px solid #121c24;
    box-shadow: 4px 4px 0px #121c24;
    padding: 10px 14px;
}
.vfd-state {
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    letter-spacing: 1.5px;
    color: #8fa1b3;
}
.vfd-state.run { color: #f0a824; }
.vfd-state.ok  { color: #2cc46b; }
.vfd-state.fail { color: #f24838; }

.vfd-clock {
    font-family: monospace;
    font-size: 12px;
    font-weight: 800;
    color: #e09b22;
    background-color: #16222e;
    border: 1px solid #2d4052;
    padding: 1px 8px;
    font-feature-settings: "tnum";
}
.vfd-pct {
    font-family: monospace;
    font-size: 42px;
    font-weight: 900;
    color: #f5efe2;
    letter-spacing: 1px;
    font-feature-settings: "tnum";
}
.vfd-pct.run  { color: #f0a824; }
.vfd-pct.ok   { color: #2cc46b; }
.vfd-pct.fail { color: #f24838; }

.vfd-metric-lbl {
    font-family: monospace;
    font-size: 10px;
    color: #6f8496;
    letter-spacing: 1px;
}
.vfd-metric-val {
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    color: #dce4ec;
    font-feature-settings: "tnum";
}

progressbar.fallback-bar > trough {
    background-color: #080c10;
    min-height: 16px;
    border: 1px solid #2d4052;
    padding: 2px;
}
progressbar.fallback-bar > trough > progress {
    background-color: #c42b1c;
    background-image: repeating-linear-gradient(
        -45deg,
        #c42b1c 0px,
        #c42b1c 10px,
        #e09b22 10px,
        #e09b22 20px
    );
    min-height: 16px;
}

/* ---------- РЕЛЕЙНАЯ МАТРИЦА ЭТАПОВ ---------- */
.relay-box {
    background-color: #ebe4d6;
    border: 2px solid #121c24;
    box-shadow: 4px 4px 0px #121c24;
    padding: 6px 10px;
}
.relay-row {
    padding: 3px 2px;
    border-bottom: 1px solid #cfc6b4;
}
.relay-row.last {
    border-bottom: none;
}
.relay-num {
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    color: #5b6b78;
    font-feature-settings: "tnum";
}
.relay-lamp {
    font-family: monospace;
    font-size: 10px;
    font-weight: 900;
    letter-spacing: 1px;
    padding: 1px 6px;
    min-width: 54px;
    background-color: #d4ccb9;
    color: #465663;
    border: 1px solid #121c24;
}
.relay-lamp.run {
    background-color: #e09b22;
    color: #121c24;
}
.relay-lamp.ok {
    background-color: #1f7a44;
    color: #f5efe2;
}
.relay-lamp.fail {
    background-color: #c42b1c;
    color: #fbf6ec;
}
.relay-lamp.skip {
    background-color: #c7bfb0;
    color: #6d7882;
    border-color: #7c8791;
}
.relay-name {
    font-size: 13px;
    font-weight: 800;
    letter-spacing: 0.8px;
    color: #121c24;
}
.relay-name.run  { color: #b02214; font-weight: 900; }
.relay-name.ok   { color: #165e33; }
.relay-name.fail { color: #c42b1c; font-weight: 900; }
.relay-name.skip { color: #75808a; }

.relay-note {
    font-family: monospace;
    font-size: 11px;
    color: #384957;
    font-feature-settings: "tnum";
}

/* ---------- ТАБЛО ВЕРДИКТА ---------- */
.verdict {
    font-size: 14px;
    font-weight: 900;
    letter-spacing: 1px;
    padding: 8px 12px;
    border: 2px solid #121c24;
    box-shadow: 4px 4px 0px #121c24;
}
.verdict.ok {
    background-color: #1f7a44;
    color: #fbf6ec;
}
.verdict.fail {
    background-color: #c42b1c;
    color: #fbf6ec;
}

/* ---------- ТЕРМИНАЛ ЖУРНАЛА ---------- */
.tty-frame {
    border: 2px solid #121c24;
    box-shadow: 4px 4px 0px #121c24;
    background-color: #0b1016;
}
.tty-head {
    background-color: #121c24;
    color: #efe8d8;
    padding: 4px 8px;
    border-bottom: 2px solid #263645;
}
.tty-title {
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    letter-spacing: 1px;
    color: #e09b22;
}
textview.log, textview.log text {
    background-color: #0b1016;
    color: #ced8e0;
    font-family: monospace;
    font-size: 11px;
}

/* ---------- МОДАЛЬНОЕ ОКНО АВАРИЙНОГО ПОДТВЕРЖДЕНИЯ ---------- */
.modal-head {
    background-color: #121c24;
    color: #fbf6ec;
    padding: 10px 16px;
}
.modal-title {
    font-size: 18px;
    font-weight: 900;
    letter-spacing: 2px;
    color: #f24838;
}
.spec-table {
    background-color: #ebe4d6;
    border: 2px solid #121c24;
    padding: 8px 12px;
}
.spec-k {
    font-family: monospace;
    font-size: 11px;
    font-weight: 800;
    color: #4c5d6b;
}
.spec-v {
    font-family: monospace;
    font-size: 12px;
    font-weight: 900;
    color: #121c24;
}
button.modal-cancel {
    background-image: none;
    background-color: #ebe4d6;
    color: #121c24;
    border: 2px solid #121c24;
    padding: 8px 18px;
    font-size: 14px;
    font-weight: 900;
    letter-spacing: 1.5px;
    box-shadow: 3px 3px 0px #121c24;
}
button.modal-cancel:hover {
    background-color: #f7f2e7;
}
button.modal-danger {
    background-image: none;
    background-color: #c42b1c;
    color: #fbf6ec;
    border: 2px solid #121c24;
    padding: 8px 18px;
    font-size: 14px;
    font-weight: 900;
    letter-spacing: 1.5px;
    box-shadow: 3px 3px 0px #121c24;
}
button.modal-danger:hover {
    background-color: #d93525;
}

/* ---------- СТРОГИЕ КВАДРАТНЫЕ СКРОЛЛБАРЫ ---------- */
scrollbar {
    background-color: #cfc6b4;
    border-left: 1px solid #121c24;
}
scrollbar range trough {
    background-color: #cfc6b4;
}
scrollbar range trough slider {
    background-color: #121c24;
    min-width: 8px;
    min-height: 24px;
}
scrollbar range trough slider:hover {
    background-color: #c42b1c;
}
"""


@dataclass(frozen=True)
class Drive:
    path: str
    name: str
    size: int
    serial: str
    tran: str
    parts: int
    mounted: tuple
    yvak: bool


def human(n):
    for unit, k in (("ГБ", 1 << 30), ("МБ", 1 << 20), ("КБ", 1 << 10)):
        if n >= k:
            return f"{n / k:.1f} {unit}".replace(".", ",")
    return f"{int(n)} Б"


def clock(sec):
    sec = max(0, int(sec))
    return f"{sec // 60:02d}:{sec % 60:02d}"


def list_drives():
    """Только съёмные диски, и ни одного, на котором живёт сама система."""
    cols = "NAME,PATH,SIZE,MODEL,VENDOR,SERIAL,TRAN,RM,HOTPLUG,TYPE,MOUNTPOINTS,PARTLABEL"
    try:
        out = subprocess.run(
            ["lsblk", "-J", "-b", "-o", cols],
            capture_output=True,
            text=True,
            timeout=5,
            check=True,
        ).stdout
        devs = json.loads(out)["blockdevices"]
    except (OSError, subprocess.SubprocessError, ValueError, KeyError):
        return []
    drives = []
    for d in devs:
        if d.get("type") != "disk" or not d.get("size"):
            continue
        if not (d.get("rm") or d.get("hotplug") or d.get("tran") == "usb"):
            continue
        parts = d.get("children") or []
        nodes = [d] + parts
        mounts = [m for p in nodes for m in (p.get("mountpoints") or []) if m]
        if any(m in SYSTEM_MOUNTS for m in mounts):
            continue
        labels = [p.get("partlabel") for p in parts]
        name = " ".join(x.strip() for x in (d.get("vendor"), d.get("model")) if x and x.strip())
        drives.append(
            Drive(
                path=d["path"],
                name=name or d["name"],
                size=int(d["size"]),
                serial=(d.get("serial") or "").strip(),
                tran=(d.get("tran") or "usb").strip().upper(),
                parts=len(parts),
                mounted=tuple(p["path"] for p in nodes if any(p.get("mountpoints") or [])),
                yvak=len(labels) >= 2 and labels[1] == "YVAK",
            )
        )
    return drives


def profile_images(profile):
    """Имена образов, которые выдаёт Makefile для выбранного профиля."""
    suffix = "" if profile == "full" else f"-{profile}"
    return {
        "system": os.path.join(ROOT, "build", f"esp{suffix}.img"),
        "all": os.path.join(ROOT, "build", f"yvakos{suffix}-usb.img"),
    }


def build_info(profile="full"):
    """Что сейчас лежит в build/: дата выбранного образа и последний коммит."""
    images = profile_images(profile)
    try:
        stamp = time.strftime("%d.%m %H:%M", time.localtime(os.path.getmtime(images["system"])))
        has_img = True
    except OSError:
        stamp = "НЕ СОБРАН"
        has_img = False
    try:
        head = subprocess.run(
            ["git", "-C", ROOT, "log", "-1", "--format=%h %s"],
            capture_output=True,
            text=True,
            timeout=3,
        ).stdout.strip()
        dirty = bool(
            subprocess.run(
                ["git", "-C", ROOT, "status", "--porcelain", "-uno"],
                capture_output=True,
                text=True,
                timeout=3,
            ).stdout.strip()
        )
    except (OSError, subprocess.SubprocessError):
        head, dirty = "НЕТ ДАННЫХ GIT", False
    if len(head) > 44:
        head = head[:43] + "…"
    return stamp, has_img, head or "РЕВИЗИЯ НЕИЗВЕСТНА", dirty


def label(text, *classes, xalign=0.0, wrap=False):
    w = Gtk.Label(label=text, xalign=xalign, wrap=wrap)
    for c in classes:
        w.add_css_class(c)
    return w


def section_head(idx, title, extra_widget=None):
    bar = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
    bar.add_css_class("sec-bar")
    bar.append(label(idx, "sec-idx"))
    t = label(title, "sec-title")
    t.set_hexpand(True)
    bar.append(t)
    if extra_widget is not None:
        bar.append(extra_widget)
    return bar


class Flasher(Gtk.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title="ЫвакОС // Промышленный прошивальщик носителей")
        self.add_css_class("yvak")
        self.set_default_size(1080, 710)

        self.drives = None
        self.selected = None
        self.busy = False
        self.state_kind = "idle"  # idle | run | ok | fail
        self.stage = None
        self.stage_started = 0.0
        self.progress = 0.0
        self.started = 0.0
        self.samples = []
        self.cur_speed = 0.0
        self.cur_done = 0
        self.cur_total = 0
        self.wave = deque([0.0] * WAVE_LEN, maxlen=WAVE_LEN)
        self.pulse = 0
        self.log_lines = 0
        self._syncing = False
        self._modal = None
        self.profile_model = Gtk.StringList.new([title for _, title, _ in PROFILES])
        self.profile_drop = Gtk.DropDown.new(self.profile_model, None)
        self.profile_drop.set_selected(0)
        self.profile_drop.connect("notify::selected", self._profile_changed)
        self.profile_desc = label(PROFILES[0][2], "mode-sub", wrap=True)

        root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        root.append(self._header_plate())
        root.append(self._hazard_stripe())

        body = Gtk.Box(
            spacing=18,
            homogeneous=True,
            margin_start=18,
            margin_end=18,
            margin_top=12,
            margin_bottom=14,
            vexpand=True,
        )
        body.append(self._left_deck())
        body.append(self._right_deck())
        root.append(body)
        self.set_child(root)

        self._refresh()
        GLib.timeout_add_seconds(REFRESH_S, self._refresh)
        GLib.timeout_add(150, self._tick)

    # ---------- ШАПКА И РАСКЛАДКА ----------
    def _header_plate(self):
        top = Gtk.Box()
        top.add_css_class("chassis-top")

        seal = Gtk.Box(valign=Gtk.Align.FILL, halign=Gtk.Align.CENTER)
        seal.add_css_class("brand-seal")
        if os.path.exists(LOGO):
            pic = Gtk.Picture.new_for_filename(LOGO)
            pic.set_size_request(54, 54)
            pic.set_content_fit(Gtk.ContentFit.CONTAIN)
            seal.append(pic)
        else:
            seal.append(label("ЫВ", "seal-fallback"))
        top.append(seal)

        plate = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.CENTER, spacing=2)
        plate.add_css_class("title-plate")
        plate.set_hexpand(True)
        plate.append(label("УСТАНОВКА ЗАПИСИ НОСИТЕЛЕЙ // СЕРИЯ УЗН-04 · PKEXEC-КОНТУР", "kicker"))
        plate.append(label("ЫВАКОС · ПРОШИВКА ФЛЕШКИ", "main-title"))
        top.append(plate)

        stamps = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.FILL, spacing=4)
        stamps.add_css_class("stamp-box")
        self.lbl_img_stamp = label("", "stamp-line", xalign=1.0)
        self.lbl_git_stamp = label("", "stamp-line", xalign=1.0)
        self.lbl_bus_stamp = label("ШИНА USB: АВТООПРОС АКТИВЕН", "stamp-warn", xalign=1.0)
        stamps.append(self.lbl_img_stamp)
        stamps.append(self.lbl_git_stamp)
        stamps.append(self.lbl_bus_stamp)
        top.append(stamps)
        return top

    @staticmethod
    def _hazard_stripe(danger=False):
        s = Gtk.Box()
        s.add_css_class("hazard-danger" if danger else "hazard-stripe")
        return s

    def _left_deck(self):
        col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, hexpand=True)

        # 01 // Накопители
        tools = Gtk.Box(spacing=6, valign=Gtk.Align.CENTER)
        self.drive_count_lbl = label("НАЙДЕНО: 0", "sec-count")
        btn_rescan = Gtk.Button(label="↻ ОПРОС")
        btn_rescan.add_css_class("tool-btn")
        btn_rescan.connect("clicked", self._force_rescan)
        self.btn_rescan = btn_rescan
        tools.append(self.drive_count_lbl)
        tools.append(btn_rescan)
        col.append(section_head("01", "ЦЕЛЕВОЙ НАКОПИТЕЛЬ", tools))

        self.drive_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        drive_scroll = Gtk.ScrolledWindow(
            vexpand=True,
            min_content_height=135,
            hscrollbar_policy=Gtk.PolicyType.NEVER,
        )
        drive_scroll.set_child(self.drive_box)
        col.append(drive_scroll)

        # 02 // Профиль и режим записи
        col.append(section_head("02", "СБОРКА И РЕЖИМ ЗАПИСИ"))
        mode_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)

        profile_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        profile_box.add_css_class("plate")
        profile_top = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
        profile_top.append(label("ПРОФИЛЬ ОС", "slot-code"))
        self.profile_drop.set_hexpand(True)
        profile_top.append(self.profile_drop)
        profile_box.append(profile_top)
        profile_box.append(self.profile_desc)
        mode_box.append(profile_box)

        self.mode_sys, self.sys_badge = self._make_mode_card(
            code="РЕЖИМ А",
            title="ТОЛЬКО СИСТЕМА",
            desc="Запись esp.img в системный раздел. Данные на разделе YVAK сохраняются.",
            badge_text="БЕЗ ПОТЕРИ ДАННЫХ",
            badge_cls="ok",
        )
        self.mode_all, _ = self._make_mode_card(
            code="РЕЖИМ Б",
            title="ПОЛНАЯ ФОРМОВКА",
            desc="Запись образа выбранной сборки на весь диск. Разметка и все файлы уничтожаются.",
            badge_text="СТЕРЕТЬ ВСЁ",
            badge_cls="danger",
            danger=True,
        )
        self.mode_all.set_group(self.mode_sys)
        self.mode_sys.set_active(True)
        for b in (self.mode_sys, self.mode_all):
            b.connect("toggled", lambda *_: self._sync_controls())
            mode_box.append(b)
        col.append(mode_box)

        # 03 // Регламент операции
        col.append(section_head("03", "РЕГЛАМЕНТ ПЕРЕД И ПОСЛЕ"))
        opts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        opts.add_css_class("plate")
        self.opt_build = Gtk.CheckButton(
            label="Собрать свежий образ перед записью (make usb)", active=True
        )
        self.opt_eject = Gtk.CheckButton(
            label="Обесточить порт после контрольной сверки (power-off)", active=True
        )
        opts.append(self.opt_build)
        opts.append(self.opt_eject)
        col.append(opts)

        # Пусковой агрегат в сигнальном кожухе
        self.collar = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4, margin_top=4)
        self.collar.add_css_class("actuator-collar")
        self.arm_lbl = label("БЛОКИРОВКА // ВЫБЕРИТЕ НАКОПИТЕЛЬ", "arm-bar", xalign=0.5)
        self.collar.append(self.arm_lbl)
        self.go = Gtk.Button(label="▶ ПУСК · ПРОШИТЬ НОСИТЕЛЬ", hexpand=True)
        self.go.add_css_class("go")
        self.go.connect("clicked", self._ask)
        self.collar.append(self.go)
        col.append(self.collar)
        return col

    @staticmethod
    def _make_mode_card(code, title, desc, badge_text, badge_cls, danger=False):
        btn = Gtk.ToggleButton()
        btn.add_css_class("mode-card")
        if danger:
            btn.add_css_class("danger-mode")
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3)
        top = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
        top.append(label(code, "slot-code"))
        t = label(title, "mode-title")
        t.set_hexpand(True)
        top.append(t)
        badge = label(badge_text, "tag", badge_cls)
        top.append(badge)
        box.append(top)
        box.append(label(desc, "mode-sub", wrap=True))
        btn.set_child(box)
        return btn, badge

    def _right_deck(self):
        col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, hexpand=True)

        # 04 // Приборная панель телеметрии (VFD)
        col.append(section_head("04", "ТЕЛЕМЕТРИЯ И КОНТРОЛЬ ЭТАПОВ"))
        vfd = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        vfd.add_css_class("vfd-housing")

        vfd_top = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
        self.vfd_state = label("● ГОТОВНОСТЬ К ПУСКУ", "vfd-state")
        self.vfd_state.set_hexpand(True)
        self.vfd_clock = label("ТМР 00:00", "vfd-clock")
        vfd_top.append(self.vfd_state)
        vfd_top.append(self.vfd_clock)
        vfd.append(vfd_top)

        readout = Gtk.Box(spacing=14, valign=Gtk.Align.CENTER)
        self.pct = label("00%", "vfd-pct")
        readout.append(self.pct)

        grid = Gtk.Grid(column_spacing=10, row_spacing=2, hexpand=True, halign=Gtk.Align.END)
        self.val_speed = label("---", "vfd-metric-val", xalign=1.0)
        self.val_flow = label("---", "vfd-metric-val", xalign=1.0)
        self.val_eta = label("--:--", "vfd-metric-val", xalign=1.0)
        for row_idx, (k, w) in enumerate(
            (("СКОРОСТЬ :", self.val_speed), ("ПОТОК    :", self.val_flow), ("ОСТАТОК  :", self.val_eta))
        ):
            grid.attach(label(k, "vfd-metric-lbl", xalign=0.0), 0, row_idx, 1, 1)
            grid.attach(w, 1, row_idx, 1, 1)
        readout.append(grid)
        vfd.append(readout)

        if HAS_CAIRO:
            self.scope = Gtk.DrawingArea()
            self.scope.set_content_height(66)
            self.scope.set_hexpand(True)
            self.scope.set_draw_func(self._draw_scope)
            vfd.append(self.scope)
            self.bar = None
        else:
            self.scope = None
            self.bar = Gtk.ProgressBar()
            self.bar.add_css_class("fallback-bar")
            vfd.append(self.bar)
        col.append(vfd)

        # Релейная матрица этапов
        relay = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        relay.add_css_class("relay-box")
        self.steps = {}
        for idx, (key, title, _) in enumerate(STAGES, start=1):
            row = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
            row.add_css_class("relay-row")
            if idx == len(STAGES):
                row.add_css_class("last")
            num = label(f"{idx:02d}", "relay-num")
            lamp = label(BADGES["wait"], "relay-lamp", xalign=0.5)
            name = label(title, "relay-name")
            note = label("", "relay-note", xalign=1.0)
            note.set_hexpand(True)
            row.append(num)
            row.append(lamp)
            row.append(name)
            row.append(note)
            relay.append(row)
            self.steps[key] = (lamp, name, note)
        col.append(relay)

        self.verdict = label("", "verdict", wrap=True)
        self.verdict.set_visible(False)
        col.append(self.verdict)

        # 05 // Терминал журнала
        tty_tools = Gtk.Box(spacing=6, valign=Gtk.Align.CENTER)
        self.lbl_lines = label("СТРОК: 0", "sec-count")
        btn_clear = Gtk.Button(label="ОЧИСТИТЬ")
        btn_clear.add_css_class("tool-btn")
        btn_clear.connect("clicked", self._clear_log)
        self.btn_copy = Gtk.Button(label="КОПИРОВАТЬ")
        self.btn_copy.add_css_class("tool-btn")
        self.btn_copy.connect("clicked", self._copy_log)
        tty_tools.append(self.lbl_lines)
        tty_tools.append(btn_clear)
        tty_tools.append(self.btn_copy)
        col.append(section_head("05", "ЖУРНАЛ ОПЕРАЦИЙ // STDOUT", tty_tools))

        tty_frame = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, vexpand=True)
        tty_frame.add_css_class("tty-frame")
        self.log = Gtk.TextView(
            editable=False,
            monospace=True,
            cursor_visible=False,
            wrap_mode=Gtk.WrapMode.CHAR,
            left_margin=8,
            top_margin=6,
            right_margin=8,
            bottom_margin=6,
        )
        self.log.add_css_class("log")
        scroll = Gtk.ScrolledWindow(vexpand=True, min_content_height=115)
        scroll.set_child(self.log)
        tty_frame.append(scroll)
        col.append(tty_frame)
        return col

    # ---------- CAIRO-ОСЦИЛЛОГРАФ И СЕГМЕНТНАЯ ШКАЛА ----------
    def _draw_scope(self, _area, cr, w, h):
        if w <= 10 or h <= 10:
            return

        # 1. Верхняя 40-сегментная светодиодная шкала прогресса (y = 0..22)
        bar_h = 20
        cr.set_source_rgb(0.035, 0.055, 0.078)
        cr.rectangle(0.5, 0.5, w - 1, bar_h)
        cr.fill_preserve()
        cr.set_source_rgb(0.18, 0.25, 0.32)
        cr.set_line_width(1.0)
        cr.stroke()

        segs = max(20, int((w - 8) // 9))
        gap = 2.0
        seg_w = (w - 8 - gap * (segs - 1)) / segs
        lit_count = int(round(min(1.0, max(0.0, self.progress)) * segs))

        for i in range(segs):
            sx = 4.0 + i * (seg_w + gap)
            if i < lit_count:
                if self.state_kind == "fail":
                    cr.set_source_rgb(0.85, 0.20, 0.15)
                elif self.state_kind == "ok":
                    cr.set_source_rgb(0.16, 0.72, 0.39)
                elif i == lit_count - 1 and self.busy:
                    cr.set_source_rgb(0.95, 0.67, 0.14)
                else:
                    cr.set_source_rgb(0.78, 0.18, 0.12)
                cr.rectangle(sx, 3.0, seg_w, bar_h - 5.0)
                cr.fill()
                # Блик верхней грани сегмента
                cr.set_source_rgba(1.0, 1.0, 1.0, 0.16)
                cr.rectangle(sx, 3.0, seg_w, 2.0)
                cr.fill()
            else:
                cr.set_source_rgb(0.08, 0.12, 0.16)
                cr.rectangle(sx, 3.0, seg_w, bar_h - 5.0)
                cr.fill()

        # Засечки границ этапов под шкалой (y = 21..26)
        acc = 0.0
        cr.set_source_rgb(0.35, 0.45, 0.54)
        cr.set_line_width(1.0)
        for _, _, share in STAGES[:-1]:
            acc += share
            tx = int(4 + (w - 8) * acc) + 0.5
            cr.move_to(tx, bar_h + 1)
            cr.line_to(tx, bar_h + 5)
            cr.stroke()

        # 2. Нижний осциллограф скорости (y = 28..h-1)
        sy = 27.5
        sh = h - sy - 1.0
        if sh < 14:
            return
        cr.set_source_rgb(0.035, 0.055, 0.078)
        cr.rectangle(0.5, sy, w - 1, sh)
        cr.fill_preserve()
        cr.set_source_rgb(0.16, 0.23, 0.30)
        cr.set_line_width(1.0)
        cr.stroke()

        # Приборная сетка осциллографа
        cr.set_source_rgb(0.075, 0.115, 0.155)
        mid_y = int(sy + sh * 0.5) + 0.5
        cr.move_to(1, mid_y)
        cr.line_to(w - 1, mid_y)
        for gx in range(48, int(w), 48):
            cr.move_to(gx + 0.5, sy + 1)
            cr.line_to(gx + 0.5, sy + sh - 1)
        cr.stroke()

        pts = list(self.wave)
        peak = max(pts) if pts else 0.0
        inner_w = w - 6.0
        inner_h = sh - 6.0
        base_y = sy + sh - 3.0

        if peak > 0.0 and len(pts) >= 2:
            scale = peak * 1.18
            step_x = inner_w / (len(pts) - 1)

            if self.state_kind == "fail":
                r, g, b = 0.90, 0.24, 0.18
            elif self.state_kind == "ok":
                r, g, b = 0.18, 0.76, 0.42
            else:
                r, g, b = 0.94, 0.66, 0.14

            # Ступенчатая диаграмма (как на промышленном самописце)
            cr.move_to(3.0, base_y)
            prev_y = base_y - (pts[0] / scale) * inner_h
            cr.line_to(3.0, prev_y)
            for idx in range(1, len(pts)):
                nx = 3.0 + idx * step_x
                ny = base_y - (pts[idx] / scale) * inner_h
                cr.line_to(nx, prev_y)
                cr.line_to(nx, ny)
                prev_y = ny
            cr.line_to(3.0 + inner_w, base_y)
            cr.close_path()
            cr.set_source_rgba(r, g, b, 0.20)
            cr.fill()

            cr.move_to(3.0, base_y - (pts[0] / scale) * inner_h)
            prev_y = base_y - (pts[0] / scale) * inner_h
            for idx in range(1, len(pts)):
                nx = 3.0 + idx * step_x
                ny = base_y - (pts[idx] / scale) * inner_h
                cr.line_to(nx, prev_y)
                cr.line_to(nx, ny)
                prev_y = ny
            cr.set_source_rgb(r, g, b)
            cr.set_line_width(1.5)
            cr.stroke()
        elif self.busy:
            # Импульс активности шины на этапах без байтового потока (сборка / sync)
            bw = 46.0
            travel = max(1.0, inner_w - bw)
            phase = (self.pulse % 28) / 28.0
            tri = phase * 2.0 if phase < 0.5 else (1.0 - phase) * 2.0
            bx = 3.0 + tri * travel
            cr.set_source_rgba(0.94, 0.66, 0.14, 0.25)
            cr.rectangle(bx, sy + 4.0, bw, inner_h - 2.0)
            cr.fill()
            cr.set_source_rgb(0.94, 0.66, 0.14)
            cr.rectangle(bx + bw * 0.35, sy + 4.0, bw * 0.3, inner_h - 2.0)
            cr.fill()
        else:
            cr.set_source_rgb(0.18, 0.26, 0.34)
            cr.move_to(3.0, base_y - 0.5)
            cr.line_to(3.0 + inner_w, base_y - 0.5)
            cr.set_line_width(1.0)
            cr.stroke()

    # ---------- ОПРОС ФЛЕШЕК ----------
    def _force_rescan(self, _btn):
        if not self.busy:
            self.drives = None
            self._refresh()

    def _refresh(self):
        profile = self._profile()
        stamp, has_img, head, dirty = build_info(profile)
        img_prefix = "ОБРАЗ ESP.IMG :" if has_img else "ОБРАЗ ESP.IMG : [!] "
        self.lbl_img_stamp.set_label(f"{img_prefix} {PROFILE_INFO[profile][0]} // {stamp}")
        git_tail = "  [ПРАВКИ]" if dirty else ""
        self.lbl_git_stamp.set_label(f"РЕВИЗИЯ GIT   : {head}{git_tail}")

        if self.busy:
            return True

        found = list_drives()
        self.lbl_bus_stamp.set_label(f"ШИНА USB      : АКТИВНЫХ УЗЛОВ: {len(found)}")
        if found == self.drives:
            return True

        self.drives = found
        self.drive_count_lbl.set_label(f"НАЙДЕНО: {len(found)}")
        if self.selected and self.selected not in found:
            same = [d for d in found if d.path == self.selected.path]
            self.selected = same[0] if same else None
        if not self.selected and len(found) == 1:
            self.selected = found[0]
        self._draw_drives()
        return True

    def _draw_drives(self):
        while (c := self.drive_box.get_first_child()) is not None:
            self.drive_box.remove(c)
        if not self.drives:
            empty = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            empty.add_css_class("bay-empty")
            empty.append(label("[ СЪЁМНЫЕ НОСИТЕЛИ НЕ ОБНАРУЖЕНЫ ]", "bay-empty-title"))
            empty.append(
                label(
                    "Вставьте USB-накопитель в разъём машины. Опрос шины выполняется каждые 2 секунды.",
                    "bay-empty-sub",
                    wrap=True,
                )
            )
            self.drive_box.append(empty)
            self._sync_controls()
            return

        group = None
        for idx, d in enumerate(self.drives, start=1):
            btn = Gtk.ToggleButton()
            btn.add_css_class("drive")
            if group:
                btn.set_group(group)
            group = group or btn

            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=5)
            line = Gtk.Box(spacing=8, valign=Gtk.Align.CENTER)
            line.append(label(f"СЛОТ {idx:02d}", "slot-code"))
            nm = label(d.name, "drive-name")
            nm.set_hexpand(True)
            line.append(nm)
            if d.yvak:
                line.append(label("ЫВАКОС", "tag", "ok"))
            else:
                line.append(label("ЧУЖАЯ РАЗМЕТКА", "tag", "muted"))
            if d.mounted:
                line.append(label("СМОНТИРОВАН", "tag", "warn"))
            box.append(line)

            spec = (
                f"УЗЕЛ: {d.path}  ·  ЕМКОСТЬ: {human(d.size)}  ·  "
                f"ШИНА: {d.tran}  ·  РАЗД.: {d.parts}  ·  СЕР.: {d.serial or 'НЕТ'}"
            )
            box.append(label(spec, "drive-spec", wrap=True))
            btn.set_child(box)
            btn.set_active(self.selected is not None and d.path == self.selected.path)
            btn.connect("toggled", self._pick, d)
            self.drive_box.append(btn)
        self._sync_controls()

    def _pick(self, btn, d):
        if btn.get_active():
            self.selected = d
        self._sync_controls()

    def _profile(self):
        index = self.profile_drop.get_selected()
        if index < 0 or index >= len(PROFILES):
            return PROFILES[0][0]
        return PROFILES[index][0]

    def _profile_changed(self, *_args):
        profile = self._profile()
        self.profile_desc.set_label(PROFILE_INFO[profile][1])
        if not self.busy:
            self._refresh()

    def _mode(self):
        return "all" if self.mode_all.get_active() else "system"

    def _sync_controls(self):
        if self._syncing:
            return
        self._syncing = True
        try:
            d = self.selected
            # "Только система" имеет смысл только на флешке с нашей разметкой YVAK.
            if d and not d.yvak and self.mode_sys.get_active():
                self.mode_all.set_active(True)

            for c in ("ok", "muted"):
                self.sys_badge.remove_css_class(c)
            if d and not d.yvak:
                self.sys_badge.set_label("НЕТ РАЗДЕЛА YVAK")
                self.sys_badge.add_css_class("muted")
            else:
                self.sys_badge.set_label("БЕЗ ПОТЕРИ ДАННЫХ")
                self.sys_badge.add_css_class("ok")

            self.mode_sys.set_sensitive(bool(d and d.yvak) and not self.busy)
            self.mode_all.set_sensitive(not self.busy)
            self.opt_build.set_sensitive(not self.busy)
            self.opt_eject.set_sensitive(not self.busy)
            self.profile_drop.set_sensitive(not self.busy)
            self.btn_rescan.set_sensitive(not self.busy)

            can_go = bool(d) and not self.busy
            self.go.set_sensitive(can_go)
            if self.busy and d:
                self.collar.remove_css_class("locked")
                self.arm_lbl.set_label(f"АВТОМАТИКА АКТИВНА // УЗЕЛ {d.path}")
                self.go.set_label("■ ВЫПОЛНЯЕТСЯ ОПЕРАЦИЯ...")
            elif d:
                self.collar.remove_css_class("locked")
                m_txt = "ПОЛНАЯ ФОРМОВКА (СТЕРЕТЬ ВСЁ)" if self._mode() == "all" else "ТОЛЬКО СИСТЕМА"
                m_txt += f" // {PROFILE_INFO[self._profile()][0]}"
                self.arm_lbl.set_label(f"ЦЕЛЬ: {d.path} ({human(d.size)})  //  {m_txt}")
                self.go.set_label("▶ ПУСК · ПРОШИТЬ НОСИТЕЛЬ")
            else:
                self.collar.add_css_class("locked")
                self.arm_lbl.set_label("ПУСК ЗАБЛОКИРОВАН // ВЫБЕРИТЕ ЦЕЛЕВОЙ НОСИТЕЛЬ")
                self.go.set_label("▶ ПУСК · ПРОШИТЬ НОСИТЕЛЬ")
        finally:
            self._syncing = False

    # ---------- БРУТАЛИСТСКОЕ ПОДТВЕРЖДЕНИЕ И ЗАПУСК ----------
    def _ask(self, _btn):
        d = self.selected
        if not d or self.busy or self._modal is not None:
            return
        if self._mode() == "system":
            self._start(d, "system")
            return
        self._open_wipe_modal(d)

    def _open_wipe_modal(self, d):
        win = Gtk.Window(
            transient_for=self,
            modal=True,
            resizable=False,
            decorated=False,
            title="Подтверждение полной формовки",
        )
        win.add_css_class("yvak-modal")
        win.set_default_size(500, -1)
        self._modal = win

        def close_modal():
            self._modal = None
            win.destroy()

        def confirm(_b):
            close_modal()
            self._start(d, "all")

        key_ctrl = Gtk.EventControllerKey()

        def on_key(_ctrl, keyval, _keycode, _state):
            if keyval == Gdk.KEY_Escape:
                close_modal()
                return True
            return False

        key_ctrl.connect("key-pressed", on_key)
        win.add_controller(key_ctrl)

        root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        root.append(self._hazard_stripe(danger=True))

        head = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        head.add_css_class("modal-head")
        head.append(label("ПРЕДУПРЕЖДЕНИЕ БЕЗОПАСНОСТИ // РЕЖИМ Б", "kicker"))
        head.append(label("ПОЛНОЕ УНИЧТОЖЕНИЕ ДАННЫХ НА НОСИТЕЛЕ", "modal-title"))
        root.append(head)

        body = Gtk.Box(
            orientation=Gtk.Orientation.VERTICAL,
            spacing=12,
            margin_start=18,
            margin_end=18,
            margin_top=14,
            margin_bottom=16,
        )
        spec = Gtk.Grid(column_spacing=14, row_spacing=4)
        spec.add_css_class("spec-table")
        rows = (
            ("МОДЕЛЬ УСТРОЙСТВА :", d.name),
            ("БЛОЧНЫЙ УЗЕЛ ОС   :", d.path),
            ("ПОЛНАЯ ЕМКОСТЬ    :", human(d.size)),
            ("СЕРИЙНЫЙ НОМЕР    :", d.serial or "НЕ УКАЗАН"),
        )
        for r_idx, (k, v) in enumerate(rows):
            spec.attach(label(k, "spec-k"), 0, r_idx, 1, 1)
            spec.attach(label(v, "spec-v"), 1, r_idx, 1, 1)
        body.append(spec)

        body.append(
            label(
                "Таблица разделов и все файлы на выбранной флешке будут безвозвратно "
                f"перезаписаны образом {os.path.basename(profile_images(self._profile())['all'])}. "
                "Проверьте узел и серийный номер.",
                "mode-sub",
                wrap=True,
            )
        )

        btns = Gtk.Box(spacing=10, halign=Gtk.Align.END, margin_top=4)
        btn_cancel = Gtk.Button(label="ОТМЕНА [ESC]")
        btn_cancel.add_css_class("modal-cancel")
        btn_cancel.connect("clicked", lambda *_: close_modal())

        btn_ok = Gtk.Button(label="СТЕРЕТЬ И ПРОШИТЬ")
        btn_ok.add_css_class("modal-danger")
        btn_ok.connect("clicked", confirm)

        btns.append(btn_cancel)
        btns.append(btn_ok)
        body.append(btns)
        root.append(body)

        win.set_child(root)
        win.present()
        btn_cancel.grab_focus()

    def _start(self, d, mode):
        self.busy = True
        self.state_kind = "run"
        self.started = time.monotonic()
        self.stage = None
        self.stage_started = 0.0
        self.progress = 0.0
        self.samples = []
        self.cur_speed = 0.0
        self.cur_done = 0
        self.cur_total = 0
        self.wave = deque([0.0] * WAVE_LEN, maxlen=WAVE_LEN)

        self.verdict.set_visible(False)
        self._clear_log(None)
        self._set_vfd_state("run", "● ВЫПОЛНЕНИЕ ЦИКЛА ПРОШИВКИ")
        self.val_speed.set_label("---")
        self.val_flow.set_label("ПОДГОТОВКА")
        self.val_eta.set_label("--:--")

        for key, _, _ in STAGES:
            self._mark(key, "wait", "")
        build, eject = self.opt_build.get_active(), self.opt_eject.get_active()
        profile = self._profile()
        if not build:
            self._mark("build", "skip", "ОТКЛЮЧЕНО")
        if not eject:
            self._mark("eject", "skip", "ОТКЛЮЧЕНО")
        self._sync_controls()
        threading.Thread(target=self._job, args=(d, mode, build, eject, profile), daemon=True).start()

    # Фоновая работа: виджеты окна трогаем строго через GLib.idle_add.
    def _post(self, kind, val=None):
        GLib.idle_add(self._on_event, kind, val)

    def _job(self, d, mode, build, eject, profile):
        try:
            if build:
                self._post("stage", "build")
                if not self._run(["make", "-C", ROOT, f"PROFILE={profile}", "usb"]):
                    raise RuntimeError("сборка не удалась, смотри журнал")
            img = profile_images(profile)[mode]
            if not os.path.exists(img):
                raise RuntimeError(f"нет образа {os.path.relpath(img, ROOT)}, включи сборку")
            self._post("stage", "unmount")
            for part in d.mounted:
                if not self._run(["udisksctl", "unmount", "-b", part]):
                    raise RuntimeError(f"не отключить {part}")
            self._write(img, d.path, mode)
            if eject:
                self._post("stage", "eject")
                self._run(["udisksctl", "power-off", "-b", d.path])
            self._post("done")
        except (RuntimeError, OSError, ValueError) as e:
            self._post("error", str(e))

    def _run(self, cmd):
        self._post("log", "$ " + " ".join(cmd))
        try:
            p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        except OSError as e:
            self._post("log", str(e))
            return False
        for line in p.stdout:
            self._post("log", line.rstrip())
        return p.wait() == 0

    def _write(self, img, dev, mode):
        cmd = ["pkexec", sys.executable, HELPER, img, dev, mode]
        self._post("log", "$ " + " ".join(cmd))
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        err = None
        for line in p.stdout:
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "stage" and len(parts) > 1 and parts[1] in ("write", "sync", "verify"):
                self._post("stage", parts[1])
            elif parts[0] == "prog" and len(parts) == 3:
                self._post("prog", (int(parts[1]), int(parts[2])))
            elif parts[0] == "error":
                err = line[len("error") :].strip()
            elif parts[0] not in ("done", "stage"):
                self._post("log", line.rstrip())
        code = p.wait()
        if code in (126, 127) and not err:
            raise RuntimeError("пароль не введён, доступ не дан")
        if code != 0 or err:
            raise RuntimeError(err or f"запись завершилась с кодом {code}")

    # ---------- ТЕЛЕМЕТРИЯ И ОТРИСОВКА ----------
    @staticmethod
    def _base(key):
        acc = 0.0
        for k, _, share in STAGES:
            if k == key:
                return acc, share
            acc += share
        return acc, 0.0

    def _set_vfd_state(self, state, text):
        self.vfd_state.set_label(text)
        for w in (self.vfd_state, self.pct):
            for c in ("run", "ok", "fail"):
                w.remove_css_class(c)
            if state in ("run", "ok", "fail"):
                w.add_css_class(state)

    def _mark(self, key, state, note=None):
        lamp, name, n = self.steps[key]
        lamp.set_label(BADGES[state])
        for w in (lamp, name):
            for c in ("run", "ok", "fail", "skip"):
                w.remove_css_class(c)
            if state != "wait":
                w.add_css_class(state)
        if note is not None:
            n.set_label(note)

    def _close_current_stage(self, state):
        if not self.stage:
            return
        dt = max(0.0, time.monotonic() - self.stage_started)
        dur = f"{dt:.1f} с".replace(".", ",")
        _, _, note_lbl = self.steps[self.stage]
        cur_txt = note_lbl.get_label()
        if state == "ok":
            if self.stage in ("write", "verify") and self.cur_total > 0:
                avg = self.cur_total / dt if dt > 0.05 else 0.0
                summary = f"{human(self.cur_total)} · {human(avg)}/с · {dur}" if avg > 0 else f"{human(self.cur_total)} · {dur}"
                self._mark(self.stage, "ok", summary)
            else:
                self._mark(self.stage, "ok", dur)
        else:
            self._mark(self.stage, state, cur_txt or dur)

    def _on_event(self, kind, val):
        if kind == "log":
            buf = self.log.get_buffer()
            buf.insert(buf.get_end_iter(), val + "\n")
            self.log.scroll_to_mark(buf.get_insert(), 0, False, 0, 0)
            self.log_lines += 1
            self.lbl_lines.set_label(f"СТРОК: {self.log_lines}")
        elif kind == "stage":
            if self.stage:
                self._close_current_stage("ok")
            self.stage = val
            self.stage_started = time.monotonic()
            self.samples = []
            self.cur_speed = 0.0
            self.cur_done = 0
            self.cur_total = 0
            stage_titles = dict((k, t) for k, t, _ in STAGES)
            self.val_flow.set_label(stage_titles.get(val, val.upper()))
            self.val_speed.set_label("---")
            self.val_eta.set_label("--:--")
            self._mark(val, "run", "ВЫПОЛНЯЕТСЯ...")
            self.progress = max(self.progress, self._base(val)[0])
        elif kind == "prog":
            self._on_progress(*val)
        elif kind == "done":
            if self.stage:
                self._close_current_stage("ok")
            self._finish(True, "✓ ПРОШИВКА ЗАВЕРШЕНА // НОСИТЕЛЬ ГОТОВ К ЭКСПЛУАТАЦИИ")
        elif kind == "error":
            if self.stage:
                self._close_current_stage("fail")
            self._finish(False, "✕ АВАРИЙНЫЙ ОСТАНОВ // " + val.upper())
        return False

    def _on_progress(self, done, total):
        if not self.stage or total <= 0:
            return
        now = time.monotonic()
        self.samples = [s for s in self.samples if now - s[0] <= SPEED_WINDOW] + [(now, done)]
        base, share = self._base(self.stage)
        self.progress = base + share * done / total
        first, last = self.samples[0], self.samples[-1]
        speed = (last[1] - first[1]) / (last[0] - first[0]) if last[0] > first[0] else 0.0

        self.cur_speed = speed
        self.cur_done = done
        self.cur_total = total

        spd_txt = f"{human(speed)}/с" if speed > 0 else "---"
        eta_txt = clock((total - done) / speed) if speed > 0 else "--:--"
        self.val_speed.set_label(spd_txt)
        self.val_flow.set_label(f"{human(done)} / {human(total)}")
        self.val_eta.set_label(eta_txt)

        left = f" · обор. {eta_txt}" if speed > 0 else ""
        self._mark(self.stage, "run", f"{human(done)} из {human(total)} · {spd_txt}{left}")

    def _finish(self, ok, text):
        self.busy = False
        self.state_kind = "ok" if ok else "fail"
        self.cur_speed = 0.0
        if ok:
            self.progress = 1.0
            self._set_vfd_state("ok", "● ЦИКЛ УСПЕШНО ЗАВЕРШЁН")
            self.val_eta.set_label("00:00")
            self.val_speed.set_label("ГОТОВО")
        else:
            self._set_vfd_state("fail", "● АВАРИЙНАЯ БЛОКИРОВКА ЦИКЛА")
            self.val_eta.set_label("СТОП")

        self.verdict.set_label(text)
        for c in ("ok", "fail"):
            self.verdict.remove_css_class(c)
        self.verdict.add_css_class("ok" if ok else "fail")
        self.verdict.set_visible(True)

        self.drives = None  # после записи разметка другая, перечитать шину
        self._refresh()
        self._sync_controls()
        if self.scope is not None:
            self.scope.queue_draw()

    def _clear_log(self, _btn):
        self.log.get_buffer().set_text("")
        self.log_lines = 0
        self.lbl_lines.set_label("СТРОК: 0")

    def _copy_log(self, _btn):
        buf = self.log.get_buffer()
        txt = buf.get_text(buf.get_start_iter(), buf.get_end_iter(), False)
        provider = Gdk.ContentProvider.new_for_bytes(
            "text/plain;charset=utf-8", GLib.Bytes.new(txt.encode("utf-8"))
        )
        self.get_clipboard().set_content(provider)
        self.btn_copy.set_label("СКОПИРОВАНО ✓")
        GLib.timeout_add(1400, self._reset_copy_btn)

    def _reset_copy_btn(self):
        self.btn_copy.set_label("КОПИРОВАТЬ")
        return False

    def _tick(self):
        self.pulse += 1
        pct_num = int(min(1.0, max(0.0, self.progress)) * 100)
        self.pct.set_label(f"{pct_num:02d}%")
        if self.busy:
            self.vfd_clock.set_label(f"ТМР {clock(time.monotonic() - self.started)}")
            if self.stage in ("write", "verify") and self.cur_speed > 0:
                self.wave.append(self.cur_speed)
            elif any(v > 0 for v in self.wave):
                self.wave.append(0.0)
        if self.bar is not None:
            self.bar.set_fraction(min(1.0, self.progress))
        if self.scope is not None:
            self.scope.queue_draw()
        return True


def main():
    app = Gtk.Application(application_id="org.yvakos.Flasher", flags=Gio.ApplicationFlags.NON_UNIQUE)

    def activate(a):
        css = Gtk.CssProvider()
        if hasattr(css, "load_from_string"):
            css.load_from_string(CSS)
        else:
            css.load_from_data(CSS.encode("utf-8"), -1)
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            css,
            Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
        )
        Flasher(a).present()

    app.connect("activate", activate)
    return app.run([])


if __name__ == "__main__":
    sys.exit(main())
