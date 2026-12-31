#!/usr/bin/env python3
"""Клавиатура Bluetooth для стенда: эмулятор адаптера и эфира Bumble, сам адаптер на USB подаёт usbbt.

btkeys.py СОКЕТ_HCI [случай]   случаи те же, что в tests/test_bt.py: le, show, compare, enter, classic...
Команды строкой: type текст | sleep | wake | number (цифры с экрана системы) | quit
"""
import asyncio, os, sys, tempfile
sys.argv, args = [sys.argv[0]], sys.argv[1:]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tests'))
import test_bt as T
from bumble import hci, hid
from bumble.device import Device, DeviceConfiguration
from bumble.link import LocalLink
from bumble.pairing import PairingConfig, PairingDelegate as D
from bumble.transport import open_transport

IO = {'le': D.NO_OUTPUT_NO_INPUT, 'show': D.KEYBOARD_INPUT_ONLY, 'compare': D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, 'enter': D.DISPLAY_OUTPUT_ONLY,
      'classic': D.NO_OUTPUT_NO_INPUT, 'classiccmp': D.DISPLAY_OUTPUT_AND_YES_NO_INPUT,
      'phone': D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, 'headphones': D.NO_OUTPUT_NO_INPUT}


class Hands(D):
    def __init__(self, io): super().__init__(io); self.typed = asyncio.Queue()
    async def confirm(self, auto=False): return True
    async def compare_numbers(self, n, digits): print(f'ЦИФРЫ {n:06d}', flush=True); return True
    async def get_number(self): print('НАБРАТЬ', flush=True); return int(await self.typed.get())
    async def display_number(self, n, digits): print(f'ЦИФРЫ {n:06d}', flush=True)


async def main():
    path, case = args[0], args[1] if len(args) > 1 else 'le'
    gadget = case in ('phone', 'headphones')
    classic = case.startswith('classic') or gadget
    if os.path.exists(path): os.unlink(path)
    link, tmp = LocalLink(), tempfile.mkdtemp()
    server = asyncio.ensure_future(open_transport(f'unix-server:{path}'))
    t = await server
    c1 = T.Radio('ours', host_source=t.source, host_sink=t.sink, link=link, public_address=T.OURS)
    c2 = T.Radio('theirs', link=link, public_address=T.THEIRS)
    c1.peer, c2.peer, c2.classic = c2, c1, classic
    for c in (c1, c2): c.le_features &= ~hci.LeFeatureMask.LE_EXTENDED_ADVERTISING
    c1.random_address = hci.Address(T.OURS, hci.Address.PUBLIC_DEVICE_ADDRESS)
    dev = Device.from_config_with_hci(DeviceConfiguration(name='Клавиатура', address=hci.Address(T.THEIRS), class_of_device=0x002540,
        classic_enabled=classic, le_enabled=not classic, keystore='JsonKeyStore:' + os.path.join(tmp, 'keys.json')), c2, c2)
    hands = Hands(IO[case])
    dev.pairing_config_factory = lambda _: PairingConfig(sc=True, mitm=IO[case] != D.NO_OUTPUT_NO_INPUT, bonding=True, delegate=hands)
    dev.on('connection', lambda c: print('СВЯЗЬ', flush=True))
    if gadget:
        c2.cod = bytes([0x0C, 0x02, 0x5A]) if case == 'phone' else bytes([0x04, 0x04, 0x24])
        import btgadget
        send = None
        command = await btgadget.build(T, dev, case)
        await dev.power_on(); await dev.set_connectable(True); await dev.set_discoverable(True)
    elif classic:
        dev.sdp_service_records = T.sdp_record(); kb = hid.Device(dev)
        await dev.power_on(); await dev.set_connectable(True); await dev.set_discoverable(True)
        async def send(r): kb.send_data(b'\x01' + r)
    else:
        rep = T.le_keyboard(dev)
        await dev.power_on(); await T.advertise(dev)
        async def send(r): await dev.notify_subscribers(rep, r)
    print('ГОТОВ', flush=True)
    reader = asyncio.StreamReader()
    await asyncio.get_running_loop().connect_read_pipe(lambda: asyncio.StreamReaderProtocol(reader), sys.stdin)
    while line := (await reader.readline()).decode().rstrip('\n'):
        w, _, text = line.partition(' ')
        if gadget and w not in ('sleep', 'quit'): await command(w, text)
        elif w == 'type':
            for ch in text + '\n':
                k = 4 + ord(ch) - 97 if ch.isalpha() else 0x28 if ch == '\n' else 0x2C if ch == ' ' else 0x27 if ch == '0' else 0x1E + int(ch) - 1
                await send(bytes([0, 0, k, 0, 0, 0, 0, 0])); await asyncio.sleep(.02)
                await send(bytes(8)); await asyncio.sleep(.02)
        elif w == 'sleep':
            for c in list(dev.connections.values()): await c.disconnect()
        elif w == 'wake' and not classic: await T.advertise(dev)
        elif w == 'number': hands.typed.put_nowait(text)
        elif w == 'quit': break

asyncio.run(main())
