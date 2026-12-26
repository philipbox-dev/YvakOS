#!/bin/bash
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
K=$ROOT/kernel/src
OUT=$ROOT/build/webtest
mkdir -p "$ROOT/build"
ASM=$ROOT/build/webtest_assets.S
cat > "$ASM" <<ASMEOF
.section .rodata
.global yvak_uifont_start
.global yvak_uifont_end
yvak_uifont_start:
.incbin "$ROOT/kernel/assets/ui.ykf2"
yvak_uifont_end:
.global yvak_uiicons_start
.global yvak_uiicons_end
.balign 16
yvak_uiicons_start:
.incbin "$ROOT/kernel/assets/ui.yki2"
yvak_uiicons_end:
.global yvak_emoji_start
.global yvak_emoji_end
yvak_emoji_start:
.incbin "$ROOT/kernel/assets/emoji.bin"
yvak_emoji_end:
.section .note.GNU-stack,"",@progbits
ASMEOF
EXTRA=""
if [ -n "$SAN" ]; then EXTRA="-fsanitize=address -fno-omit-frame-pointer"; OUT=$OUT-asan; fi
WEBP=$ROOT/build/webtest_simplewebp.o
${CC:-clang} -O2 -w $EXTRA -c "$ROOT/kernel/third_party/simplewebp/simplewebp.c" -o "$WEBP"
${CXX:-clang++} -std=c++20 -O1 -g $EXTRA -fno-exceptions -w -I"$K" -msse4.1 \
  "$K/web/html.cpp" "$K/web/css.cpp" "$K/web/layout.cpp" "$K/web/paint.cpp" \
  "$K/ui/text.cpp" "$K/ui/gfx.cpp" "$K/ui/icons.cpp" "$K/ui/image.cpp" "$K/ui/png.cpp" "$K/ui/jpeg.cpp" "$K/ui/gif.cpp" "$K/ui/webp.cpp" "$K/ui/emoji.cpp" "$WEBP" \
  "$ROOT/tools/webtest/main.cpp" "$ASM" -o "$OUT"
echo "собрано: $OUT"

# Стенд со скриптами страниц (QuickJS + js/dom.cpp): build.sh собирает и его.
QJS=$ROOT/kernel/third_party/quickjs
QOBJ=$ROOT/build/webtest-qjs
mkdir -p "$QOBJ"
PRE=$ROOT/build/webtest_prelude.S
printf '.section .rodata\n.global yvak_js_prelude\nyvak_js_prelude:\n.incbin "%s"\n.byte 0\n.global yvak_js_tinymce\nyvak_js_tinymce:\n.incbin "%s"\n.byte 0\n.section .note.GNU-stack,"",@progbits\n' "$K/js/prelude.js" "$K/js/tinymce.js" > "$PRE"
for c in quickjs libregexp libunicode dtoa; do
  [ "$QOBJ/$c.o" -nt "$QJS/$c.c" ] || ${CC:-clang} -O2 -w -D_GNU_SOURCE -c "$QJS/$c.c" -o "$QOBJ/$c.o"
done
${CXX:-clang++} -std=c++20 -O1 -g $EXTRA -fno-exceptions -w -I"$K" -I"$QJS" -msse4.1 \
  "$K/web/html.cpp" "$K/web/css.cpp" "$K/web/layout.cpp" "$K/web/paint.cpp" "$K/web/svg.cpp" "$K/web/page.cpp" \
  "$K/js/dom.cpp" \
  "$K/ui/text.cpp" "$K/ui/gfx.cpp" "$K/ui/icons.cpp" "$K/ui/image.cpp" "$K/ui/png.cpp" "$K/ui/jpeg.cpp" "$K/ui/gif.cpp" "$K/ui/webp.cpp" "$K/ui/emoji.cpp" "$WEBP" \
  "$ROOT/tools/webtest/jstest.cpp" "$ASM" "$PRE" "$QOBJ"/*.o -lm -o "$OUT-js" 2>&1 | grep -E "undefined reference|error" | sed 's/.*undefined reference to/undef/' | sort -u | head -40
echo "собрано: $OUT-js"
