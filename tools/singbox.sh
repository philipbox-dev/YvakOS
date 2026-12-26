#!/bin/sh
# sing-box для VPN (vpn/): официальная статическая сборка (musl) кладётся в корень
# Linux, который пакуется в linux/root.ylx на разделе EFI: там она сжимается и
# запускается вместе с сертификатами и resolv.conf корня. В репозиторий не кладём.
#   tools/singbox.sh КОРЕНЬ      - положить в КОРЕНЬ/usr/local/bin/sing-box
#   tools/singbox.sh --path      - напечатать путь к скачанному бинарнику (для тестов)
# Скачанный архив сверяется по SHA-256; нет сети и кеша - тихо выходим.
set -e
VER=1.14.6
SHA=002ddb6a750f9de0b4d3b6bfc57e4df1e94a14462754e9f3475ed3d2df95f0ab
CACHE=${SINGBOX_CACHE:-$HOME/.cache/yvakos-lx/singbox}
NAME=sing-box-$VER-linux-amd64-musl
BIN=$CACHE/$NAME/sing-box
if [ ! -x "$BIN" ]; then
    mkdir -p "$CACHE"
    TGZ=$CACHE/$NAME.tar.gz
    curl -fsSL -o "$TGZ.part" "https://github.com/SagerNet/sing-box/releases/download/v$VER/$NAME.tar.gz" \
        || { echo "singbox: не скачался, VPN в образе не будет" >&2; rm -f "$TGZ.part"; exit 0; }
    echo "$SHA  $TGZ.part" | sha256sum -c --quiet - || { echo "singbox: контрольная сумма не сошлась" >&2; rm -f "$TGZ.part"; exit 1; }
    mv "$TGZ.part" "$TGZ"
    tar xzf "$TGZ" -C "$CACHE"
fi
if [ "$1" = "--path" ]; then echo "$BIN"; exit 0; fi
ROOT=$1
[ -n "$ROOT" ] && [ -d "$ROOT" ] || { echo "singbox: нет корня $ROOT" >&2; exit 0; }
mkdir -p "$ROOT/usr/local/bin" "$ROOT/usr/share/licenses/sing-box"
if ! cmp -s "$BIN" "$ROOT/usr/local/bin/sing-box"; then
    cp -f "$BIN" "$ROOT/usr/local/bin/sing-box"
    cp -f "$CACHE/$NAME/LICENSE" "$ROOT/usr/share/licenses/sing-box/LICENSE"
fi
echo "singbox: $VER в $ROOT/usr/local/bin"
