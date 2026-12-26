# Тесты и стенд

Ядро нельзя запустить под отладчиком так же удобно, как обычную программу.
Поэтому в ЫвакОС всё, что можно отделить от железа, проверяется на Linux:
настоящие файлы ядра собираются обычным `g++` и гоняются тестами. Если тест
прошёл, а в системе не работает, ищем в том, что тест не покрывает.

## make test

```bash
make test
```

Команда собирает около сорока тестовых программ из `tests/`, почти все с
AddressSanitizer и UndefinedBehaviorSanitizer, и запускает их по очереди.
Первый же провал останавливает сборку. Каждый тест печатает своё имя и `ok`.

| Что | Тесты |
|---|---|
| графика | `test_clip`, `test_blit`, `test_circle`, `test_damage`, `test_warp`, `test_dpi`, `test_display`, `test_flip`, `test_gear`, `test_snap_zone`, `test_magnet_bday` |
| картинки и шрифты | `test_jpeg`, `test_webp`, `test_unifont` |
| файловые системы | `test_fat` с проверкой настоящими `fsck.fat` и `fsck.exfat`, `test_filename` |
| языки | `test_cc` компилирует и исполняет Си, `test_script` гоняет YScript, `test_yvlib` |
| интерфейс | `test_theme`, `test_theme_contrast`, `test_widget_look`, `test_hotkeys`, `test_files_tabs`, `test_pkg` |
| звук и медиа | `test_gain`, `test_tags` |
| сеть | `test_tcp_ranges`, `test_challenge`, `test_tg`, `test_tg_split`, `test_tg_store` |
| NVIDIA | `test_nvidia`, `test_nvidia_vbios`, `test_nvidia_firmware`, `test_nvidia_gsp`, `test_nvidia_gsp_queue`, `test_nvidia_gsp_rpc`, `test_nvidia_gsp_disp`, `test_nvidia_disp`, `test_nvidia_fifo`, `test_nvidia_chan` |
| разное | `test_heap`, `test_alps` по записи тачпада с ноутбука, `test_codepage`, `test_ai` с эталоном модели |

### Как устроен тест

Тесты простые: `assert` и строка в конце. Код ядра подключается напрямую, а то,
чего на Linux нет (куча ядра, журнал, файлы), заменяется заглушками из
`tests/stubs*.cpp`.

```cpp
// tests/test_nvidia_chan.cpp, кусок
static void test_pte_pde() {
    // Видеопамять: адрес >> 4, VALID, апертура 0.
    assert(gpuPte(0x40407000, Aperture::Vram) == (0x40407000ull >> 4 | 1));
    // Системная: SYS_COH (2 << 1) и VOL.
    assert(gpuPte(0x1234000, Aperture::Sys) == (0x1234000ull >> 4 | 1 | 4 | 8));
}

int main() {
    test_pte_pde();
    std::puts("test_nvidia_chan: ok");
}
```

Для драйверов чужого железа тест сверяет байты с источником истины. Смещения
полей в параметрах GSP-RM, например, не считались руками: заголовки nouveau
собраны на компьютере, `offsetof` выписан, а тест проверяет, что сборка
параметров кладёт поля ровно туда.

### Новый тест

1. Создать `tests/test_что-то.cpp` с `main`, который печатает `test_что-то: ok`.
2. Добавить в цель `test` в `Makefile` две строки по образцу соседей:

```make
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_что-то tests/test_что-то.cpp kernel/src/путь/к/файлу.cpp
	@$(BUILD)/tests/test_что-то
```

## Стенд QEMU

Для проверок, где нужен живой интерфейс, есть стенд `tools/stend/`. Он
запускает QEMU без окна и управляет им через QMP: нажимает клавиши, двигает
мышь, делает снимки экрана. Так проверяется, что окно открылось, кнопка
нажимается, а текст не вылезает за край.

```bash
export MACH=q35                      # иначе мышь VMMouse теряет щелчки
python3 tools/stend/q.py start       # запустить build/yvakos.iso
bash tools/stend/wiz.sh              # пройти мастер первого запуска
python3 tools/stend/q.py key ctrl+alt+t
python3 tools/stend/q.py type neofetch
python3 tools/stend/q.py key ret
python3 tools/stend/q.py shot terminal     # /tmp/yvak-stend/terminal.png
python3 tools/stend/q.py stop
```

| Команда | Что делает |
|---|---|
| `start [ядер]` | запустить QEMU, журнал ядра в `/tmp/yvak-stend/serial.log` |
| `key сочетание...` | нажать клавиши, например `ctrl+c` или `f5` |
| `type текст` | набрать текст латиницей |
| `click x y [кнопка]`, `dclick x y` | щелчок и двойной щелчок |
| `drag x1 y1 x2 y2` | перетащить левой кнопкой |
| `wheel x y n` | n щелчков колеса вниз, отрицательное число вверх |
| `shot имя` | снимок экрана в PNG |
| `stop` | выключить |

Стенд берёт образ из `~/.cache/yvak-g/build`, если переменная `ISO` не
указывает другой. Удобно собирать проверочный образ в отдельной копии дерева,
чтобы не мешать сборке флешки в основном.

## Проверка на железе

Часть вещей проверяется только на настоящей машине: видеокарта, Wi-Fi, тачпады,
звук на ноутбуках. Для них драйверы пишут подробные журналы в домашнюю папку и
сразу сбрасывают их на флешку, чтобы журнал пережил зависание. Начинать разбор
всегда стоит с журнала:

| Журнал | Откуда |
|---|---|
| `dmesg` | журнал ядра, он же идёт в COM1 |
| `~/fwsec.log` | запуск GSP, дисплей, второй монитор |
| `~/nvidia-движки.log` | `gpu engines` |
| `~/nvidia-канал.log` | `gpu chan` |
| `~/nvidia-копировщик.log` | `gpu ce` |
| `usb лог` | шаги драйвера xHCI |
| Настройки, "Система", "Сохранить отчёт" | сводка о машине в Документы |
