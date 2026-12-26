#!/bin/bash
# Каждый образец должен дать свой эталон .txt. Обновить эталоны: check.sh программа write
t=$1; cd "$(dirname "$0")" || exit 1; bad=0; tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
for f in *.docx *.doc *.rtf *.odt *.epub *.pptx *.odp *.ppt.gz *.xls *.xlsx *.ods *.fb2 *.csv *.md; do
  src=$f; [[ $f == *.gz ]] && { gunzip -c "$f" > "$tmp/${f%.gz}"; src=$tmp/${f%.gz}; }
  "$t" "$src" -f > "$tmp/out" 2>/dev/null || { echo "$f: не прочитан"; bad=1; continue; }
  if [ "$2" = write ]; then cp "$tmp/out" "$f.txt"; elif ! cmp -s "$tmp/out" "$f.txt"; then echo "$f: не совпал с эталоном"; diff "$tmp/out" "$f.txt" | head -5; bad=1; fi
done
# Запись docx: прочитали, записали, прочитали снова - текст тот же.
"$t" text.odt -x "$tmp/a.docx"; "$t" text.odt > "$tmp/1" 2>/dev/null; "$t" "$tmp/a.docx" > "$tmp/2" 2>/dev/null; cmp -s "$tmp/1" "$tmp/2" || { echo "docx не сошёлся по кругу"; bad=1; }
[ $bad = 0 ] && echo "документы: ok"; exit $bad
