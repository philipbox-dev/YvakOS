#!/usr/bin/env python3
# ЫвакОС - стенд без окна: QEMU, управление через QMP.
#   q.py start [ядер]  | stop | key ctrl+alt+t ... | type текст | shot имя
#   q.py click x y [left|right|middle|wheel-up|wheel-down] | dclick x y | move x y | serial [N]
# Образ берётся из $ISO (по умолчанию ~/.cache/yvak-g/build/yvakos.iso), снимки и журнал
# пишутся в $STEND_OUT (по умолчанию /tmp/yvak-stend). Мышь: MACH=q35 (VMMouse), координаты
# в точках экрана W x H (по умолчанию 1920x1080).
# FW=bios-256k.bin - старый BIOS (SeaBIOS) вместо UEFI. USBHC= - без xHCI, остальное в QEXTRA.
import json, os, socket, subprocess, sys, time
OUT = os.environ.get('STEND_OUT', '/tmp/yvak-stend')
os.makedirs(OUT, exist_ok=True)
SOCK = OUT + '/qmp.sock'
G = os.path.expanduser('~/.cache/yvak-g')
OVMF = next(p for p in ['/usr/share/ovmf/x64/OVMF.4m.fd', '/usr/share/edk2/x64/OVMF.4m.fd',
            '/usr/share/edk2-ovmf/x64/OVMF.4m.fd', '/usr/share/OVMF/OVMF.4m.fd', '/usr/share/OVMF/OVMF_CODE.fd'] if os.path.exists(p))

def qmp(cmd, **args):
    s = socket.socket(socket.AF_UNIX); s.connect(SOCK); f = s.makefile('rw')
    f.readline(); f.write(json.dumps({'execute': 'qmp_capabilities'}) + '\n'); f.flush(); f.readline()
    f.write(json.dumps({'execute': cmd, 'arguments': args}) + '\n'); f.flush()
    while True:
        r = json.loads(f.readline())
        if 'return' in r or 'error' in r: break
    s.close(); return r

KEYMAP = {' ': 'spc', '\n': 'ret', '-': 'minus', '=': 'equal', '.': 'dot', ',': 'comma', '/': 'slash', ';': 'semicolon',
          "'": 'apostrophe', '[': 'bracket_left', ']': 'bracket_right', '\\': 'backslash', '`': 'grave_accent'}
SHIFT = {'_': 'minus', '+': 'equal', '>': 'dot', '<': 'comma', '?': 'slash', ':': 'semicolon', '"': 'apostrophe', '|': 'backslash',
         '~': 'grave_accent', '!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7', '*': '8', '(': '9', ')': '0',
         '{': 'bracket_left', '}': 'bracket_right'}

def keys(k, hold=40): qmp('send-key', keys=[{'type': 'qcode', 'data': x} for x in k], **{'hold-time': hold})
def pos(x, y):
    W = int(os.environ.get('W', '1920')); H = int(os.environ.get('H', '1080'))
    qmp('input-send-event', events=[{'type': 'abs', 'data': {'axis': 'x', 'value': x * 32767 // W}},
                                    {'type': 'abs', 'data': {'axis': 'y', 'value': y * 32767 // H}}])
def btn(b, down): qmp('input-send-event', events=[{'type': 'btn', 'data': {'down': down, 'button': b}}])

a = sys.argv[1:]
c = a[0]
if c == 'start':
    disk = OUT + '/disk.img'
    if not os.path.exists(disk): subprocess.run(['truncate', '-s', '64M', disk])
    try: os.unlink(SOCK)
    except OSError: pass
    log = open(OUT + '/serial.log', 'w')
    subprocess.Popen(['qemu-system-x86_64', '-machine', os.environ.get('MACH', 'q35,vmport=off'), '-accel', 'kvm', '-cpu', 'host',
        '-m', '6G', '-smp', a[1] if len(a) > 1 else '4', '-display', 'none', '-vga', os.environ.get('VGA', 'std'),
        '-serial', 'stdio', '-no-reboot', '-qmp', 'unix:' + SOCK + ',server,nowait',
        '-device', 'intel-hda', '-audiodev', os.environ.get('AUDIODEV', 'none,id=snd0'), '-device', os.environ.get('HDACODEC', 'hda-output') + ',audiodev=snd0',
        *os.environ.get('USBHC', '-device qemu-xhci,id=xhci -device usb-kbd').split(),
        '-bios', os.environ.get('FW', OVMF), '-cdrom', os.environ.get('ISO', G + '/build/yvakos.iso'),
        '-drive', 'id=disk,if=none,file=' + disk + ',format=raw', '-device', 'ide-hd,drive=disk'] + os.environ.get('QEXTRA', '').split(),
        stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, start_new_session=True)
    time.sleep(1)
elif c == 'key':
    for k in a[1:]: keys(k.split('+')); time.sleep(0.08)
elif c == 'type':
    for ch in ' '.join(a[1:]):
        if ch in SHIFT: keys(['shift', SHIFT[ch]])
        elif ch.isupper(): keys(['shift', ch.lower()])
        else: keys([KEYMAP.get(ch, ch)])
        # Не быстрее, чем QEMU отпускает клавиши (hold 40 мс): у него в очереди ввода
        # предел 50 событий, лишние выбрасываются молча - буквы пропадали, Shift залипал.
        time.sleep(0.07)
elif c == 'shot':
    ppm = OUT + '/' + a[1] + '.ppm'
    # Третье слово - другой экран: id устройства из QEXTRA.
    qmp('screendump', filename=ppm, **({'device': a[2]} if len(a) > 2 else {})); time.sleep(0.3)
    subprocess.run(['magick', ppm, OUT + '/' + a[1] + '.png']); os.unlink(ppm)
elif c == 'click':
    pos(int(a[1]), int(a[2])); time.sleep(0.1)
    b = a[3] if len(a) > 3 else 'left'
    btn(b, True); time.sleep(0.08); btn(b, False)
elif c == 'move':
    pos(int(a[1]), int(a[2]))
elif c == 'dclick':
    pos(int(a[1]), int(a[2])); time.sleep(0.1)
    for _ in range(2): btn('left', True); time.sleep(0.04); btn('left', False); time.sleep(0.06)
elif c == 'drag':
    # drag X1 Y1 X2 Y2: нажать левую, протащить по шагам, отпустить
    x1, y1, x2, y2 = map(int, a[1:5])
    pos(x1, y1); time.sleep(0.1); btn('left', True); time.sleep(0.1)
    for i in range(1, 11):
        pos(x1 + (x2 - x1) * i // 10, y1 + (y2 - y1) * i // 10); time.sleep(0.04)
    time.sleep(0.1); btn('left', False)
elif c == 'circle':
    # circle CX CY R [ШАГОВ] [ЯЙЦО]: обвести круг левой кнопкой одним движением.
    # ЯЙЦО - сколько точек добавить к радиусу по горизонтали (кривой круг для проверки оценки).
    import math
    cx, cy, r = int(a[1]), int(a[2]), int(a[3])
    n = int(a[4]) if len(a) > 4 else 60
    egg = int(a[5]) if len(a) > 5 else 0
    pos(cx + r + egg, cy); time.sleep(0.1); btn('left', True); time.sleep(0.05)
    for i in range(1, n + 1):
        t = 2 * math.pi * i / n
        pos(int(cx + (r + egg) * math.cos(t)), int(cy + r * math.sin(t))); time.sleep(0.015)
    time.sleep(0.05); btn('left', False)
elif c == 'wheel':
    # wheel X Y N: N щелчков колеса вниз (отрицательное - вверх)
    pos(int(a[1]), int(a[2])); time.sleep(0.1)
    k = int(a[3]) if len(a) > 3 else 1
    b = 'wheel-down' if k > 0 else 'wheel-up'
    for _ in range(abs(k)): btn(b, True); time.sleep(0.03); btn(b, False); time.sleep(0.05)
elif c == 'stop':
    try: qmp('quit')
    except OSError: pass
elif c == 'serial':
    print(''.join(open(OUT + '/serial.log', errors='replace').readlines()[-(int(a[1]) if len(a) > 1 else 30):]))
