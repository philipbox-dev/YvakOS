# simplewebp

Декодер WebP (VP8 и VP8L с прозрачностью) в одном заголовке. Анимацию не читает.

- Авторы: Google Inc., Miku AuahDark, https://github.com/MikuAuahDark/simplewebp
- Лицензия: BSD-3-Clause с патентным грантом WebM (текст в конце `simplewebp.h`)
- Версия 20260718. Обёртка для ЫвакОС - `kernel/src/ui/webp.cpp`.

Файлы приходят из сети от чужих людей, поэтому `make test` гоняет декодер под
ASan на испорченных данных (`tests/test_webp.cpp`).

Правки в `simplewebp.h`:

- `swebp__proxy_read`: на границе куска длина чтения считалась как
  `size - (length - nextpos)`, то есть больше запрошенного, и обрезанный файл
  писал за буфер на стеке. Стало `length - pos`.
