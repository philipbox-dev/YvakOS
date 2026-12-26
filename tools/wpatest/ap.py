import hashlib, hmac, os, struct, subprocess, sys
from cryptography.hazmat.primitives.keywrap import aes_key_wrap
def prf(k, label, data, n):
    out=b''; i=0
    while len(out)<n:
        out+=hmac.new(k, label.encode()+b'\0'+data+bytes([i]), hashlib.sha1).digest(); i+=1
    return out[:n]
pw, ssid = 'ИвакПароль-2026', 'Dom-5G'
aa=bytes.fromhex('a0b1c2d3e4f5'); spa=bytes.fromhex('0c8bfd123456')
pmk=hashlib.pbkdf2_hmac('sha1', pw.encode(), ssid.encode(), 4096, 32)
assert hashlib.pbkdf2_hmac('sha1', b'password', b'IEEE', 4096, 32).hex()=='f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e'
anonce=os.urandom(32); snonce=os.urandom(32)
def key(info, replay, nonce=b'\0'*32, data=b'', kck=None):
    body=bytes([2])+struct.pack('>HH',info,16)+struct.pack('>Q',replay)+nonce+b'\0'*16+b'\0'*8+b'\0'*8+b'\0'*16+struct.pack('>H',len(data))+data
    f=bytes([2,3])+struct.pack('>H',len(body))+body
    if kck:
        mic=hmac.new(kck,f,hashlib.sha1).digest()[:16]
        f=f[:81]+mic+f[97:]
    return f
m1=key(0x008a, 1, anonce)
r=subprocess.run(['./t', pw, ssid, aa.hex(), spa.hex(), snonce.hex(), m1.hex()], capture_output=True, text=True)
out=dict(l.split(' ',1) for l in r.stdout.strip().split('\n') if ' ' in l)
assert out['PMK']==pmk.hex(), 'PMK mismatch'
d=min(aa,spa)+max(aa,spa)+min(anonce,snonce)+max(anonce,snonce)
ptk=prf(pmk,'Pairwise key expansion',d,48)
assert out['PTK']==ptk.hex(), 'PTK mismatch'
m2=bytes.fromhex(out['M2'])
mic=m2[81:97]; z=m2[:81]+b'\0'*16+m2[97:]
assert hmac.new(ptk[:16],z,hashlib.sha1).digest()[:16]==mic, 'M2 MIC'
info=struct.unpack('>H',m2[5:7])[0]; assert info==0x010a, hex(info)
assert m2[17:49]==snonce
ie=m2[99:]; assert ie[0]==0x30
gtk=os.urandom(16)
kde=bytes([0xdd, 4+2+16, 0x00,0x0f,0xac,0x01, 0x01, 0x00])+gtk
plain=ie+kde
pad=(8-len(plain)%8)%8
if pad: plain+=bytes([0xdd])+b'\0'*(pad-1)
if len(plain)<16: plain+=b'\0'*(16-len(plain))
wrapped=aes_key_wrap(ptk[16:32], plain)
m3=key(0x13ca, 2, anonce, wrapped, kck=ptk[:16])
r=subprocess.run(['./t', pw, ssid, aa.hex(), spa.hex(), snonce.hex(), m1.hex(), m3.hex()], capture_output=True, text=True)
lines=r.stdout.strip().split('\n'); out=dict(l.split(' ',1) for l in lines if ' ' in l)
if 'ERR' in out: print(r.stdout); sys.exit(1)
m4=bytes.fromhex(out['M4'])
z=m4[:81]+b'\0'*16+m4[97:]
assert hmac.new(ptk[:16],z,hashlib.sha1).digest()[:16]==m4[81:97], 'M4 MIC'
assert struct.unpack('>H',m4[5:7])[0]==0x030a
assert struct.unpack('>Q',m4[9:17])[0]==2
assert out['GTK']==gtk.hex(), 'GTK'
assert out['IDX'].startswith('1 INST 1 1'), out['IDX']
assert out['UNWRAP'].strip()=='1  00112233445566778899aabbccddeeff', out['UNWRAP']
r=subprocess.run(['./t', 'wrong-password', ssid, aa.hex(), spa.hex(), snonce.hex(), m1.hex(), m3.hex()], capture_output=True, text=True)
assert 'ERR MIC' in r.stdout, r.stdout
print('WPA2: PMK, PTK, M2/M4 MIC, GTK, unwrap, неверный пароль - всё сходится')
