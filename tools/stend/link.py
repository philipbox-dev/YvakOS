"""Клиент Ывак Connect для проверок на стенде (протокол в docs/connect.md).
  link.py pair 'yvak://connect?...'      привязать, ключ ложится рядом
  link.py check                          прогнать всё, что умеет компьютер
  link.py cam                            камера и микрофон компьютера
  link.py attack                         то, что должно быть отвергнуто
Адрес из LINK_HOST (по умолчанию 127.0.0.1)."""
import hashlib, hmac, json, os, re, socket, struct, sys, time
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

HOST, PORT = os.environ.get('LINK_HOST', '127.0.0.1'), 8470
KEYFILE = os.environ.get('STEND_OUT', '/tmp') + '/link.json'
H = lambda k, *p: hmac.new(k, b''.join(p), hashlib.sha256).digest()

def exact(s, n):
    b = b''
    while len(b) < n:
        k = s.recv(n - len(b))
        if not k: raise EOFError(f'закрыто на {len(b)} из {n}')
        b += k
    return b

class Link:
    def __init__(self, kind, ident, psk, timeout=8):
        self.s = socket.create_connection((HOST, PORT), 5); self.s.settimeout(timeout)
        me = ec.generate_private_key(ec.SECP256R1())
        hello = b'YVC1' + bytes([kind]) + ident + me.public_key().public_bytes(Encoding.X962, PublicFormat.UncompressedPoint) + os.urandom(16)
        self.s.sendall(hello)
        ans = exact(self.s, 5)
        if ans[4]: raise PermissionError('не знает такой телефон')
        ans += exact(self.s, 113)
        if ans[-32:] != H(psk, b'srv', hello, ans[:-32]): raise ValueError('компьютер не тот')
        shared = me.exchange(ec.ECDH(), ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), ans[5:70]))
        self.s.sendall(H(psk, b'cli', hello, ans))
        prk = H(psk, b'key', shared, hello, ans)
        self.tx, self.rx, self.nt, self.nr = ChaCha20Poly1305(H(prk, b'c2s')), ChaCha20Poly1305(H(prk, b's2c')), 0, 0
    def raw(self, what, body=b''):
        n = struct.pack('<I', len(body) + 1)
        r = n + self.tx.encrypt(bytes(4) + struct.pack('<Q', self.nt), bytes([what]) + body, n); self.nt += 1
        return r
    def send(self, what, body=b''): self.s.sendall(self.raw(what, body))
    def recv(self):
        n = exact(self.s, 4)
        d = self.rx.decrypt(bytes(4) + struct.pack('<Q', self.nr), exact(self.s, struct.unpack('<I', n)[0] + 16), n); self.nr += 1
        return d[0], d[1:]
    def wait(self, what, sec=8):
        end = time.time() + sec
        while time.time() < end:
            t, b = self.recv()
            if t == what: return b
        raise TimeoutError(what)

def known():
    k = json.load(open(KEYFILE)); return bytes.fromhex(k['id']), bytes.fromhex(k['key'])

def pair(url):
    l = Link(0, bytes(16), bytes.fromhex(re.search(r'k=([0-9a-f]{64})', url)[1]))
    b = l.wait(3)
    json.dump({'id': b[:16].hex(), 'key': b[16:48].hex()}, open(KEYFILE, 'w')); os.chmod(KEYFILE, 0o600)
    l.send(1, 'Стенд'.encode()); print('привязан, имя:', b[64:].decode()); time.sleep(.5)

def check():
    l = Link(1, *known()); l.send(1, 'Стенд'.encode())
    print('info', l.wait(1).decode()); print('status', l.wait(4).hex())
    l.send(2); l.wait(2); print('ping')
    l.send(40); apps = []
    while True:
        b = l.wait(40)
        if not b: break
        n = b[0]; m = b[n + 1]; apps.append((b[1:n + 1].decode(), b[n + 2:n + 2 + m].decode(), b[n + 2 + m]))
    print('программ', len(apps), 'со значком', sum(1 for a in apps if a[2] == 48), apps[:3])
    f = Link(1, *known()); data = os.urandom(5_300_000)
    f.send(50, struct.pack('<Q', len(data)) + 'с телефона.bin'.encode()); t = time.time()
    for i in range(0, len(data), 262144): f.send(51, data[i:i + 262144])
    f.send(52); print('файл туда: ошибка =', repr(f.wait(53).decode()), '%.2f с' % (time.time() - t))
    f.send(54, 'Загрузки'.encode()); ls = f.wait(54).decode(); print('папка', ls.split('\n')[:4])
    f.send(55, 'Загрузки/с телефона.bin'.encode()); head = f.wait(50); got = b''
    while True:
        t2, b = f.recv()
        if t2 == 51: got += b
        if t2 == 52: break
    print('файл обратно совпал:', got == data, 'размер в заголовке', struct.unpack('<Q', head[:8])[0] == len(data))
    v = Link(1, *known()); v.send(20); w, h = struct.unpack('<HH', v.wait(22)); out = open(os.environ.get('STEND_OUT', '/tmp') + '/link.h264', 'wb')
    t = time.time(); n = size = 0
    while time.time() - t < 4:
        if n == 5: l.send(10, struct.pack('<hh', 60, 40))
        b = v.wait(23)
        if len(b) > 8: out.write(b[8:]); n += 1; size += len(b)
        l.send(10, struct.pack('<hh', (-1) ** n * 25, 5))
    v.send(21); print(f'экран {w}x{h}: кадров {n} за 4 с, {size >> 10} КБ')
    s = Link(1, *known()); s.send(24); t = time.time(); n = 0
    while time.time() - t < 2: n += len(s.wait(26))
    s.send(25); print('звук: кадров в секунду', n // 4 // 2)

def cam():
    out = os.environ.get('STEND_OUT', '/tmp')
    l = Link(1, *known()); l.send(1, 'Стенд'.encode()); st = l.wait(4); print('камера разрешена:', bool(st[1] & 16))
    l.send(60)
    try: ls = l.wait(60, 3).decode()
    except Exception as e: print('список не дали:', type(e).__name__); return
    print('список:', ls.strip().split('\n'))
    c = Link(1, *known()); c.send(61, b'\0'); n = size = 0; first = None; t = time.time()
    while time.time() - t < 6:
        w, b = c.recv()
        if w == 62: print('камеру закрыли'); break
        if w != 63: continue
        first = first or time.time(); n += 1; size += len(b); open(out + '/cam%d.jpg' % (n % 8), 'wb').write(b)
    print('кадров %d, в секунду %.1f, первый через %.2f с, в среднем %d КБ' % (n, n / max(.1, time.time() - (first or t)), (first or t) - t, size // max(n, 1) >> 10))
    m = Link(1, *known()); m.send(64); pcm = b''; t = time.time()
    while time.time() - t < 2: pcm += m.wait(66)
    s = struct.unpack('<%dh' % (len(pcm) // 2), pcm); cross = sum(1 for a, b in zip(s, s[1:]) if a < 0 <= b)
    print('микрофон: отсчётов в секунду', len(s) // 2, 'громкость', max(map(abs, s)), 'тон примерно', cross * 48000 // len(s), 'Гц'); time.sleep(float(os.environ.get('HOLD', 0)))

def attack():
    ident, psk = known()
    def refused(name, f):
        try: r = f(); print('ПРОПУЩЕНО!' if r else 'отвергнуто', '|', name)
        except Exception as e: print('отвергнуто |', name, '|', type(e).__name__, e)
    refused('чужой номер', lambda: Link(1, os.urandom(16), psk))
    refused('чужой ключ', lambda: Link(1, ident, os.urandom(32)))
    refused('привязка без окна', lambda: Link(0, bytes(16), os.urandom(32)))
    refused('привязка нулевым ключом', lambda: Link(0, bytes(16), bytes(32)))
    def noauth():                                            # ключ сервера верный, свой ответ подделан
        s = socket.create_connection((HOST, PORT)); s.settimeout(6)
        me = ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(Encoding.X962, PublicFormat.UncompressedPoint)
        s.sendall(b'YVC1\x01' + ident + me + bytes(16)); exact(s, 118); s.sendall(bytes(32)); return s.recv(1)
    refused('подпись нулями', noauth)
    def badpoint():
        s = socket.create_connection((HOST, PORT)); s.settimeout(6); s.sendall(b'YVC1\x01' + ident + b'\x04' + b'\x11' * 64 + bytes(16)); return s.recv(200)
    refused('точка не на кривой', badpoint)
    def replay():
        l = Link(1, ident, psk); r = l.raw(2); l.s.sendall(r); l.wait(2); l.s.sendall(r)
        for _ in range(9): l.wait(2, 3)
        return True
    refused('повтор записи', replay)
    def huge():
        l = Link(1, ident, psk); l.s.sendall(struct.pack('<I', 0x7fffffff)); 
        while True: l.recv()
    refused('огромная длина', huge)
    l = Link(1, ident, psk)
    for p in ['../..', '/', '/etc', '.ывак', '.ывак/connect/phones', '/home/phil/.ывак/connect/phones', 'Загрузки/../.ывак', '/home']:
        l.send(54, p.encode()); a = l.wait(54); l.send(55, p.encode()); b = l.wait(53).decode(); print('путь', p, '| список', len(a), '|', b)
    for body in [b'', b'\0', os.urandom(7), struct.pack('<Q', 1 << 60) + b'a', struct.pack('<Q', 5) + b'../../etc/x']:
        l.send(50, body)
    l.send(51, bytes(100)); l.send(52)
    for t in range(256):
        if t not in (43, 41, 14, 15, 44): l.send(t, os.urandom(t % 9))
    l.send(2); l.wait(2, 8); print('после мусора живо')
    socks = [socket.create_connection((HOST, PORT)) for _ in range(12)]; t = time.time()
    try: Link(1, ident, psk, 30); print('при 12 молчащих вход за %.1f с' % (time.time() - t))
    except Exception as e: print('при 12 молчащих входа нет:', e)

if __name__ == '__main__': {'pair': lambda: pair(sys.argv[2]), 'check': check, 'cam': cam, 'attack': attack}[sys.argv[1]]()
