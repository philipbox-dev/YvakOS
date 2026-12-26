#!/bin/sh
set -e
BRSSL=${1:?brssl}; PEM=${2:?cacert.pem}
OUT=kernel/third_party/cacerts/mozilla_tas.c
N=$("$BRSSL" ta "$PEM" 2>&1 >/dev/null | sed -n 's/.*: \([0-9]*\) trust anchors.*/\1/p')
{
  echo "/* ЫвакОС - корневые сертификаты для HTTPS ($N шт.). Сгенерировано tools/mkcerts.sh - руками не править. */"
  echo '#include "bearssl.h"'
  "$BRSSL" ta "$PEM" 2>/dev/null | grep -v '#include <bearssl.h>' \
    | sed "s/static const br_x509_trust_anchor TAs\[\([0-9]*\)\]/const br_x509_trust_anchor YVAK_TAs[\1]/" \
    | sed "s/#define TAs_NUM *\([0-9]*\)/const size_t YVAK_TAs_NUM = \1;/"
} > "$OUT"
echo "Готово: $OUT ($N сертификатов)"
