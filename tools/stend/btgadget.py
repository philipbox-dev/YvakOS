"""Телефон и наушники для стенда (btkeys.py СОКЕТ phone | headphones).

Телефон: play | stop музыка (тон 440 Гц), new текст - пришла СМС, интернет отвечает на DHCP и ping.
Наушники: key НОМЕР - кнопка (46 пауза, 4b вперёд), title - спросить название, stat - сколько пришло звука.
"""
import asyncio, struct
from bumble import a2dp, avc, avdtp, avrcp, l2cap, rfcomm, sdp

ME, HIM = bytes([10, 77, 0, 1]), bytes([10, 77, 0, 2])


def csum(b):
    if len(b) % 2: b += b'\0'
    s = sum(struct.unpack(f'>{len(b) // 2}H', b))
    while s >> 16: s = (s & 0xFFFF) + (s >> 16)
    return ~s & 0xFFFF


def ip(src, dst, proto, body):
    h = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(body), 0, 0, 64, proto, 0, src, dst)
    return h[:10] + struct.pack('>H', csum(h)) + h[12:] + body


def network(frame, mac):
    """Что ответит раздающий телефон на кадр Ethernet."""
    src, kind, p = frame[6:12], frame[12:14], frame[14:]
    if kind == b'\x08\x06' and p[6:8] == b'\0\1' and p[24:28] == ME:
        return src + mac + kind + p[:6] + b'\0\2' + mac + ME + p[8:18]
    if kind != b'\x08\0' or len(p) < 28: return None
    if p[9] == 1 and p[16:20] == ME and p[20] == 8:
        m = b'\0\0\0\0' + p[24:struct.unpack('>H', p[2:4])[0]]
        return src + mac + kind + ip(ME, p[12:16], 1, m[:2] + struct.pack('>H', csum(m)) + m[4:])
    if p[9] == 17 and p[22:24] == b'\0\x43':
        d = p[28:]; o, t = d[240:], None
        while o and o[0] != 255:
            if o[0] == 0: o = o[1:]; continue
            if o[0] == 53: t = o[2]
            o = o[2 + o[1]:]
        r = b'\2\1\6\0' + d[4:8] + b'\0\0\x80\0' + bytes(4) + HIM + ME + bytes(4) + d[28:44] + bytes(192) + b'c\x82Sc'
        r += bytes([53, 1, 2 if t == 1 else 5, 54, 4]) + ME + bytes([51, 4, 0, 0, 14, 16, 1, 4, 255, 255, 255, 0, 3, 4]) + ME + bytes([6, 4]) + ME + b'\xff'
        u = struct.pack('>HHHH', 67, 68, 8 + len(r), 0) + r
        return b'\xff' * 6 + mac + kind + ip(ME, b'\xff' * 4, 17, u)


async def build(T, dev, case):
    state = {}
    who = T.Player(); remote = avrcp.Protocol(who); remote.listen(dev)
    listener = avdtp.Listener.for_device(dev)
    if case == 'headphones':
        dev.sdp_service_records = {0x10001: a2dp.make_audio_sink_service_sdp_records(0x10001)}
        got = bytearray(); state['n'] = 0
        def on_server(server):
            sink = server.add_sink(T.sbc_caps())
            def packet(p): got.extend(p.payload[1:]); state['n'] += 1
            sink.on('rtp_packet', packet)
            print('МУЗЫКА', flush=True)
        listener.on('connection', on_server)
        async def command(w, text):
            if w == 'key': await remote.send_key_event(avc.PassThroughFrame.OperationId(int(text, 16)), True); print('НАЖАЛ', flush=True)
            elif w == 'title': print('ПЕСНЯ', (await remote.get_element_attributes(0, [avrcp.MediaAttributeId.TITLE]))[0].attribute_value, flush=True)
            elif w == 'stat': print('ПАКЕТОВ', state['n'], flush=True); open(text or '/dev/null', 'wb').write(got)
        return command

    E = sdp.DataElement; U8, U16 = E.unsigned_integer_8, E.unsigned_integer_16
    data = await T.tone(0)
    pos = 0
    async def read(n):
        nonlocal pos
        if pos + n > len(data): pos = 0
        pos += n
        return data[pos - n:pos]
    def on_server(server):
        state['src'] = server.add_source(T.sbc_caps(a2dp.SbcMediaCodecInformation.SamplingFrequency.SF_44100), avdtp.MediaPacketPump(a2dp.SbcPacketSource(read, 672).packets))
        print('МУЗЫКА', flush=True)
    listener.on('connection', on_server)
    init = T.Obex.__init__
    def with_box(self, d):
        init(self, d); state['box'] = self
        self.box = [('A1', 'Купи хлеба, пожалуйста', '20261231T171500', 'Мама', '+79001112233', 'yes'), ('A2', 'Ваш код 4821. Никому его не говорите', '20261231T120000', '', '900', 'yes')]
    T.Obex.__init__ = with_box
    ch = rfcomm.Server(dev).listen(T.Obex, 9)
    mac = bytes.fromhex(T.THEIRS.replace(':', ''))
    def on_channel(c):
        def pdu(p):
            if p[0] == 1: c.write(bytes([1, 2, 0, 0])); print('СЕТЬ', flush=True)
            elif p[0] == 0 and (r := network(p[1:], mac)): c.write(b'\0' + r)
        c.sink = pdu
    dev.create_l2cap_server(l2cap.ClassicChannelSpec(psm=0x0F, mtu=1691), on_channel)
    dev.sdp_service_records = {0x10001: a2dp.make_audio_source_service_sdp_records(0x10001), **T.target_record(0x10002),
        **T.service_record(0x10003, 0x1116, [(0x0100, [U16(0x0F)]), (0x0F, [U16(0x0100)])]),
        **T.service_record(0x10004, 0x1132, [(0x0100, []), (0x0003, [U8(ch)]), (0x0008, [])], [(0x0315, U8(5)), (0x0316, U8(2))])}
    async def command(w, text):
        if w == 'play': await state['src'].stream.start(); print('ИГРАЕТ', flush=True)
        elif w == 'stop': await state['src'].stream.stop(); print('СТОП', flush=True)
        elif w == 'keys': print('КНОПКИ', who.keys, flush=True)
        elif w == 'sent': print('УШЛО', state['box'].sent, flush=True)
        elif w == 'new': state['box'].box.insert(0, (f'F{len(state["box"].box)}', text, '20261231T190000', 'Николай', '+79005556677', 'no'))
    return command
