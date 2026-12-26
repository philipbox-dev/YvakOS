#!/bin/bash
# Склеивает страницы руководства в один HTML и печатает его в PDF.
set -e
SRC="$1"; OUT="$2"
BROWSER_BIN=""
for candidate in chromium chromium-browser google-chrome google-chrome-stable; do
    if command -v "$candidate" >/dev/null 2>&1; then
        BROWSER_BIN="$candidate"
        break
    fi
done
if [ -z "$BROWSER_BIN" ]; then
    echo "mkpdf: для сборки PDF нужен Chromium или Google Chrome. Установите chromium (Arch/Manjaro: sudo pacman -S chromium)." >&2
    exit 127
fi
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
python3 - "$SRC" "$TMP/all.html" <<'PY'
import io, sys, os, re
src, out = sys.argv[1], sys.argv[2]
order = ['index.html','rabota.html','terminal.html','yscript.html','yvakcc.html','yvakjs.html','primery.html']
css = io.open(os.path.join(src,'style.css'), encoding='utf-8').read()
body = []
for i, name in enumerate(order):
    p = os.path.join(src, name)
    if not os.path.exists(p): continue
    h = io.open(p, encoding='utf-8').read()
    m = re.search(r'<main>(.*?)</main>', h, re.S)
    if not m: continue
    part = m.group(1)
    body.append(('<div style="page-break-before:always"></div>' if i else '') + part)
io.open(out,'w',encoding='utf-8').write(
  '<!DOCTYPE html><html lang="ru"><head><meta charset="utf-8"><title>Руководство ЫвакОС</title>'
  '<style>' + css + '\nnav.top{display:none}\nbody{background:#fff}\n</style></head><body><main>'
  + '\n'.join(body) + '</main></body></html>')
PY
if "$BROWSER_BIN" --headless --disable-gpu --no-sandbox --no-pdf-header-footer \
    --user-data-dir="$TMP/profile" \
    --print-to-pdf="$OUT" "file://$TMP/all.html" >"$TMP/browser.log" 2>&1; then
    if [ ! -s "$OUT" ]; then
        echo "mkpdf: браузер не создал PDF: $OUT" >&2
        cat "$TMP/browser.log" >&2
        exit 1
    fi
else
    status=$?
    echo "mkpdf: $BROWSER_BIN завершился с кодом $status" >&2
    cat "$TMP/browser.log" >&2
    exit "$status"
fi
