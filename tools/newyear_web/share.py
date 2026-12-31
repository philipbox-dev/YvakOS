#!/usr/bin/env python3
"""Отдаёт только готовый HTML по временной ссылке в локальной сети."""
import ipaddress
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import secrets
import shutil
import subprocess
import sys


def address():
    routes = json.loads(subprocess.check_output(['ip', '-j', '-4', 'route', 'show', 'default']))
    for route in routes:
        host = route.get('prefsrc')
        if host and ipaddress.IPv4Address(host).is_private:
            return host
    sys.exit('Не нашёл адрес локальной сети. Укажите его через make newyear-qr NY_HOST=192.168.1.5')


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != link:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(page)))
        self.send_header('Referrer-Policy', 'no-referrer')
        self.end_headers()
        self.wfile.write(page)


if __name__ == '__main__':
    page = Path(sys.argv[1]).read_bytes()
    ip = ipaddress.IPv4Address(sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] else address())
    if not ip.is_private or ip.is_unspecified:
        sys.exit('Нужен адрес компьютера в локальной сети.')
    link = '/' + secrets.token_urlsafe(16)
    with ThreadingHTTPServer((str(ip), 0), Page) as server:
        url = f'http://{ip}:{server.server_port}{link}'
        if shutil.which('qrencode'):
            subprocess.run(['qrencode', '-t', 'UTF8', '-m', '2', url])
        print(url, flush=True)
        print('Откройте на устройствах в той же сети. Когда все загрузят страницу, нажмите Ctrl+C.')
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
