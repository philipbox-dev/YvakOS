"""Одна страница, открывается и с диска, и с телефона без последующих запросов."""
from base64 import b64encode
from pathlib import Path
import sys

wasm, output = map(Path, sys.argv[1:])
page = Path(__file__).with_name('index.html').read_text(encoding='utf-8')
for key, path in [('WASM', wasm), ('ASSETS', Path('kernel/assets/newyear.bin')),
                  ('MUSIC', Path('kernel/assets/newyear.mp3'))]:
    page = page.replace('@' + key + '@', b64encode(path.read_bytes()).decode('ascii'))
output.write_text(page, encoding='utf-8')
