#!/bin/sh
# ЫвакОС: свежая сборка на флешку одной командой. Открывает окно прошивки
# (tools/flash_gtk.py). Без графики или GTK4 откатываемся на старое Tk-окно.
cd "$(dirname "$0")" || exit 1

printf '\033[1;31m'
cat <<'EOF'
  ██╗   ██╗    ЫВАКОС
  ╚██╗ ██╔╝    ПРОШИВКА ФЛЕШКИ
   ╚████╔╝     ─────────────────
    ╚██╔╝      пароль спросит pkexec,
     ██║       только когда дойдёт до записи
     ╚═╝
EOF
printf '\033[0m'

if [ -z "$WAYLAND_DISPLAY" ] && [ -z "$DISPLAY" ]; then
    echo "Нет графики. Без окна прошить можно так:"
    echo "  make usb && pkexec python3 \"$PWD/tools/flash_write.py\" \"$PWD/build/esp.img\" /dev/sdX system"
    exit 1
fi

if python3 -c "import gi; gi.require_version('Gtk', '4.0')" 2>/dev/null; then
    exec python3 tools/flash_gtk.py "$@"
fi
echo "GTK4 для Python не нашёлся (пакет python-gobject), открываю старое окно."
exec python3 tools/flash.py "$@"
