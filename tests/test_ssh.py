#!/usr/bin/env python3
# ЫвакОС - SSH против настоящего OpenSSH на этом компьютере: наш клиент с sshd, наш сервер с
# ssh, scp и sftp. Всё в своей временной папке, порты только на 127.0.0.1, ~/.ssh не трогаем.
import os, shutil, socket, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

TOOL = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else 'build/tests/test_ssh')
if not all(shutil.which(x) for x in ('ssh', 'sshd', 'scp', 'sftp', 'ssh-keygen')):
    print('SSH с OpenSSH: программ нет, пропуск'); sys.exit(0)
D = tempfile.mkdtemp(prefix='yvssh')
USER = os.environ['USER']
bad = []

def port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p
def run(cmd, env=None, data=None, t=60):
    try: return subprocess.run(cmd, env={**os.environ, **(env or {})}, input=data, capture_output=True, timeout=t)
    except subprocess.TimeoutExpired: return subprocess.CompletedProcess(cmd, 99, b'', b'timeout')
def check(name, ok, r=None):
    if not ok:
        bad.append(name)
        print('ОШИБКА:', name, r and (r.returncode, r.stdout[-300:], r.stderr[-500:]))
def wait(p):
    for _ in range(100):
        try: socket.create_connection(('127.0.0.1', p), 1).close(); return
        except OSError: time.sleep(0.05)
def key(name, *a): subprocess.run(['ssh-keygen', '-q', '-N', '', '-C', name, '-f', f'{D}/{name}', *a], check=True)

for n, a in (('user', ('-t', 'ed25519')), ('h_ed', ('-t', 'ed25519')), ('h_rsa', ('-t', 'rsa', '-b', '2048')), ('h_ec', ('-t', 'ecdsa')),
             ('u_rsa', ('-t', 'rsa', '-b', '2048')), ('u_ec', ('-t', 'ecdsa')), ('stranger', ('-t', 'ed25519'))): key(n, *a)
big = os.urandom(20_000_000)
open(f'{D}/big', 'wb').write(big)
procs = []

def ours_to_sshd(host, extra):
    p = port(); n = f'{host}-{p}'
    open(f'{D}/{n}.conf', 'w').write(f'Port {p}\nListenAddress 127.0.0.1\nHostKey {D}/{host}\nPidFile none\nAuthorizedKeysFile {D}/user.pub\n'
        f'StrictModes no\nUsePAM no\nPasswordAuthentication no\nSubsystem sftp internal-sftp\n{extra}')
    s = subprocess.Popen([shutil.which('sshd'), '-D', '-e', '-f', f'{D}/{n}.conf'], stderr=open(f'{D}/{n}.log', 'w')); procs.append(s); wait(p)
    e = {'SSH_TEST_KEY': f'{D}/user', 'SSH_TEST_REKEY': '1'}
    t = f'клиент, {host} {extra.strip()}'
    r = run([TOOL, 'client', str(p), 'exec', 'echo привет; echo беда >&2; exit 5'], e)
    check(t + ': команда', r.returncode == 5 and r.stdout.decode() == 'привет\n' and 'беда' in r.stderr.decode(), r)
    r = run([TOOL, 'client', str(p), 'exec', f'cat {D}/big'], e)
    check(t + ': 20 МБ', r.stdout == big, None if r.stdout == big else subprocess.CompletedProcess([], r.returncode, b'', r.stderr))
    r = run([TOOL, 'client', str(p), 'get', f'{D}/big', f'{D}/{n}.got'], e)
    check(t + ': забрать', r.returncode == 0 and open(f'{D}/{n}.got', 'rb').read() == big, r)
    r = run([TOOL, 'client', str(p), 'put', f'{D}/big', f'{D}/{n}.put'], e)
    check(t + ': положить', r.returncode == 0 and open(f'{D}/{n}.put', 'rb').read() == big, r)
    r = run([TOOL, 'client', str(p), 'get', '/proc/version', f'{D}/{n}.proc'], e)
    check(t + ': файл без размера', r.returncode == 0 and b'Linux' in open(f'{D}/{n}.proc', 'rb').read(), r)
    r = run([TOOL, 'client', str(p), 'ls', D], e); check(t + ': список', b'big 20000000' in r.stdout, r)
    r = run([TOOL, 'client', str(p), 'get', f'{D}/нет', f'{D}/{n}.x'], e); check(t + ': нет файла', r.returncode == 4 and 'нет такого' in r.stderr.decode(), r)
    r = run([TOOL, 'client', str(p), 'exec', 'true'], {'SSH_TEST_KEY': f'{D}/stranger'}); check(t + ': чужой ключ', r.returncode == 3, r)

def openssh_to_ours(cipher, mac):
    p = port(); box = f'{D}/box{p}'; os.mkdir(box)
    open(f'{box}/auth', 'w').write(''.join(open(f'{D}/{k}.pub').read() for k in ('user', 'u_rsa', 'u_ec')))
    s = subprocess.Popen([TOOL, 'server', str(p), box], env={**os.environ, 'SSH_TEST_REKEY': '1'}, stderr=open(f'{box}.log', 'w')); procs.append(s); wait(p)
    o = ['-F', 'none', '-o', f'UserKnownHostsFile={box}/known', '-o', 'StrictHostKeyChecking=accept-new', '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes',
         '-o', 'IdentityAgent=none', '-o', f'Ciphers={cipher}', '-o', 'RekeyLimit=2M'] + (['-o', f'MACs={mac}'] if mac else [])
    if mac: o += ['-o', 'KexAlgorithms=curve25519-sha256', '-o', 'WarnWeakCrypto=no']
    t = f'сервер, {cipher} {mac}'
    for k in ('user', 'u_rsa', 'u_ec'):
        r = run(['ssh', *o, '-i', f'{D}/{k}', '-p', str(p), '127.0.0.1', 'echo привет; exit 5']); check(f'{t}: ssh {k}', b'quantum' not in r.stderr and r.returncode == 5 and r.stdout.decode() == 'привет\n', r)
    r = run(['ssh', *o, '-i', f'{D}/stranger', '-p', str(p), '127.0.0.1', 'true']); check(t + ': чужой ключ', r.returncode == 255 and b'denied' in r.stderr, r)
    o += ['-i', f'{D}/user']
    r = run(['ssh', *o, '-p', str(p), '127.0.0.1', f'cat {D}/big']); check(t + ': 20 МБ', r.stdout == big, None)
    r = run(['ssh', *o, '-p', str(p), '-L', f'{port()}:127.0.0.1:{p}', '127.0.0.1', 'echo ok']); check(t + ': с -L', r.stdout == b'ok\n', r)
    r = run(['scp', *o, '-P', str(p), f'{D}/big', '127.0.0.1:up.bin']); check(t + ': scp туда', r.returncode == 0 and open(f'{box}/up.bin', 'rb').read() == big, r)
    r = run(['scp', *o, '-P', str(p), '127.0.0.1:up.bin', f'{box}/down.bin']); check(t + ': scp обратно', r.returncode == 0 and open(f'{box}/down.bin', 'rb').read() == big, r)
    os.makedirs(f'{box}/src/внутри'); open(f'{box}/src/внутри/файл.txt', 'w').write('текст')
    r = run(['scp', *o, '-r', '-P', str(p), f'{box}/src', '127.0.0.1:копия']); check(t + ': scp -r', r.returncode == 0 and open(f'{box}/копия/внутри/файл.txt').read() == 'текст', r)
    r = run(['sftp', *o, '-P', str(p), '-b', '-', '127.0.0.1'], data='mkdir д\nrename up.bin д/новый\nls -l д\nrm д/новый\nrmdir д\npwd\n'.encode())
    check(t + ': sftp', r.returncode == 0 and '20000000' in r.stdout.decode() and not os.path.exists(f'{box}/д'), r)

try:
    with ThreadPoolExecutor(8) as ex:
        jobs = [ex.submit(ours_to_sshd, 'h_ed', ''), ex.submit(ours_to_sshd, 'h_rsa', 'Ciphers aes256-ctr\nMACs hmac-sha2-256\nKexAlgorithms curve25519-sha256\n'),
                ex.submit(ours_to_sshd, 'h_ec', 'Ciphers aes128-ctr\nMACs hmac-sha2-256-etm@openssh.com\n'),
                ex.submit(openssh_to_ours, 'chacha20-poly1305@openssh.com', ''), ex.submit(openssh_to_ours, 'aes256-ctr', 'hmac-sha2-256'),
                ex.submit(openssh_to_ours, 'aes128-ctr', 'hmac-sha2-256-etm@openssh.com')]
        for j in jobs: j.result()
finally:
    for s in procs: s.kill()
    if not bad: shutil.rmtree(D)
    else: print('журналы:', D)
print(f'SSH с OpenSSH: провалов {len(bad)}' if bad else 'SSH с OpenSSH: всё сошлось')
sys.exit(bool(bad))
