#!/usr/bin/env python3
# Прошивальщик флешки ЫвакОС: собирает образ (make usb), показывает съёмные
# диски, пишет образ через pkexec (tools/flash_write.py) и проверяет записанное.
# Режим "только система" переписывает загрузочный раздел и не трогает раздел
# YVAK с данными.
import json
import os
import queue
import subprocess
import sys
import threading
import time
import tkinter as tk
from tkinter import messagebox

from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageTk

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HELPER = os.path.join(ROOT, "tools", "flash_write.py")
LOGO = os.path.join(ROOT, "images", "logo.png")
IMG_ALL = os.path.join(ROOT, "build", "yvakos-usb.img")
IMG_SYSTEM = os.path.join(ROOT, "build", "esp.img")

# Цвета взяты с лого: синий, кирпичный, бумага.
PAPER = "#efe7da"
PAPER_DARK = "#e2d7c5"
CARD = "#f7f1e6"
INK = "#1f3346"
INK_SOFT = "#5b6b7a"
RED = "#b8352a"
RED_DARK = "#8f281f"
RED_PALE = "#c9a49f"
STEEL = "#c3c8ce"
OK = "#2f9e5b"

LED_OFF, LED_BUSY, LED_OK, LED_ERR = "#3a4e62", "#ffb547", "#4cd07d", "#ff4d4d"

DEV_W, DEV_H, SS = 460, 230, 3   # размер картинки флешки и сглаживание
REFRESH_MS = 2000
TICK_MS = 80
SPEED_WINDOW = 3.0               # за сколько секунд усредняем скорость

# Этапы: ключ, подпись, доля общего прогресса.
STAGES = [
    ("build", "Сборка образа", 0.04),
    ("unmount", "Отключение разделов", 0.01),
    ("write", "Запись", 0.70),
    ("sync", "Сброс кэша", 0.03),
    ("verify", "Проверка", 0.21),
    ("eject", "Извлечение", 0.01),
]
MARKS = {"wait": ("○", INK_SOFT), "run": ("●", RED), "ok": ("✓", OK), "fail": ("✗", RED), "skip": ("·", "#a9a294")}


def font(size, bold=False):
    names = ["Roboto-Bold.ttf", "DejaVuSans-Bold.ttf"] if bold else ["Roboto-Regular.ttf", "DejaVuSans.ttf"]
    for d in ("/usr/share/fonts/TTF", "/usr/share/fonts/truetype/dejavu", "/usr/share/fonts/dejavu"):
        for n in names:
            p = os.path.join(d, n)
            if os.path.exists(p):
                return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def human(n):
    for unit, k in (("ГБ", 1 << 30), ("МБ", 1 << 20), ("КБ", 1 << 10)):
        if n >= k:
            return f"{n / k:.1f} {unit}".replace(".", ",")
    return f"{int(n)} Б"


def clock(sec):
    sec = int(sec)
    return f"{sec // 60}:{sec % 60:02d}"


# ---------- картинка флешки ----------

class DeviceArt:
    """Рисует флешку через PIL с запасом по разрешению, чтобы края были гладкими."""

    def __init__(self):
        logo = Image.open(LOGO).convert("RGBA")
        side = 58 * SS
        self.logo = logo.resize((side * logo.width // logo.height, side), Image.LANCZOS)
        self.title = font(27 * SS, bold=True)
        self.base, self.mask = self._base()

    @staticmethod
    def _rr(d, box, r, **kw):
        d.rounded_rectangle([v * SS for v in box], r * SS, **kw)

    def _base(self):
        im = Image.new("RGBA", (DEV_W * SS, DEV_H * SS), PAPER)
        shadow = Image.new("L", im.size, 0)
        ImageDraw.Draw(shadow).ellipse([40 * SS, 178 * SS, 430 * SS, 206 * SS], fill=90)
        shadow = shadow.filter(ImageFilter.GaussianBlur(9 * SS))
        im.paste(Image.new("RGBA", im.size, "#9c8f7a"), (0, 0), shadow)
        d = ImageDraw.Draw(im)
        # разъём USB
        self._rr(d, (324, 72, 440, 158), 6, fill=STEEL, outline="#8d949c", width=2 * SS)
        d.rectangle([330 * SS, 82 * SS, 438 * SS, 86 * SS], fill="#e4e7ea")
        for y in (96, 122):
            self._rr(d, (392, y, 412, y + 12), 2, fill="#59616b")
        mask = Image.new("L", im.size, 0)
        self._rr(ImageDraw.Draw(mask), (24, 50, 344, 180), 28, fill=255)
        return im, mask

    def render(self, progress, led):
        im = self.base.copy()
        body = Image.new("RGBA", im.size, INK)
        bd = ImageDraw.Draw(body)
        fill_x = int((24 + 320 * max(0.0, min(progress, 1.0))) * SS)
        if progress > 0:
            bd.rectangle([0, 0, fill_x, DEV_H * SS], fill=RED)
        bd.rectangle([0, 58 * SS, DEV_W * SS, 60 * SS], fill="#ffffff1c")
        im.paste(body, (0, 0), self.mask)
        d = ImageDraw.Draw(im)
        # дырка под шнурок
        d.ellipse([40 * SS, 105 * SS, 60 * SS, 125 * SS], fill=PAPER, outline="#0b162240", width=SS)
        # наклейка с лого
        self._rr(d, (74, 70, 296, 160), 12, fill=CARD)
        lx = 86 * SS
        im.paste(self.logo, (lx, 86 * SS), self.logo)
        d.text((lx + self.logo.width + 12 * SS, 115 * SS), "ЫвакОС", font=self.title, fill=INK, anchor="lm")
        # светодиод со свечением
        if led != LED_OFF:
            glow = Image.new("L", im.size, 0)
            ImageDraw.Draw(glow).ellipse([302 * SS, 99 * SS, 334 * SS, 131 * SS], fill=170)
            glow = glow.filter(ImageFilter.GaussianBlur(6 * SS))
            im.paste(Image.new("RGBA", im.size, led), (0, 0), glow)
        d.ellipse([312 * SS, 109 * SS, 324 * SS, 121 * SS], fill=led, outline="#0b1622", width=SS)
        return im.resize((DEV_W, DEV_H), Image.LANCZOS)


# ---------- диски ----------

def list_drives():
    cols = "NAME,PATH,SIZE,MODEL,VENDOR,TRAN,RM,HOTPLUG,TYPE,MOUNTPOINTS,PARTLABEL"
    try:
        out = subprocess.run(["lsblk", "-J", "-b", "-o", cols],
                             capture_output=True, text=True, timeout=5, check=True).stdout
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
        if any(m in ("/", "/boot", "/boot/efi", "/home", "/usr") for m in mounts):
            continue
        labels = [p.get("partlabel") for p in parts]
        name = " ".join(x.strip() for x in (d.get("vendor"), d.get("model")) if x and x.strip())
        drives.append({
            "path": d["path"],
            "name": name or d["name"],
            "size": int(d["size"]),
            "mounted": [p["path"] for p in nodes if any(p.get("mountpoints") or [])],
            "yvak": len(labels) >= 2 and labels[1] == "YVAK",
        })
    return drives


# ---------- окно ----------

class FlashApp:
    def __init__(self, root):
        self.root = root
        self.art = DeviceArt()
        self.events = queue.Queue()
        self.drives = []
        self.choice = tk.StringVar()
        self.mode = tk.StringVar(value="all")
        self.eject = tk.BooleanVar(value=True)
        self.busy = False
        self.progress = 0.0
        self.led = LED_OFF
        self.stage = None
        self.samples = []
        self.started = 0.0
        self.photo = None
        self._ui()
        self._refresh()
        self._tick()

    # --- разметка ---
    def _ui(self):
        r = self.root
        r.title("ЫвакОС: запись на флешку")
        r.configure(bg=PAPER)
        r.minsize(1080, 720)
        try:
            self.icon = ImageTk.PhotoImage(Image.open(LOGO).resize((64, 64)))
            r.iconphoto(True, self.icon)
        except (OSError, tk.TclError):
            pass
        self.f_h = ("Roboto", 13, "bold")
        self.f_n = ("Roboto", 11)
        self.f_s = ("Roboto", 10)
        self._left(r)
        self._right(r)

    def _left(self, r):
        left = tk.Frame(r, bg=PAPER)
        left.pack(side="left", fill="both", expand=True, padx=(28, 12), pady=24)
        self.canvas = tk.Label(left, bg=PAPER, bd=0)
        self.canvas.pack(pady=(10, 6))
        self.pct = tk.Label(left, text="", font=("Roboto", 30, "bold"), fg=INK, bg=PAPER)
        self.pct.pack()
        self.stage_lbl = tk.Label(left, text="", font=self.f_h, fg=INK_SOFT, bg=PAPER)
        self.stage_lbl.pack()
        self.stats = tk.Label(left, text="", font=self.f_n, fg=INK_SOFT, bg=PAPER)
        self.stats.pack(pady=(4, 12))
        steps = tk.Frame(left, bg=PAPER)
        steps.pack(fill="x", padx=60)
        self.step_rows = {}
        for key, title, _ in STAGES:
            row = tk.Frame(steps, bg=PAPER)
            row.pack(fill="x", pady=1)
            mark = tk.Label(row, text="○", width=2, font=self.f_n, fg=INK_SOFT, bg=PAPER)
            mark.pack(side="left")
            name = tk.Label(row, text=title, font=self.f_n, fg=INK_SOFT, bg=PAPER, anchor="w")
            name.pack(side="left")
            info = tk.Label(row, text="", font=self.f_s, fg=INK_SOFT, bg=PAPER, anchor="e")
            info.pack(side="right")
            self.step_rows[key] = (mark, name, info)

    def _right(self, r):
        right = tk.Frame(r, bg=PAPER_DARK, width=460)
        right.pack(side="right", fill="y")
        right.pack_propagate(False)
        pad = {"padx": 22}
        tk.Label(right, text="Флешка", font=self.f_h, fg=INK, bg=PAPER_DARK, anchor="w").pack(fill="x", pady=(26, 8), **pad)
        self.drive_box = tk.Frame(right, bg=PAPER_DARK)
        self.drive_box.pack(fill="x", **pad)
        tk.Label(right, text="Что записать", font=self.f_h, fg=INK, bg=PAPER_DARK, anchor="w").pack(fill="x", pady=(22, 6), **pad)
        self.mode_all = self._radio(right, "Весь образ", "all")
        self.mode_sys = self._radio(right, "Только систему, данные оставить", "system")
        tk.Checkbutton(right, text="Извлечь после записи", variable=self.eject, font=self.f_n, fg=INK,
                       bg=PAPER_DARK, activebackground=PAPER_DARK, selectcolor=PAPER, anchor="w",
                       highlightthickness=0, bd=0).pack(fill="x", pady=(10, 0), **pad)
        self.go = tk.Button(right, text="Записать", font=("Roboto", 14, "bold"), fg="white", bg=RED,
                            activebackground=RED_DARK, activeforeground="white", disabledforeground="white",
                            relief="flat", bd=0, cursor="hand2", command=self.start)
        self.go.pack(fill="x", pady=(24, 10), ipady=10, **pad)
        self.log = tk.Text(right, height=10, font=("DejaVu Sans Mono", 8), fg=INK_SOFT, bg=PAPER,
                           relief="flat", bd=0, wrap="char", highlightthickness=0, padx=8, pady=6)
        self.log.pack(fill="both", expand=True, pady=(6, 22), **pad)
        self.log.configure(state="disabled")

    def _radio(self, parent, text, value):
        b = tk.Radiobutton(parent, text=text, variable=self.mode, value=value, font=self.f_n, fg=INK,
                           bg=PAPER_DARK, activebackground=PAPER_DARK, selectcolor=PAPER, anchor="w",
                           justify="left", wraplength=340, highlightthickness=0, bd=0)
        b.pack(fill="x", padx=22, pady=1)
        return b

    # --- список флешек ---
    def _refresh(self):
        if not self.busy:
            drives = list_drives()
            changed = [d["path"] for d in drives] != [d["path"] for d in self.drives]
            self.drives = drives
            if changed or not self.drive_box.winfo_children():
                self._draw_drives()
            self._update_mode()
        self.root.after(REFRESH_MS, self._refresh)

    def _draw_drives(self):
        for w in self.drive_box.winfo_children():
            w.destroy()
        paths = [d["path"] for d in self.drives]
        if self.choice.get() not in paths:
            self.choice.set(paths[0] if len(paths) == 1 else "")
        if not self.drives:
            tk.Label(self.drive_box, text="Вставь флешку", font=self.f_n, fg=INK_SOFT, bg=PAPER_DARK,
                     anchor="w").pack(fill="x", pady=8)
            return
        self.drive_btns = {}
        for d in self.drives:
            text = f"{d['name']}\n{human(d['size'])}   {d['path']}"
            b = tk.Radiobutton(self.drive_box, text=text, variable=self.choice, value=d["path"], indicatoron=0,
                               font=self.f_n, fg=INK, bg=PAPER, selectcolor=INK, activebackground=CARD,
                               justify="left", anchor="w", relief="flat", bd=0, padx=14, pady=8,
                               offrelief="flat", overrelief="flat", cursor="hand2", command=self._update_mode)
            b.pack(fill="x", pady=3)
            self.drive_btns[d["path"]] = b

    def _drive(self):
        return next((d for d in self.drives if d["path"] == self.choice.get()), None)

    def _update_mode(self):
        d = self._drive()
        for path, b in getattr(self, "drive_btns", {}).items():
            sel = path == self.choice.get()
            b.configure(fg="white" if sel else INK, activeforeground="white" if sel else INK,
                        activebackground=INK if sel else CARD)
        can_keep = bool(d and d["yvak"])
        self.mode_sys.configure(state="normal" if can_keep and not self.busy else "disabled")
        if not can_keep and self.mode.get() == "system":
            self.mode.set("all")
        ready = bool(d) and not self.busy
        self.go.configure(state="normal" if ready else "disabled", bg=RED if ready else RED_PALE)

    # --- запуск ---
    def start(self):
        d = self._drive()
        if not d or self.busy:
            return
        mode = self.mode.get()
        if mode == "all" and not messagebox.askyesno(
                "Запись", f"Всё на {d['name']} ({human(d['size'])}) будет стёрто. Продолжить?", icon="warning"):
            return
        self.busy = True
        self.started = time.monotonic()
        self.progress = 0.0
        self.stage = None
        for key, _, _ in STAGES:
            self._mark(key, "wait")
            self.step_rows[key][2].configure(text="")
        if not self.eject.get():
            self._mark("eject", "skip")
        self._update_mode()
        self.log.configure(state="normal")
        self.log.delete("1.0", "end")
        self.log.configure(state="disabled")
        threading.Thread(target=self._job, args=(dict(d), mode, self.eject.get()), daemon=True).start()

    # Фоновая работа: с окном общается только через очередь.
    def _job(self, drive, mode, eject):
        put = self.events.put
        try:
            put(("stage", "build"))
            if not self._run(["make", "-C", ROOT, "usb"], put):
                raise RuntimeError("сборка не удалась")
            img = IMG_ALL if mode == "all" else IMG_SYSTEM
            put(("stage", "unmount"))
            for part in drive["mounted"]:
                if not self._run(["udisksctl", "unmount", "-b", part], put):
                    raise RuntimeError(f"не отключить {part}")
            self._write(img, drive["path"], mode, put)
            if eject:
                put(("stage", "eject"))
                self._run(["udisksctl", "power-off", "-b", drive["path"]], put)
            put(("done", None))
        except (RuntimeError, OSError) as e:
            put(("error", str(e)))

    @staticmethod
    def _run(cmd, put):
        put(("log", "$ " + " ".join(cmd)))
        try:
            p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        except OSError as e:
            put(("log", str(e)))
            return False
        for line in p.stdout:
            put(("log", line.rstrip()))
        return p.wait() == 0

    @staticmethod
    def _write(img, dev, mode, put):
        cmd = ["pkexec", sys.executable, HELPER, img, dev, mode]
        put(("log", "$ " + " ".join(cmd)))
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        err = None
        for line in p.stdout:
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "stage":
                if parts[1] in ("write", "sync", "verify"):
                    put(("stage", parts[1]))
            elif parts[0] == "prog":
                put(("prog", (int(parts[1]), int(parts[2]))))
            elif parts[0] == "error":
                err = line[len("error"):].strip()
            elif parts[0] != "done":
                put(("log", line.rstrip()))
        code = p.wait()
        if code in (126, 127) and not err:
            raise RuntimeError("доступ не дан")
        if code != 0 or err:
            raise RuntimeError(err or f"запись завершилась с кодом {code}")

    # --- отрисовка ---
    def _tick(self):
        try:
            while True:
                self._on_event(*self.events.get_nowait())
        except queue.Empty:
            pass
        if self.busy:
            blink = int(time.monotonic() * 6) % 2 == 0
            self.led = LED_BUSY if blink or self.stage not in ("write", "verify") else LED_OFF
        self.photo = ImageTk.PhotoImage(self.art.render(self.progress, self.led))
        self.canvas.configure(image=self.photo)
        self.root.after(TICK_MS, self._tick)

    def _on_event(self, kind, val):
        if kind == "log":
            self.log.configure(state="normal")
            self.log.insert("end", val + "\n")
            self.log.see("end")
            self.log.configure(state="disabled")
        elif kind == "stage":
            if self.stage:
                self._mark(self.stage, "ok")
            self.stage = val
            self.samples = []
            self._mark(val, "run")
            self.progress = self._base_progress(val)
            self._show(self._title(val), "")
        elif kind == "prog":
            self._on_progress(*val)
        elif kind == "done":
            if self.stage:
                self._mark(self.stage, "ok")
            self._finish(True, "Готово")
        elif kind == "error":
            if self.stage:
                self._mark(self.stage, "fail")
            self._finish(False, val)

    def _on_progress(self, done, total):
        now = time.monotonic()
        self.samples.append((now, done))
        while len(self.samples) > 2 and now - self.samples[0][0] > SPEED_WINDOW:
            self.samples.pop(0)
        frac = done / total if total else 1.0
        weight = next(w for k, _, w in STAGES if k == self.stage)
        self.progress = self._base_progress(self.stage) + weight * frac
        t0, d0 = self.samples[0]
        speed = (done - d0) / (now - t0) if now > t0 else 0
        line = f"{human(done)} из {human(total)}"
        if speed > 0:
            line += f"   {human(speed)}/с   осталось {clock((total - done) / speed)}"
        self._show(self._title(self.stage), line)
        self.step_rows[self.stage][2].configure(text=f"{int(frac * 100)}%")

    def _finish(self, ok, text):
        self.busy = False
        self.led = LED_OK if ok else LED_ERR
        if ok:
            self.progress = 1.0
        self.stage = None
        self._show(text, f"за {clock(time.monotonic() - self.started)}" if ok else "")
        self._update_mode()

    @staticmethod
    def _base_progress(key):
        acc = 0.0
        for k, _, w in STAGES:
            if k == key:
                return acc
            acc += w
        return acc

    @staticmethod
    def _title(key):
        return next(t for k, t, _ in STAGES if k == key)

    def _show(self, stage, stats):
        self.pct.configure(text=f"{int(self.progress * 100)}%" if self.started else "")
        self.stage_lbl.configure(text=stage, fg=RED if self.led == LED_ERR else INK_SOFT)
        self.stats.configure(text=stats)

    def _mark(self, key, state):
        mark, name, _ = self.step_rows[key]
        sym, col = MARKS[state]
        mark.configure(text=sym, fg=col)
        name.configure(fg=INK if state in ("run", "ok", "fail") else INK_SOFT)


def main():
    root = tk.Tk()
    FlashApp(root)
    root.mainloop()


if __name__ == "__main__":
    main()
