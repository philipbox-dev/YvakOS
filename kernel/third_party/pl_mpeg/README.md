# pl_mpeg

Декодер MPEG-1 видео и MP2 звука, демультиплексор MPEG-PS. Один заголовочный
файл, без зависимостей.

- Автор: Dominic Szablewski, https://github.com/phoboslab/pl_mpeg
- Лицензия: MIT (текст в начале `plmpeg.h`)
- Взято как есть, без правок. Обёртка для ЫвакОС - `kernel/src/media/mpeg.cpp`.

Поддерживается `.mpg` (MPEG-1 Program Stream). Современные `.mp4` (H.264) этот
декодер не читает, их надо перегонять:

    ffmpeg -i кино.mp4 -c:v mpeg1video -q:v 6 -c:a mp2 -b:a 128k -f mpeg кино.mpg
