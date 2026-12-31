#!/usr/bin/env python3
"""Bluetooth вживую: наш хост (test_bt СОКЕТ) против чужого стека Bumble.

Нужен пакет bumble: python -m venv v; v/bin/pip install bumble; v/bin/python tests/test_bt.py build/tests/test_bt
Адаптеры и эфир эмулирует Bumble, железо не нужно. Аргументы после программы - какие случаи гнать.
"""
import asyncio, logging, os, sys, tempfile
from bumble import hci, hid, l2cap, sdp, gatt, a2dp, avdtp, avrcp, avc, rfcomm
from bumble.controller import Controller
from bumble.core import AdvertisingData, BT_HUMAN_INTERFACE_DEVICE_SERVICE, BT_HIDP_PROTOCOL_ID, BT_L2CAP_PROTOCOL_ID, BT_BR_EDR_TRANSPORT
from bumble.device import Device, DeviceConfiguration, AdvertisingType
from bumble.host import Host
from bumble.link import LocalLink
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport import open_transport

KEYS = bytes.fromhex('05010906a101850175019508050719e029e71500250181029501750881037505950105081901290591029501750391039506750815002565050719002965 8100c0'.replace(' ', ''))
OURS, THEIRS = 'C0:11:22:33:44:55', 'E0:AA:BB:CC:DD:EE'


class Radio(Controller):
    """Адаптер Bumble плюс команды, которых в нём нет: шифрование обычной связи и отказ от поиска."""
    peer, classic, cod = None, False, bytes([0x40, 0x25, 0])
    acl_data_packet_length, total_num_acl_data_packets = 1021, 8                   # как у настоящих адаптеров

    def on_hci_command(self, command):
        if isinstance(command, hci.HCI_SyncCommand): return super().on_hci_command(command)
        if command.op_code == hci.HCI_INQUIRY_COMMAND and self.peer.classic:
            self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, command.op_code)
            name = 'Клавиатура'.encode()
            eir = (bytes([len(name) + 1, 9]) + name).ljust(240, b'\0')
            addr = bytes(hci.Address(THEIRS))
            self.host.on_packet(bytes([4, 0x2F, 255, 1]) + addr + bytes([1, 0]) + self.peer.cod + bytes([0x34, 0x12, 0xC8]) + eir)
            self.host.on_packet(bytes([4, 1, 1, 0]))
            return
        self._send_hci_command_status(hci.HCI_ErrorCode.UNKNOWN_HCI_COMMAND_ERROR, command.op_code)

    # Bumble каждый раз сопрягает заново. Настоящий адаптер сначала просит сохранённый ключ у обеих сторон.
    key = None
    def on_hci_authentication_requested_command(self, command):
        self.auth = command
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, command.op_code)
        link = self.find_classic_connection_by_handle(command.connection_handle)
        self.key = self.peer.key = None
        self.send_hci_packet(hci.HCI_Link_Key_Request_Event(bd_addr=link.peer_address))

    def on_hci_link_key_request_reply_command(self, command):
        self.key = bytes(command.link_key)
        if hasattr(self, 'auth'):                                                  # мы начали, теперь вопрос второй стороне
            link = next(iter(self.peer.classic_connections.values()))
            self.peer.send_hci_packet(hci.HCI_Link_Key_Request_Event(bd_addr=link.peer_address))
        else: self.peer.judged(self.key)
        return hci.HCI_StatusAndAddressReturnParameters(status=0, bd_addr=command.bd_addr)

    def on_hci_link_key_request_negative_reply_command(self, command):
        if hasattr(self, 'auth'): asyncio.get_running_loop().call_soon(self.fresh)
        else: self.peer.judged(None)
        return hci.HCI_StatusAndAddressReturnParameters(status=0, bd_addr=command.bd_addr)

    def fresh(self):
        """Ключа нет: обычное сопряжение, ответ на команду уже ушёл."""
        a = self.auth; del self.auth
        link = self.find_classic_connection_by_handle(a.connection_handle)
        if not link: return
        link.ssp_state.is_initiator = True
        self.send_hci_packet(hci.HCI_IO_Capability_Request_Event(bd_addr=link.peer_address))

    def judged(self, key):
        a = self.auth; del self.auth
        self.send_hci_packet(hci.HCI_Authentication_Complete_Event(status=0 if key == self.key else 0x06 if key is None else 0x05, connection_handle=a.connection_handle))

    def on_hci_set_connection_encryption_command(self, command):
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, command.op_code)
        for c in (self, self.peer):
            for link in c.classic_connections.values():
                c.send_hci_packet(hci.HCI_Encryption_Change_Event(status=0, connection_handle=link.handle, encryption_enabled=1))


class Ours:
    """Наш хост отдельным процессом."""
    def __init__(self, proc):
        self.p, self.lines, self.new = proc, [], asyncio.Event()

    async def pump(self):
        while line := await self.p.stdout.readline():
            self.lines.append(line.decode().rstrip()); self.new.set()
        self.lines.append('КОНЕЦ'); self.new.set()

    def say(self, text): self.p.stdin.write((text + '\n').encode())

    async def wait(self, *starts, since=0, limit=8):
        async def look():
            while True:
                for i, l in enumerate(self.lines[since:]):
                    if any(l.startswith(s) for s in starts): return since + i, l
                    if l == 'КОНЕЦ': raise RuntimeError('наш хост завершился')
                self.new.clear(); await self.new.wait()
        try: return await asyncio.wait_for(look(), limit)
        except asyncio.TimeoutError: raise RuntimeError(f'не дождался {starts}')


class Hands(PairingDelegate):
    """Человек у клавиатуры: цифры берёт с нашего экрана."""
    def __init__(self, io, ours): super().__init__(io); self.ours = ours; self.shown = None
    async def confirm(self, auto=False): return True
    async def compare_numbers(self, number, digits):
        _, l = await self.ours.wait('ASK 1')
        ok = int(l.split()[2]) == number
        self.ours.say('yes' if ok else 'no')
        return ok
    async def get_number(self):
        _, l = await self.ours.wait('ASK 2')
        return int(l.split()[2])
    async def display_number(self, number, digits):
        self.shown = number
        await self.ours.wait('ASK 3')
        self.ours.say(f'enter {number}')


def le_keyboard(dev):
    P = gatt.Characteristic.Properties; S = gatt.Characteristic
    enc = S.READABLE | S.READ_REQUIRES_ENCRYPTION
    rep = gatt.Characteristic(gatt.GATT_REPORT_CHARACTERISTIC, P.READ | P.NOTIFY, enc, bytes(8),
                              [gatt.Descriptor(gatt.GATT_REPORT_REFERENCE_DESCRIPTOR, S.READABLE, bytes([1, 1]))])
    dev.add_services([gatt.Service(gatt.GATT_DEVICE_INFORMATION_SERVICE, [gatt.Characteristic(gatt.GATT_MANUFACTURER_NAME_STRING_CHARACTERISTIC, P.READ, S.READABLE, b'Test')]),
        gatt.Service(gatt.GATT_HUMAN_INTERFACE_DEVICE_SERVICE, [
        gatt.Characteristic(gatt.GATT_PROTOCOL_MODE_CHARACTERISTIC, P.READ, S.READABLE, bytes([1])),
        gatt.Characteristic(gatt.GATT_HID_INFORMATION_CHARACTERISTIC, P.READ, S.READABLE, bytes([0x11, 1, 0, 3])),
        gatt.Characteristic(gatt.GATT_HID_CONTROL_POINT_CHARACTERISTIC, P.WRITE_WITHOUT_RESPONSE, S.WRITEABLE, bytes(1)),
        gatt.Characteristic(gatt.GATT_REPORT_MAP_CHARACTERISTIC, P.READ, enc, KEYS), rep])])
    return rep


async def advertise(dev):
    ad = bytes(AdvertisingData([(AdvertisingData.COMPLETE_LOCAL_NAME, 'Клавиатура'.encode()),
        (AdvertisingData.INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS, bytes(gatt.GATT_HUMAN_INTERFACE_DEVICE_SERVICE)),
        (AdvertisingData.APPEARANCE, bytes([0xC1, 3]))]))
    dev.advertising_data = ad
    await dev.start_advertising(advertising_type=AdvertisingType.UNDIRECTED_CONNECTABLE_SCANNABLE, auto_restart=False)


def sdp_record():
    E = sdp.DataElement; A = sdp.ServiceAttribute
    def proto(psm): return E.sequence([E.sequence([E.uuid(BT_L2CAP_PROTOCOL_ID), E.unsigned_integer_16(psm)]), E.sequence([E.uuid(BT_HIDP_PROTOCOL_ID)])])
    return {0x10001: [A(sdp.SDP_SERVICE_RECORD_HANDLE_ATTRIBUTE_ID, E.unsigned_integer_32(0x10001)),
        A(sdp.SDP_BROWSE_GROUP_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(sdp.SDP_PUBLIC_BROWSE_ROOT)])),
        A(sdp.SDP_SERVICE_CLASS_ID_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(BT_HUMAN_INTERFACE_DEVICE_SERVICE)])),
        A(sdp.SDP_PROTOCOL_DESCRIPTOR_LIST_ATTRIBUTE_ID, proto(0x11)),
        A(sdp.SDP_ADDITIONAL_PROTOCOL_DESCRIPTOR_LIST_ATTRIBUTE_ID, E.sequence([proto(0x13)])),
        A(0x0206, E.sequence([E.sequence([E.unsigned_integer_8(0x22), E.text_string(KEYS)])]))]}


async def world(case, work, io, sc=True, classic=False):
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, 'hci')
        link = LocalLink()
        server = asyncio.ensure_future(open_transport(f'unix-server:{path}'))
        t = await server
        c1 = Radio('ours', host_source=t.source, host_sink=t.sink, link=link, public_address=OURS)
        proc = await asyncio.create_subprocess_exec(sys.argv[1], path, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        ours = Ours(proc); pump = asyncio.ensure_future(ours.pump())
        c2 = Radio('theirs', link=link, public_address=THEIRS)
        c1.peer, c2.peer, c2.classic = c2, c1, classic
        for c in (c1, c2): c.le_features &= ~hci.LeFeatureMask.LE_EXTENDED_ADVERTISING   # старые команды - старые отчёты
        c1.random_address = hci.Address(OURS, hci.Address.PUBLIC_DEVICE_ADDRESS)   # LocalLink подписывает данные LE только им
        dev = Device.from_config_with_hci(DeviceConfiguration(name='Клавиатура', address=hci.Address(THEIRS), class_of_device=0x002540,
            classic_enabled=classic, le_enabled=not classic, keystore='JsonKeyStore:' + os.path.join(tmp, 'keys.json')), c2, c2)
        dev.radio = c2
        hands = Hands(io, ours)
        if not sc:
            # Bumble кладёт выданный им самим ключ в ltk_central, а ищет в ltk_peripheral. Ищем по номеру, как настоящие.
            plain = dev.host.long_term_key_provider
            async def by_number(handle, rand, ediv):
                keys = await dev.keystore.get(str(dev.lookup_connection(handle).peer_address))
                k = keys and keys.ltk_central
                return k.value if k and (k.rand, k.ediv) == (rand, ediv) else await plain(handle, rand, ediv)
            dev.host.long_term_key_provider = by_number
        dev.pairing_config_factory = lambda _: PairingConfig(sc=sc, mitm=io != PairingDelegate.NO_OUTPUT_NO_INPUT, bonding=True, delegate=hands)
        try:
            await ours.wait('READY')
            await work(ours, dev)
            print(f'  {case}: ок'); return True
        except Exception as e:
            print(f'  {case}: ПРОВАЛ {type(e).__name__} {e}\n    ' + '\n    '.join(ours.lines[-25:])); return False
        finally:
            if proc.returncode is None: proc.kill()
            await proc.wait(); pump.cancel()
            await t.close()


async def le(ours, dev):
    rep = le_keyboard(dev)
    await dev.power_on(); await advertise(dev)
    ours.say('search')
    _, l = await ours.wait(f'FOUND 1/{THEIRS.lower()}', f'FOUND 2/{THEIRS.lower()}')
    assert ' 1 hid=1' in l and l.endswith('Клавиатура'), l
    a = l.split()[1]
    ours.say('connect ' + a)
    at, l = await ours.wait('OPEN', 'ERROR ')
    assert l == 'OPEN ' + KEYS.hex(), l
    await asyncio.sleep(.2)
    await dev.notify_subscribers(rep, bytes.fromhex('0200040000000000'))
    _, l = await ours.wait('REPORT'); assert l == 'REPORT 010200040000000000', l
    # Клавиатура уснула и проснулась: возвращается сама, без вопросов.
    asks = sum(x.startswith('ASK') for x in ours.lines)
    for c in list(dev.connections.values()): await c.disconnect()
    at, _ = await ours.wait('CLOSED', since=at)
    await advertise(dev)
    at, l = await ours.wait('OPEN', 'ERROR ', since=at); assert l.startswith('OPEN'), l
    await asyncio.sleep(.2)
    await dev.notify_subscribers(rep, bytes(8))
    await ours.wait('REPORT 010000', since=at)
    assert asks == sum(x.startswith('ASK') for x in ours.lines), 'переспросил при возвращении'


async def classic(ours, dev):
    dev.sdp_service_records = sdp_record()
    kb = hid.Device(dev)
    await dev.power_on(); await dev.set_connectable(True); await dev.set_discoverable(True)
    ours.say('search')
    _, l = await ours.wait(f'FOUND 0/{THEIRS.lower()}'); assert ' 1 hid=0' in l and l.endswith('Клавиатура'), l
    ours.say(f'connect 0/{THEIRS.lower()}')
    at, l = await ours.wait('OPEN', 'ERROR ')
    assert l == 'OPEN ' + KEYS.hex(), l
    await asyncio.sleep(.2)
    kb.send_data(bytes.fromhex('010200040000000000'))
    _, l = await ours.wait('REPORT'); assert l == 'REPORT 010200040000000000', l
    for c in list(dev.classic_connections.values()) if hasattr(dev, 'classic_connections') else list(dev.connections.values()): await c.disconnect()
    await ours.wait('CLOSED', since=at)


def sbc_caps(rate=None, high=53):
    I = a2dp.SbcMediaCodecInformation; F = I.SamplingFrequency
    one = rate is not None
    return avdtp.MediaCodecCapabilities(media_type=avdtp.AVDTP_AUDIO_MEDIA_TYPE, media_codec_type=a2dp.CodecType.SBC, media_codec_information=I(
        sampling_frequency=rate if one else F.SF_44100 | F.SF_48000, channel_mode=I.ChannelMode.JOINT_STEREO if one else I.ChannelMode(15),
        block_length=I.BlockLength.BL_16 if one else I.BlockLength(15), subbands=I.Subbands.S_8 if one else I.Subbands(3),
        allocation_method=I.AllocationMethod.LOUDNESS if one else I.AllocationMethod(3), minimum_bitpool_value=2, maximum_bitpool_value=high))


class Player(avrcp.Delegate):
    """Плеер на той стороне: запоминает нажатия, рассказывает о песне."""
    def __init__(self):
        super().__init__([avrcp.EventId.PLAYBACK_STATUS_CHANGED, avrcp.EventId.TRACK_CHANGED])
        self.keys = []; self.playback_status = avrcp.PlayStatus.PLAYING; self.current_track_uid = 1
    async def on_key_event(self, key, pressed, data): self.keys.append((int(key), pressed))


async def pair_audio(ours, dev, cod):
    """Находит и сопрягает: телефон или наушники."""
    dev.radio.cod = cod
    await dev.power_on(); await dev.set_connectable(True); await dev.set_discoverable(True)
    ours.say('search')
    await ours.wait(f'FOUND 0/{THEIRS.lower()}')
    ours.say(f'connect 0/{THEIRS.lower()}')
    _, l = await ours.wait('SERVICES', 'ERROR ')
    assert l.startswith('SERVICES'), l
    return l


async def tone(frames):
    """Кадры SBC от нашего же кодека тут не годятся: берём от ffmpeg."""
    p = await asyncio.create_subprocess_exec('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'sine=440:r=44100:d=20,volume=4', '-ac', '2', '-c:a', 'sbc', '-b:a', '328k', '-f', 'sbc', '-', stdout=asyncio.subprocess.PIPE)
    return (await p.communicate())[0]


async def phone(ours, dev, ours_first=True):
    """Телефон играет нам: он источник, сам выбирает формат и нажимает 'играть'."""
    dev.sdp_service_records = {0x10001: a2dp.make_audio_source_service_sdp_records(0x10001), **target_record(0x10002)}
    listener = avdtp.Listener.for_device(dev)
    proto = avrcp.Protocol(who := Player()); proto.listen(dev)
    data = await tone(0)
    pos = 0
    async def read(n):
        nonlocal pos
        pos += n
        return data[pos - n:pos]
    got = asyncio.get_running_loop().create_future()
    def on_server(server):
        server.pump = avdtp.MediaPacketPump(a2dp.SbcPacketSource(read, 672).packets)
        server.src = server.add_source(sbc_caps(a2dp.SbcMediaCodecInformation.SamplingFrequency.SF_44100), server.pump)
        if not got.done(): got.set_result(server)
    listener.on('connection', on_server)
    l = await pair_audio(ours, dev, bytes([0x0C, 0x02, 0x5A]))
    assert 'source=1 sink=0 target=1' in l, l
    server = await asyncio.wait_for(got, 6)
    _, l = await ours.wait('MUSIC '); assert l == 'MUSIC receive 44100', l
    stream = server.src.stream
    await asyncio.wait_for(stream.start(), 5)
    await ours.wait('PLAY 1')
    _, l = await ours.wait('SOUND'); assert 11000 < int(l.split()[1]) < 12200, l
    assert 'BADFRAME' not in ours.lines
    # Кнопки: вперёд и пауза.
    await ours.wait('TRACK 1')
    ours.say('press 4b'); await ours.wait('PRESSED 1')
    ours.say('press 46'); await asyncio.sleep(.5)
    assert who.keys == [(0x4B, True), (0x4B, False), (0x46, True), (0x46, False)], who.keys
    at = len(ours.lines)
    await asyncio.wait_for(stream.stop(), 5)
    await ours.wait('PLAY 0', since=at)
    await asyncio.wait_for(stream.start(), 5)
    await ours.wait('PLAY 1', since=at)
    await asyncio.wait_for(stream.close(), 5)
    await ours.wait('MUSICEND', since=at)


def target_record(handle):
    E = sdp.DataElement; A = sdp.ServiceAttribute
    from bumble.core import UUID
    return {handle: [A(sdp.SDP_SERVICE_RECORD_HANDLE_ATTRIBUTE_ID, E.unsigned_integer_32(handle)),
        A(sdp.SDP_BROWSE_GROUP_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(sdp.SDP_PUBLIC_BROWSE_ROOT)])),
        A(sdp.SDP_SERVICE_CLASS_ID_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(UUID.from_16_bits(0x110C))])),
        A(sdp.SDP_PROTOCOL_DESCRIPTOR_LIST_ATTRIBUTE_ID, E.sequence([E.sequence([E.uuid(BT_L2CAP_PROTOCOL_ID), E.unsigned_integer_16(0x17)]), E.sequence([E.uuid(UUID.from_16_bits(0x17)), E.unsigned_integer_16(0x0104)])]))]}


async def headphones(ours, dev):
    """Наушники: играем мы, кнопки жмут на них."""
    dev.sdp_service_records = {0x10001: a2dp.make_audio_sink_service_sdp_records(0x10001)}
    listener = avdtp.Listener.for_device(dev)
    proto = avrcp.Protocol(Player()); proto.listen(dev)
    got = bytearray(); packets = []
    def on_server(server):
        sink = server.add_sink(sbc_caps())
        def on_packet(p): packets.append(p); got.extend(p.payload[1:])
        sink.on('rtp_packet', on_packet)
    listener.on('connection', on_server)
    l = await pair_audio(ours, dev, bytes([0x04, 0x04, 0x24]))
    assert 'sink=1' in l, l
    _, l = await ours.wait('MUSIC '); assert l == 'MUSIC send 48000', l
    await ours.wait('PLAY 1')
    await asyncio.sleep(2)
    assert len(got) > 60000, len(got)
    seq = [p.sequence_number for p in packets]
    assert seq == list(range(seq[0], seq[0] + len(seq))), 'пакеты не подряд'
    # Чужой декодер обязан понять наш звук и услышать тон 440 Гц.
    p = await asyncio.create_subprocess_exec('ffmpeg', '-v', 'error', '-f', 'sbc', '-i', '-', '-ac', '1', '-f', 's16le', '-', stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
    raw, err = await p.communicate(bytes(got))
    assert not err, err
    import array
    pcm = array.array('h', raw)[4800:52800]
    cross = sum(a < 0 <= b for a, b in zip(pcm, pcm[1:]))
    assert abs(cross * 48000 / len(pcm) - 440) < 5 and max(pcm) > 9000, (cross, max(pcm))
    # Кнопка на наушниках.
    await asyncio.wait_for(proto.send_key_event(avc.PassThroughFrame.OperationId.PAUSE, True), 5)
    await ours.wait('KEY 46')
    # Название песни на экранчике наушников.
    ours.say('title Песня про Ывак'); await asyncio.sleep(.2)
    a = await asyncio.wait_for(proto.get_element_attributes(0, [avrcp.MediaAttributeId.TITLE]), 5)
    assert a[0].attribute_value == 'Песня про Ывак', a
    # Наушники выключили и включили: знакомые возвращаются сами, без вопросов, и звук идёт дальше.
    asks = sum(x.startswith('ASK') for x in ours.lines); at = len(ours.lines)
    for c in list(dev.connections.values()): await c.disconnect()
    await ours.wait('MUSICEND', since=at); await asyncio.sleep(.3)
    got.clear()
    ours.say(f'connect 0/{THEIRS.lower()}')
    _, l = await ours.wait('MUSIC ', 'ERROR ', since=at); assert l == 'MUSIC send 48000', l
    await asyncio.sleep(1)
    assert len(got) > 20000, ('после возвращения', len(got))
    assert sum(x == 'BOND' for x in ours.lines) == 1, 'сопряг заново вместо сохранённого ключа'
    # Перезагрузка компьютера: зовёт их сам.
    at = len(ours.lines)
    for c in list(dev.connections.values()): await c.disconnect()
    await ours.wait('MUSICEND', since=at); await asyncio.sleep(.3)
    got.clear(); at = len(ours.lines); ours.say('reboot')
    _, l = await ours.wait('MUSIC ', 'ERROR ', since=at); assert l == 'MUSIC send 48000', l
    await asyncio.sleep(1); assert len(got) > 20000, ('после перезагрузки', len(got))
    assert asks == sum(x.startswith('ASK') for x in ours.lines), 'переспросил при возвращении'


def service_record(handle, uuid, protocols, extra=()):
    E = sdp.DataElement; A = sdp.ServiceAttribute
    from bumble.core import UUID
    return {handle: [A(sdp.SDP_SERVICE_RECORD_HANDLE_ATTRIBUTE_ID, E.unsigned_integer_32(handle)),
        A(sdp.SDP_BROWSE_GROUP_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(sdp.SDP_PUBLIC_BROWSE_ROOT)])),
        A(sdp.SDP_SERVICE_CLASS_ID_LIST_ATTRIBUTE_ID, E.sequence([E.uuid(UUID.from_16_bits(uuid))])),
        A(sdp.SDP_PROTOCOL_DESCRIPTOR_LIST_ATTRIBUTE_ID, E.sequence([E.sequence([E.uuid(UUID.from_16_bits(u))] + v) for u, v in protocols]))] + [A(k, v) for k, v in extra]}


async def network(ours, dev):
    """Телефон раздаёт интернет: кадры Ethernet туда и обратно."""
    E = sdp.DataElement
    dev.sdp_service_records = service_record(0x10001, 0x1116, [(0x0100, [E.unsigned_integer_16(0x0F)]), (0x0F, [E.unsigned_integer_16(0x0100)])])
    got, ch = asyncio.Queue(), []
    def on_channel(c): ch.append(c); c.sink = got.put_nowait
    dev.create_l2cap_server(l2cap.ClassicChannelSpec(psm=0x0F, mtu=1691), on_channel)
    await pair_audio(ours, dev, bytes([0x0C, 0x02, 0x5A]))
    ours.say('net'); await ours.wait('NET 1')
    q = await asyncio.wait_for(got.get(), 5); assert q == bytes([1, 1, 2, 0x11, 0x16, 0x11, 0x15]), q.hex()
    ch[0].write(bytes([1, 2, 0, 0])); await ours.wait('NETSTATE 3')
    me, he = bytes.fromhex(OURS.replace(':', '')), bytes.fromhex(THEIRS.replace(':', ''))
    body = bytes(range(256)) * 5 + bytes(220)                             # 1500 байт
    at = len(ours.lines)
    ch[0].write(b'\x02' + b'\x08\x00' + body)                             # короткий заголовок
    _, l = await ours.wait('FRAME', since=at); assert l == 'FRAME ' + (me + he + b'\x08\x00' + body).hex(), len(l)
    at = len(ours.lines)
    ch[0].write(b'\x80' + b'\xff' * 6 + he + b'\x08\x06' + b'\x00\x02ab' + b'hello')   # с добавочным заголовком
    _, l = await ours.wait('FRAME', since=at); assert l == 'FRAME ' + (b'\xff' * 6 + he + b'\x08\x06hello').hex(), l
    ch[0].write(bytes([1, 3, 0, 4, 8, 0, 8, 0])); r = await asyncio.wait_for(got.get(), 5); assert r == bytes([1, 4, 0, 0]), r.hex()
    f = b'\xff' * 6 + me + b'\x08\x00' + body
    ours.say('frame ' + f.hex()); r = await asyncio.wait_for(got.get(), 5); assert r == b'\0' + f, r.hex()


class Obex:
    """Телефон с СМС: сервер MAP и звонок с новостями. Написан по стандарту, отдельно от нашего кода."""
    MAS, MNS = bytes.fromhex('bb582b40420c11dbb0de0800200c9a66'), bytes.fromhex('bb582b41420c11dbb0de0800200c9a66')
    def __init__(self, dlc):
        self.dlc, self.buf, self.path, self.parts, self.sent, self.seen, self.box, self.put = dlc, b'', [], [], [], [], [], b''
        self.asked = asyncio.Event(); dlc.sink = self.feed
    def feed(self, data):
        self.buf += data
        while len(self.buf) >= 3 and len(self.buf) >= (n := int.from_bytes(self.buf[1:3], 'big')):
            p, self.buf = self.buf[:n], self.buf[n:]
            self.request(p[0], p)
    @staticmethod
    def headers(b):
        out = {}
        while b:
            h = b[0]
            if h >> 6 == 3: out[h] = b[1:5]; b = b[5:]
            elif h >> 6 == 2: out[h] = b[1:2]; b = b[2:]
            else:
                n = int.from_bytes(b[1:3], 'big'); assert 3 <= n <= len(b), b.hex()
                out[h] = out.get(h, b'') + b[3:n]; b = b[n:]
        return out
    def reply(self, code, body=b''): self.dlc.write(bytes([code]) + (len(body) + 3).to_bytes(2, 'big') + body)
    @staticmethod
    def head(h, v): return bytes([h]) + (len(v) + 3).to_bytes(2, 'big') + v
    def request(self, op, p):
        if op == 0x80:
            assert self.headers(p[7:]) == {0x46: self.MAS}
            return self.reply(0xA0, bytes([0x10, 0, 1, 0]) + bytes([0xCB, 0, 0, 0, 7]) + self.head(0x4A, self.MAS))   # берём по 256 байт
        h = self.headers(p[5:] if op == 0x85 else p[3:])
        assert h[0xCB] == bytes([0, 0, 0, 7])
        name = h.get(1, b'').decode('utf-16-be').rstrip('\0'); kind = h.get(0x42, b'').rstrip(b'\0').decode()
        if op == 0x85: assert p[3] == 2; self.path.append(name); return self.reply(0xA0)
        if op == 0x83:
            if kind == 'x-bt/MAP-msg-listing':
                assert name == 'inbox' and self.path == ['telecom', 'msg']
                x = '<?xml version="1.0"?><MAP-msg-listing version="1.0">' + ''.join(
                    f'<msg handle="{a}" subject="{t}" datetime="{d}" sender_name="{n}" sender_addressing="{num}" type="SMS_GSM" size="9" text="yes" read="{r}" />' for a, t, d, n, num, r in self.box) + '</MAP-msg-listing>'
                self.parts = [x.encode()[i:i + 900] for i in range(0, len(x.encode()), 900)]
            elif kind == 'x-bt/message':
                t = f'BEGIN:BMSG\r\nVERSION:1.0\r\nBEGIN:BENV\r\nBEGIN:BBODY\r\nCHARSET:UTF-8\r\nLENGTH:50\r\nBEGIN:MSG\r\nПолный текст {name}\r\nвторая строка\r\nEND:MSG\r\nEND:BBODY\r\nEND:BENV\r\nEND:BMSG\r\n'
                self.parts = [t.encode()]
            b = self.parts.pop(0)
            return self.reply(0x90 if self.parts else 0xA0, self.head(0x48 if self.parts else 0x49, b))
        if op in (2, 0x82):
            assert len(p) <= 256
            self.put += h.get(0x48, b'') + h.get(0x49, b'')
            if op == 2: return self.reply(0x90)
            if kind == 'x-bt/MAP-NotificationRegistration': assert h[0x4C] == bytes([0x0E, 1, 1, 0x0F, 1, 5]); self.asked.set()
            elif kind == 'x-bt/messageStatus': self.seen.append((name, h[0x4C]))
            else: self.sent.append(self.put.decode())
            self.put = b''
            return self.reply(0xA0)
        self.reply(0xD1)


async def messages(ours, dev):
    """СМС: список, чтение, ответ, новости от телефона."""
    E = sdp.DataElement
    boxes = []
    server = rfcomm.Server(dev)
    ch = server.listen(lambda d: boxes.append(Obex(d)), 9)
    U8 = E.unsigned_integer_8
    dev.sdp_service_records = service_record(0x10001, 0x1132, [(0x0100, []), (0x0003, [U8(ch)]), (0x0008, [])], [(0x0315, U8(5)), (0x0316, U8(0x0E))])
    keep = [(f'{i:X}', 'Привет &amp; пока &#x41; ' + 'ы' * 60, f'20261231T{i:02d}0000', 'Мама &quot;дом&quot;', '+79001112233', 'yes') for i in range(1, 13)]
    init = Obex.__init__
    def with_box(self, d): init(self, d); self.box = list(keep)
    Obex.__init__ = with_box
    await pair_audio(ours, dev, bytes([0x0C, 0x02, 0x5A]))
    ours.say('sms'); await ours.wait('SMS 1')
    at, l = await ours.wait('BOX 3 count=12'); assert 'fresh=0' in l, l
    _, l = await ours.wait('MSG 1|'); assert l == 'MSG 1|20261231T010000|Мама "дом"|+79001112233|1|Привет & пока A ' + 'ы' * 60, l
    box = boxes[0]
    ours.say('open 3'); await ours.wait('MSG 3|20261231T030000|Мама "дом"|+79001112233|1|Полный текст 3\\nвторая строка')
    await asyncio.sleep(.3); assert box.seen == [('3', bytes([0x17, 1, 0, 0x18, 1, 1]))], box.seen
    text = 'С Новым годом! ' * 40
    ours.say('text +79001112233 ' + text.strip()); await ours.wait('SENDING 1'); await ours.wait('BOX 3 count=12 fresh=0 sent=2')
    m = box.sent[0]; assert m.count('TEL:+79001112233') == 1 and text.strip() in m, m
    size = int(m.split('LENGTH:')[1].split('\r')[0]); inner = m[m.index('BEGIN:MSG'):m.index('END:MSG') + 9]; assert size == len(inner.encode()), (size, len(inner.encode()))
    ours.say('text bad;number x'); await ours.wait('SENDING 0')
    # Пришла новая: телефон сам звонит на наш канал новостей.
    box.box.insert(0, ('FF', 'Срочно', '20261231T180000', '', '900', 'no'))
    link = box.dlc.multiplexer
    class Back(int):                                                       # Bumble не умеет звонить со стороны принявшего, номер порта у них нечётный
        def __lshift__(self, n): return 4 << n | 1
    news = await asyncio.wait_for(link.open_dlc(Back(4)), 5)
    got = asyncio.Queue(); news.sink = got.put_nowait
    news.write(bytes([0x80, 0, 26, 0x10, 0, 4, 0]) + Obex.head(0x46, Obex.MNS)); r = await asyncio.wait_for(got.get(), 5)
    assert r[0] == 0xA0 and Obex.headers(r[7:])[0x4A] == Obex.MNS, r.hex()
    news.write(bytes([0x82, 0, 11]) + bytes([0xCB, 0, 0, 0, 1]) + Obex.head(0x49, b'')); r = await asyncio.wait_for(got.get(), 5); assert r[0] == 0xA0
    await ours.wait('BOX 3 count=13 fresh=1'); await ours.wait('MSG FF|20261231T180000||900|0|Срочно')
    at = len(ours.lines)
    for c in list(dev.connections.values()): await c.disconnect()


async def main():
    D = PairingDelegate
    cases = {
        'le': ('LE без проверки', le, D.NO_OUTPUT_NO_INPUT, True, False),
        'show': ('LE, цифры набирают на клавиатуре', le, D.KEYBOARD_INPUT_ONLY, True, False),
        'compare': ('LE, сравнение цифр', le, D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, True, False),
        'enter': ('LE, цифры вводят у нас', le, D.DISPLAY_OUTPUT_ONLY, True, False),
        'old': ('LE старое сопряжение', le, D.NO_OUTPUT_NO_INPUT, False, False),
        'oldshow': ('LE старое, с цифрами', le, D.KEYBOARD_INPUT_ONLY, False, False),
        'classic': ('обычный Bluetooth', classic, D.NO_OUTPUT_NO_INPUT, True, True),
        'phone': ('телефон играет нам, кнопки', phone, D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, True, True),
        'headphones': ('играем в наушники, кнопки', headphones, D.NO_OUTPUT_NO_INPUT, True, True),
        'network': ('интернет с телефона', network, D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, True, True),
        'messages': ('СМС: список, чтение, ответ, новости', messages, D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, True, True),
        'classiccmp': ('обычный, сравнение цифр', classic, D.DISPLAY_OUTPUT_AND_YES_NO_INPUT, True, True),
    }
    pick = sys.argv[2:] or list(cases)
    r = await asyncio.gather(*(world(n, w, io, sc, cl) for n, w, io, sc, cl in (cases[c] for c in pick)))
    print(f'bluetooth вживую: {sum(r)} из {len(r)}')
    return 0 if all(r) else 1

if __name__ == '__main__':
    logging.basicConfig(level=os.environ.get('BUMBLE_LOG', 'ERROR').upper())
    sys.exit(asyncio.run(main()))
