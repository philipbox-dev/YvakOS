# ЫвакОС - система сборки. © Ывак Inc.
#
# Цели:
#   make            - собрать ядро (build/yvakos.elf)
#   make iso        - собрать загрузочный образ (build/yvakos.iso) через Limine
#   make run        - запустить в QEMU через UEFI (OVMF)
#   make run-bios   - запустить в QEMU через Legacy BIOS
#   make test       - тесты отсечения графики (собираются под хост)
#   make clean      - очистить build/
#
# Полезные переменные:
#   OPT=-O0   - собрать ядро без оптимизации (для отладки в gdb)
#   KVM=0     - запустить QEMU без аппаратного ускорения
#   LITE=1    - облегчённая сборка (без картинок, в build-lite/)
#
# Компилятор выбирается автоматически: x86_64-elf-g++ если установлен,
# иначе clang++ (--target=x86_64-elf). Линковка - host ld (поддерживает elf_x86_64).

# ---- Архитектура ----
# По умолчанию x86-64 (ПК). Для Raspberry Pi 4:  make ARCH=aarch64 iso-arm
ARCH ?= x86_64

ifeq ($(ARCH),aarch64)
  # ---- Тулчейн AArch64 bare-metal (Raspberry Pi 4 / Cortex-A72) ----
  # GNU ld хоста не умеет aarch64 - линкуем через ld.lld, objcopy через llvm-objcopy.
  CXX          := clang++
  LD           := ld.lld
  OBJCOPY      := llvm-objcopy
  TARGETFLAGS  := --target=aarch64-elf
  EXTRACXX     :=
  ARCHCXXFLAGS := -mgeneral-regs-only -mcmodel=small -nostdinc++
  ARCHASFLAGS  :=
  LDEMU        := -m aarch64elf
  LINKERLD     := kernel/linker-rpi4.ld
else
  # ---- Тулчейн x86-64 (по умолчанию) ----
  ifneq ($(shell command -v x86_64-elf-g++ 2>/dev/null),)
    CXX          := x86_64-elf-g++
    LD           := x86_64-elf-ld
    TARGETFLAGS  :=
    EXTRACXX     := -fno-stack-clash-protection
  else
    CXX          := clang++
    LD           := ld
    TARGETFLAGS  := --target=x86_64-elf
    EXTRACXX     :=
  endif
  ARCHCXXFLAGS := -m64 -march=x86-64 -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
                  -mgeneral-regs-only -mcmodel=kernel
  ARCHASFLAGS  := -m64
  LDEMU        := -m elf_x86_64
  LINKERLD     := kernel/linker.ld
  LIMINE_EFI   := BOOTX64.EFI
endif

# ---- Облегчённая сборка (LITE=1 или цель `make lite`) ----
# Зачем: обычный образ на 8 МБ - это на 3,2 МБ обои, на 3 МБ загрузчик UEFI и
# по мелочи иконки с лого. Системе всё это не нужно, чтобы работать: фон
# рисуется формулой, иконки - примитивами. Обычная сборка не меняется ни на
# байт, всё живёт в отдельном каталоге и под своим именем.
LITE ?= 0
ifeq ($(LITE),1)
  BUILD  := build-lite
  ISO    := $(BUILD)/yvakos-lite.iso
  # -Os вместо -O2 и вырезание неиспользуемых секций: код ядра меньше на треть.
  EXTRACXX += -DYVAK_LITE -Os -ffunction-sections -fdata-sections
  LDEXTRA  := --gc-sections
else
  BUILD  := build
  ISO    := $(BUILD)/yvakos.iso
endif

# Имя готового ядра ЗАВИСИТ ОТ АРХИТЕКТУРЫ, и это не косметика.
# Раньше и x86, и aarch64 линковались в один и тот же build/yvakos.elf: стоило
# после обычной сборки сделать `make ARCH=aarch64`, как x86-ядро молча
# заменялось ARM-ным, а следующий `make iso` спокойно паковал его в образ.
# Limine на таком встречает "PANIC: elf: Not an x86-64 ELF file", и искать
# причину идёшь куда угодно, только не в Makefile. Объекты были разделены, а
# результат линковки - нет.
ifeq ($(ARCH),x86_64)
  KERNEL := $(BUILD)/yvakos.elf
else
  KERNEL := $(BUILD)/yvakos-$(ARCH).elf
endif

# Объекты тоже раздельно по архитектуре.
OBJDIR := $(BUILD)/obj/$(ARCH)

# ---- Флаги ----
# OPT задаётся отдельно, потому что облегчённая сборка ставит свой -Os (см. выше)
# и второй -O2 в хвосте флагов его бы перебил.
#
# Уровень оптимизации тут не косметика: без -O ядро собиралось с -O0 (умолчание
# clang), и графика буквально ползала - каждый пиксель проходил через невстроенный
# вызов. Если надо отлаживаться в gdb - собирай `make OPT=-O0 -g`.
OPT ?= -O2
ifeq ($(LITE),1)
  OPT :=
endif

CXXFLAGS := $(TARGETFLAGS) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-stack-protector -fno-builtin $(OPT) $(EXTRACXX) \
            -fno-pic -fno-pie $(ARCHCXXFLAGS) \
            -Wall -Wextra -Ikernel/src

# -DYVAK_LITE нужен и ассемблеру: icon_data.S по нему пропускает .incbin.
ASFLAGS := $(TARGETFLAGS) -ffreestanding $(ARCHASFLAGS) $(if $(filter 1,$(LITE)),-DYVAK_LITE,)

LDFLAGS := -nostdlib -static -z max-page-size=0x1000 $(LDEMU) -T $(LINKERLD) $(LDEXTRA)

# ---- Исходники ----
ifeq ($(ARCH),aarch64)
  # Milestone 1 RPi4 bare-metal: переносимое ядро (графика/шрифт) + старт + mailbox-FB.
  # По мере порта (GIC/таймер/MMU/pmm/USB) список растёт до полного ядра.
  SRCS_CPP := kernel/src/boot_rpi4.cpp kernel/src/framebuffer.cpp \
              kernel/src/font.cpp kernel/src/console.cpp kernel/src/lib/string.cpp \
              kernel/src/mem/pmm.cpp
  SRCS_ASM := kernel/src/start_rpi4.S kernel/src/font_data.S
else
  # x86-64: всё ядро, кроме точек входа других архитектур.
  SRCS_CPP := $(filter-out kernel/src/boot_aarch64.cpp kernel/src/boot_rpi4.cpp,\
                $(shell find kernel/src -name '*.cpp'))
  SRCS_ASM := $(filter-out kernel/src/start_rpi4.S,$(shell find kernel/src -name '*.S'))
endif
OBJS     := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(SRCS_CPP)) \
            $(patsubst kernel/%.S,$(OBJDIR)/%.S.o,$(SRCS_ASM))

# ---- Модуль инференса: единственный кусок ядра со включённым SSE ----
# Всё остальное ядро принципиально собирается с -mgeneral-regs-only: так
# обработчикам прерываний не нужно сохранять регистры SSE, и переключение
# контекста остаётся дешёвым. Но языковая модель это миллиарды умножений
# float, и на целых числах она считалась бы секундами за токен.
#
# Поэтому SSE включается ровно для kernel/src/ai/, а планировщик сохраняет
# состояние FPU через FXSAVE (см. cpu/fpu.cpp и sched/sched.cpp).
AI_SRCS := $(wildcard kernel/src/ai/*.cpp)
AI_OBJS := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(AI_SRCS))
AI_CXXFLAGS := $(filter-out -mno-sse -mno-sse2 -mno-mmx -mgeneral-regs-only,$(CXXFLAGS)) \
               -msse -msse2 -mfpmath=sse

# ---- Пользовательские программы (кольцо 3) ----
# Добавить программу: положить userland/имя.c и дописать имя в USER_PROGS.
# Строки module_path/module_string в limine.conf добавятся автоматически.
USER_PROGS := hello catch paint tetris snake 2048 mines arkanoid pong life mandel matrix calc
USER_BINS  := $(patsubst %,$(BUILD)/userland/%.bin,$(USER_PROGS))
UCFLAGS    := --target=x86_64-elf -ffreestanding -fPIC -fno-stack-protector \
              -mno-sse -mno-mmx -mno-red-zone -mgeneral-regs-only -O2 -Wall -Iuserland

# ---- Картинки/фото пользователя (images/*.png|jpg -> формат ЫвакОС .ykt) ----
# Чтобы добавить своё фото: положи файл в images/ и пересобери (make).
# Лого рабочего стола = images/logo.png. Сгенерировать стандартное лого:
#   python3 tools/genlogo.py
# Обои рабочего стола = images/wall.png|jpg (конвертируются в бОльшем разрешении).
# В облегчённой сборке картинок нет: ни обоев, ни лого, ни пользовательских.
ifeq ($(LITE),1)
ALL_IMGS :=
else
ALL_IMGS := $(wildcard images/*.png) $(wildcard images/*.jpg) $(wildcard images/*.jpeg)
endif
# Обои ищем отдельно от общего списка картинок - и в облегчённой сборке их
# тоже не должно быть: иначе wall.ykt на 3,2 МБ спокойно уезжает в образ мимо
# пустого ALL_IMGS (наступил на это при первой сборке).
ifeq ($(LITE),1)
WALL_SRC :=
else
WALL_SRC := $(firstword $(wildcard images/wall.png images/wall.jpg images/wall.jpeg))
endif
WALL_BIN := $(if $(WALL_SRC),$(BUILD)/img/wall.ykt,)
IMG_SRCS := $(filter-out images/wall.png images/wall.jpg images/wall.jpeg,$(ALL_IMGS))

# ---- Сменные обои (wallpapers/*) ----
# Всё, что лежит в wallpapers/, становится обоями на выбор в Настройках.
# Складывать туда картинки может кто угодно, трогать Makefile для этого не надо.
# Префикс "oboi-" в имени модуля - метка для ядра: по ней boot.cpp раскладывает
# файлы в папку "Обои", а не в общие "Картинки".
ifeq ($(LITE),1)
WALLPAPER_SRCS :=
else
WALLPAPER_SRCS := $(wildcard wallpapers/*.png) $(wildcard wallpapers/*.jpg) $(wildcard wallpapers/*.jpeg)
endif
WALLPAPER_BINS := $(patsubst wallpapers/%.png,$(BUILD)/img/oboi-%.ykt,$(filter %.png,$(WALLPAPER_SRCS))) \
                  $(patsubst wallpapers/%.jpg,$(BUILD)/img/oboi-%.ykt,$(filter %.jpg,$(WALLPAPER_SRCS))) \
                  $(patsubst wallpapers/%.jpeg,$(BUILD)/img/oboi-%.ykt,$(filter %.jpeg,$(WALLPAPER_SRCS)))

# ---- Аватарки пользователей (avatars/*) ----
# Как и обои: имя файла становится подписью, префикс "avatar-" - метка для ядра.
# Размер маленький (96 px), поэтому в образе они почти ничего не весят.
ifeq ($(LITE),1)
AVATAR_SRCS :=
else
AVATAR_SRCS := $(wildcard avatars/*.png) $(wildcard avatars/*.jpg) $(wildcard avatars/*.jpeg)
endif
AVATAR_BINS := $(patsubst avatars/%.png,$(BUILD)/img/avatar-%.ykt,$(filter %.png,$(AVATAR_SRCS))) \
               $(patsubst avatars/%.jpg,$(BUILD)/img/avatar-%.ykt,$(filter %.jpg,$(AVATAR_SRCS))) \
               $(patsubst avatars/%.jpeg,$(BUILD)/img/avatar-%.ykt,$(filter %.jpeg,$(AVATAR_SRCS)))

# ---- Системные звуки (sounds/*.wav) ----
# Имена файлов фиксированные (см. sounds/README.md): по ним ядро находит звук
# для события. Префикс "zvuk-" - метка для boot.cpp.
ifeq ($(LITE),1)
SOUND_SRCS :=
else
SOUND_SRCS := $(wildcard sounds/*.wav)
endif
SOUND_BINS := $(patsubst sounds/%.wav,$(BUILD)/snd/zvuk-%.ykw,$(SOUND_SRCS))

IMG_BINS := $(patsubst images/%.png,$(BUILD)/img/%.ykt,$(filter %.png,$(IMG_SRCS))) \
            $(patsubst images/%.jpg,$(BUILD)/img/%.ykt,$(filter %.jpg,$(IMG_SRCS))) \
            $(patsubst images/%.jpeg,$(BUILD)/img/%.ykt,$(filter %.jpeg,$(IMG_SRCS))) \
            $(WALL_BIN) $(WALLPAPER_BINS) $(AVATAR_BINS) $(SOUND_BINS)

# ---- Карта модулей ----
# На загрузочном разделе ESP файловая система FAT32, а в ней кириллица в именах
# живёт только как длинное имя (LFN); короткое становится "ZVUK-_~1.YKW".
# Limine ищет модуль по имени из limine.conf и такой файл не находит - образ
# для флешки падал в "Failed to open module ... zvuk-????.ykw", хотя ISO с теми
# же файлами грузился (там Rock Ridge и честный UTF-8).
#
# Поэтому на диске все модули лежат под безопасными именами mod01.ykt, mod02.ykw
# и т.д., а НАСТОЯЩЕЕ имя едет отдельным полем module_string - его ядро и берёт
# (см. registerPrograms в boot.cpp). Заодно это снимает вопрос с любыми будущими
# именами: пробелы, юникод, что угодно.
# ---- Языковая модель ----
# Файл готовится из GGUF конвертером tools/model2ykm.py и кладётся в models/.
# Его нет в репозитории (около гигабайта), поэтому если файла нет - система
# просто собирается без модели, а команда "разум" честно об этом говорит.
#   python3 tools/model2ykm.py путь/к/модели.gguf models/model.ykm
# В облегчённой сборке модель не подключается никогда.
ifeq ($(LITE),1)
MODEL_SRC :=
else
MODEL_SRC := $(wildcard models/model.ykm)
endif

MODMAP := $(BUILD)/modmap

$(MODMAP): Makefile $(IMG_BINS) $(MODEL_SRC)
	@mkdir -p $(@D)
	@rm -f $@
	@touch $@
	@i=0; for f in $(IMG_BINS); do \
	  b=$$(basename $$f); ext=$${b##*.}; i=$$((i+1)); \
	  printf 'mod%02d.%s\t%s\t%s\n' $$i $$ext $$f $$b >> $@; \
	done
	@# Модель едет под своим ASCII-именем: оно и так безопасно для FAT32.
	@for f in $(MODEL_SRC); do \
	  printf 'model.ykm\t%s\tmodel.ykm\n' "$$f" >> $@; \
	done

# limine.conf генерируется из базы + списков программ/картинок (см. правило ниже).
LIMINECONF := $(BUILD)/limine.conf

# ---- Прошивка UEFI (OVMF) для QEMU ----
OVMF := $(firstword $(wildcard \
          /usr/share/ovmf/x64/OVMF.4m.fd \
          /usr/share/edk2/x64/OVMF.4m.fd \
          /usr/share/edk2-ovmf/x64/OVMF.4m.fd \
          /usr/share/OVMF/OVMF.4m.fd \
          /usr/share/OVMF/OVMF_CODE.fd))

QEMU      := qemu-system-x86_64
QEMU_MEM  := 6G
DISK      := build/yvak.img
# PC-пищалка и звуковая карта -> хостовой звук (PipeWire).
# Если бэкенда нет - поменяй на pa/alsa/sdl.
AUDIO     := -audiodev pipewire,id=snd0
# Звуковая карта: Intel HDA - ровно то, что стоит на реальных платах, так что
# драйвер отлаживается в QEMU и работает на железе без переделок.
SOUNDCARD := -device intel-hda -device hda-output,audiodev=snd0
# USB-контроллер xHCI + клавиатура/мышь - только для теста USB (make run-usb).
# В обычном run НЕ добавляем: иначе QEMU отдаёт ввод USB-устройству, а PS/2 "немеет".
USB       := -device qemu-xhci,id=xhci -device usb-kbd -device usb-mouse

# Аппаратное ускорение. Без него QEMU эмулирует каждую инструкцию (TCG), и
# оболочка ползает не потому, что она медленная, а потому что медленно ВСЁ.
# Включаем, только если /dev/kvm реально доступен на запись - иначе QEMU просто
# не запустится, а это хуже, чем медленно. Отключить вручную: make run KVM=0
KVM ?= $(if $(wildcard /dev/kvm),1,0)
ifeq ($(KVM),1)
  ACCEL := -accel kvm -cpu host
else
  ACCEL :=
endif

QEMUFLAGS := -machine q35,pcspk-audiodev=snd0 $(ACCEL) $(AUDIO) $(SOUNDCARD) -m $(QEMU_MEM) -smp 4 -serial stdio -no-reboot

.PHONY: all iso run run-sdl run-usb usb run-usbimg run-usbdisk run-disk run-bios kernel8 run-rpi4 sdimg-rpi4 clean toolinfo

all: $(KERNEL)

toolinfo:
	@echo "CXX = $(CXX)   LD = $(LD)   OVMF = $(OVMF)"

# ---- Компиляция ----
$(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/%.S.o: kernel/%.S
	@mkdir -p $(@D)
	$(CXX) $(ASFLAGS) -c $< -o $@

# Инференс - со своими флагами (SSE). Статический шаблон имеет приоритет
# над общим правилом выше.
$(AI_OBJS): $(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(AI_CXXFLAGS) -c $< -o $@

# ---- Сборка пользовательских программ (плоский бинарник по 0x400000) ----
$(BUILD)/userland/%.bin: userland/%.c userland/yvakos.h userland/user.ld
	@mkdir -p $(@D)
	clang $(UCFLAGS) -c $< -o $(BUILD)/userland/$*.o
	$(LD) -T userland/user.ld $(BUILD)/userland/$*.o -o $(BUILD)/userland/$*.elf
	objcopy -O binary $(BUILD)/userland/$*.elf $@
	@echo "Собрана программа: $@"

# ---- Конвертация картинок пользователя в формат ЫвакОС (.ykt) ----
# Обои (wall.*) - в высоком разрешении (900), остальные картинки - 420.
$(BUILD)/img/wall.ykt: $(WALL_SRC) tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 900
# Аватарки: маленький квадрат, альфа сохраняется.
$(BUILD)/img/avatar-%.ykt: avatars/%.png tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 96
$(BUILD)/img/avatar-%.ykt: avatars/%.jpg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 96
$(BUILD)/img/avatar-%.ykt: avatars/%.jpeg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 96

# Звуки: приводятся к 48 кГц стерео 16 бит - ровно то, что играет микшер ядра.
$(BUILD)/snd/zvuk-%.ykw: sounds/%.wav tools/wav2ykw.py
	@mkdir -p $(@D)
	python3 tools/wav2ykw.py $< $@

# Сменные обои из wallpapers/ - тем же разрешением, что и основные.
$(BUILD)/img/oboi-%.ykt: wallpapers/%.png tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 900
$(BUILD)/img/oboi-%.ykt: wallpapers/%.jpg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 900
$(BUILD)/img/oboi-%.ykt: wallpapers/%.jpeg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 900
$(BUILD)/img/%.ykt: images/%.png tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 420
$(BUILD)/img/%.ykt: images/%.jpg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 420
$(BUILD)/img/%.ykt: images/%.jpeg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 420

# ---- Генерация limine.conf (база + модули программ + модули картинок) ----
$(LIMINECONF): limine.base.conf Makefile $(USER_BINS) $(MODMAP)
	@mkdir -p $(@D)
	@cp limine.base.conf $@
	@for p in $(USER_PROGS); do \
	  printf '    module_path: boot():/boot/%s.bin\n    module_string: %s.bin\n' "$$p" "$$p" >> $@; \
	done
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  printf '    module_path: boot():/boot/%s\n    module_string: %s\n' "$$alias" "$$orig" >> $@; \
	done < $(MODMAP)
	@echo "Сгенерирован $@ (программ: $(words $(USER_PROGS)), ресурсов: $(words $(IMG_BINS)))"

# ---- Тесты (собираются под хост, обычным g++) ----
# Проверяют отсечение графических примитивов: их логика чистая, ядро для этого
# поднимать незачем, а поймать "край окна вылез с другой стороны экрана" глазами
# в QEMU - то ещё удовольствие.
.PHONY: test
test:
	@mkdir -p $(BUILD)/tests
	g++ -std=c++20 -O2 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_clip tests/test_clip.cpp tests/stubs.cpp kernel/src/framebuffer.cpp
	@$(BUILD)/tests/test_clip
	@# Тест языковой модели: собирает ядерные ai/ykm.cpp и ai/tokenizer.cpp под
	@# хост и сверяет их с числами из эталона tools/ykm_ref.py. Без файла
	@# models/model.ykm тест сам себя пропускает.
	g++ -std=c++20 -O2 -msse2 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_ai tests/test_ai.cpp tests/stubs_ai.cpp \
	    kernel/src/ai/ykm.cpp kernel/src/ai/tokenizer.cpp kernel/src/ai/llama.cpp
	@$(BUILD)/tests/test_ai

# ---- Линковка ядра ----
$(KERNEL): $(OBJS) $(LINKERLD)
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS) -o $@ $(OBJS)
	@echo "Собрано ядро: $@ ($(ARCH))"

# ---- Загрузочный ISO (BIOS + UEFI) через Limine ----
LIMINE_DIR := /usr/share/limine
# `make lite` - то же самое, но с LITE=1 (и в своём каталоге build-lite).
.PHONY: lite lite-run
lite:
	@$(MAKE) LITE=1 iso
	@ls -l $(BUILD_LITE_ISO) 2>/dev/null || true
lite-run:
	@$(MAKE) LITE=1 run
BUILD_LITE_ISO := build-lite/yvakos-lite.iso

iso: $(ISO)
$(ISO): $(KERNEL) $(USER_BINS) $(MODMAP) $(LIMINECONF)
	rm -rf $(BUILD)/iso_root
	mkdir -p $(BUILD)/iso_root/boot/limine $(BUILD)/iso_root/EFI/BOOT
	@# Страховка от чужой архитектуры в образе. Limine на ARM-ядре говорит
	@# "PANIC: elf: Not an x86-64 ELF file" уже при загрузке, и по этому
	@# сообщению совершенно непонятно, что виновата сборка. Лучше поймать здесь.
	@file -b $(KERNEL) | grep -q x86-64 \
	  || { echo "ОШИБКА: $(KERNEL) собран не под x86-64 - образ делать нельзя."; \
	       echo "        Сделай: make clean && make"; exit 1; }
	cp $(KERNEL) $(BUILD)/iso_root/boot/yvakos.elf
	cp $(USER_BINS) $(BUILD)/iso_root/boot/
	@# strip обязателен: пустой список после конкатенации остаётся строкой из
	@# пробелов, и $(if) считает её непустой - cp уходит без аргументов.
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  cp "$$src" $(BUILD)/iso_root/boot/"$$alias"; \
	done < $(MODMAP)
	cp $(LIMINECONF) $(BUILD)/iso_root/boot/limine/
	cp $(LIMINE_DIR)/limine-bios.sys      $(BUILD)/iso_root/boot/limine/
	cp $(LIMINE_DIR)/limine-bios-cd.bin   $(BUILD)/iso_root/boot/limine/
	cp $(LIMINE_DIR)/BOOTX64.EFI          $(BUILD)/iso_root/EFI/BOOT/
ifeq ($(LITE),1)
	@# Свой загрузочный раздел UEFI вместо готового limine-uefi-cd.bin.
	@# Тот занимает ровно 3 МиБ, потому что несёт загрузчики для всех
	@# архитектур сразу; нам нужен один BOOTX64.EFI, и он помещается в 512 КиБ.
	@# Это самая крупная экономия во всей облегчённой сборке.
	rm -f $(BUILD)/esp-lite.img
	@# 1,44 МБ и FAT12 - классический формат загрузочного образа El Torito,
	@# который понимают все прошивки. Меньше не делаем: BOOTX64.EFI занимает
	@# 360 КБ, и в полумегабайтный раздел он молча не влезал - mcopy при этом
	@# не ругался, а UEFI потом просто не находил, с чего грузиться.
	mformat -C -f 1440 -i $(BUILD)/esp-lite.img ::
	mmd -i $(BUILD)/esp-lite.img ::/EFI ::/EFI/BOOT
	mcopy -i $(BUILD)/esp-lite.img $(LIMINE_DIR)/BOOTX64.EFI ::/EFI/BOOT/
	@# Проверяем, что загрузчик действительно внутри: собрать образ, с которого
	@# не грузятся, - худший исход из возможных.
	@mdir -i $(BUILD)/esp-lite.img ::/EFI/BOOT | grep -qi BOOTX64 \
	  || { echo "ОШИБКА: BOOTX64.EFI не попал в загрузочный раздел"; exit 1; }
	cp $(BUILD)/esp-lite.img $(BUILD)/iso_root/boot/limine/limine-uefi-cd.bin
	@# Сжатие ядра: Limine умеет разжимать модули на лету, а ELF ужимается вдвое.
	@strip -s $(BUILD)/iso_root/boot/yvakos.elf 2>/dev/null || true
else
	cp $(LIMINE_DIR)/limine-uefi-cd.bin   $(BUILD)/iso_root/boot/limine/
endif
	xorriso -as mkisofs -R -r -J \
	  -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
	  -hfsplus -apm-block-size 2048 \
	  --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
	  --protective-msdos-label \
	  $(BUILD)/iso_root -o $(ISO)
	limine bios-install $(ISO)
	@echo "Собран образ: $(ISO)"

# ---- Запуск ----
# SATA-диск (через AHCI на q35) - постоянная ФС работает и в обычном запуске.
SATADISK := -drive id=disk,if=none,file=$(DISK),format=raw -device ide-hd,drive=disk

run: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO) $(SATADISK)

# Запуск с USB-устройствами для проверки xHCI (команда `usb` в терминале).
run-usb: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -cdrom $(ISO) $(SATADISK)

# SDL-фронтенд держит захват мыши до Ctrl+Alt+G (удобнее для PS/2-мыши).
run-sdl: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO) $(SATADISK) -display sdl

# Постоянное хранилище: машина pc (i440fx) с настоящим ATA-диском (PIO).
# Образ диска сохраняется между запусками - это и есть постоянная ФС.
# Диск для `make run`. Раньше это был просто пустой сырой файл на 16 МБ - без
# таблицы разделов. Из-за этого ОС не находила раздел YVAK, ФС никогда не
# монтировалась, и НИЧЕГО не сохранялось между запусками: профиль пользователя
# заводился заново на каждой загрузке, и мастер первого запуска встречал снова
# и снова. Теперь размечаем GPT с разделом YVAK - ровно тем, который ищет ядро.
$(DISK):
	@mkdir -p $(@D)
	dd if=/dev/zero of=$(DISK) bs=1M count=64 status=none
	@sgdisk -Z $(DISK) >/dev/null 2>&1 || true
	@sgdisk -n 1:2048:0 -t 1:8300 -c 1:YVAK $(DISK) >/dev/null 2>&1 || \
	  echo "ВНИМАНИЕ: нет sgdisk - диск без разделов, файлы сохраняться не будут"

# ---- Образ для USB-флешки (GPT: раздел 1 = ESP FAT32, раздел 2 = YVAK) ----
# ESP: загрузчик Limine, ядро, программы. YVAK: персистентная ФС ЫвакОС -
# ОС форматирует его при первом старте и хранит там файлы (не трогая загрузчик).
USBIMG := $(BUILD)/yvakos-usb.img
usb: $(USBIMG)
$(USBIMG): $(KERNEL) $(USER_BINS) $(MODMAP) $(LIMINECONF)
	@# Та же страховка, что и в правиле ISO: образ для флешки собирается из того
	@# же $(KERNEL), и ARM-ядро сюда попадёт так же незаметно.
	@file -b $(KERNEL) | grep -q x86-64 \
	  || { echo "ОШИБКА: $(KERNEL) собран не под x86-64 - образ делать нельзя."; \
	       echo "        Сделай: make clean && make"; exit 1; }
	rm -f $(BUILD)/esp.img
	dd if=/dev/zero of=$(BUILD)/esp.img bs=1M count=1024 status=none
	mkfs.fat -F32 $(BUILD)/esp.img >/dev/null
	mmd   -i $(BUILD)/esp.img ::/EFI ::/EFI/BOOT ::/boot ::/boot/limine
	mcopy -i $(BUILD)/esp.img $(LIMINE_DIR)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $(BUILD)/esp.img $(LIMINECONF) ::/limine.conf
	mcopy -i $(BUILD)/esp.img $(LIMINECONF) ::/EFI/BOOT/limine.conf
	mcopy -i $(BUILD)/esp.img $(LIMINECONF) ::/boot/limine/limine.conf
	mcopy -i $(BUILD)/esp.img $(KERNEL) ::/boot/yvakos.elf
	for b in $(USER_BINS); do mcopy -i $(BUILD)/esp.img $$b ::/boot/; done
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  mcopy -i $(BUILD)/esp.img "$$src" ::/boot/"$$alias"; \
	done < $(MODMAP)
	dd if=/dev/zero of=$(USBIMG) bs=1M count=1200 status=none
	sgdisk -Z $(USBIMG) >/dev/null 2>&1 || true
	sgdisk -n 1:2048:+1024M -t 1:ef00 -c 1:ЫвакОС \
	       -n 2:0:0         -t 2:8300 -c 2:YVAK $(USBIMG) >/dev/null
	dd if=$(BUILD)/esp.img of=$(USBIMG) bs=512 seek=2048 conv=notrunc status=none
	@echo "Готов образ для флешки: $(USBIMG)  (раздел 2 YVAK - под ФС)"
	@echo "Записать:  sudo dd if=$(USBIMG) of=/dev/sdX bs=4M oflag=sync status=progress"

# Проверить USB-образ прямо в QEMU (UEFI), как будто это флешка.
run-usbimg: $(USBIMG)
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -drive file=$(USBIMG),format=raw,if=none,id=ud -device usb-storage,drive=ud 2>/dev/null || \
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -drive file=$(USBIMG),format=raw

# Проверка персистентности ФС: образ подключается как SATA/AHCI-диск, который
# видит blk-драйвер ядра. UEFI грузится с ESP того же диска, ОС монтирует раздел
# YVAK. Создай файл, перезагрузи (в QEMU: system_reset) - файл должен уцелеть.
run-usbdisk: $(USBIMG)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) \
	  -drive file=$(USBIMG),format=raw,if=none,id=yvakdisk \
	  -device ahci,id=ahci -device ide-hd,drive=yvakdisk,bus=ahci.0

run-disk: $(ISO) $(DISK)
	$(QEMU) -machine pc,pcspk-audiodev=snd0 $(ACCEL) $(AUDIO) -m $(QEMU_MEM) -smp 4 -no-reboot \
	  -bios $(OVMF) -cdrom $(ISO) -boot d \
	  -drive if=ide,file=$(DISK),format=raw

run-bios: $(ISO)
	$(QEMU) $(QEMUFLAGS) -cdrom $(ISO)

# ==== Raspberry Pi 4 - bare-metal kernel8.img (БЕЗ UEFI/Limine) ====
# Прошивка VideoCore грузит kernel8.img по 0x80000; мы сами EL2->EL1, mailbox-FB.
# Limine на RPi4 НЕ годится: Cortex-A72 (ARMv8.0) входит на EL2 без VHE.
#
# Сборка ядра:  make kernel8          (build/kernel8.img)
# Тест в QEMU:  make run-rpi4         (QEMU -M raspi4b -kernel kernel8.img)
# Образ SD:     make sdimg-rpi4       (build/yvakos-rpi4.img - прошивка Pi + kernel8.img)
# Прошить SD:   sudo dd if=build/yvakos-rpi4.img of=/dev/sdX bs=4M oflag=sync
KERNEL8  := $(BUILD)/kernel8.img
QEMU_ARM := qemu-system-aarch64
# Каталог с прошивкой Pi (распакованный pftf/RPi4 zip): start4.elf, fixup4.dat, dtb.
RPI_FW   := $(BUILD)/rpi4/fw

kernel8:
	+$(MAKE) ARCH=aarch64 $(KERNEL8)

# Правило выполняется уже в контексте ARCH=aarch64 (см. kernel8).
$(KERNEL8): $(KERNEL)
	$(OBJCOPY) -O binary $(KERNEL) $@
	@echo "Собран kernel8.img: $@ ($$(stat -c%s $@) байт)"

run-rpi4: kernel8
	$(QEMU_ARM) -M raspi4b -kernel $(KERNEL8) -serial stdio -no-reboot

# Собрать готовый образ SD-карты (FAT32: прошивка Pi + config.txt + kernel8.img).
sdimg-rpi4: kernel8
	@test -f $(RPI_FW)/start4.elf || { echo "Нет прошивки Pi в $(RPI_FW) (распакуй pftf/RPi4 zip туда)"; exit 1; }
	rm -f $(BUILD)/esp-rpi4.img
	dd if=/dev/zero of=$(BUILD)/esp-rpi4.img bs=1M count=128 status=none
	mkfs.fat -F32 -n YVAKRPI4 $(BUILD)/esp-rpi4.img >/dev/null
	mcopy -i $(BUILD)/esp-rpi4.img $(RPI_FW)/start4.elf $(RPI_FW)/fixup4.dat ::/
	mcopy -i $(BUILD)/esp-rpi4.img $(RPI_FW)/bcm2711-rpi-4-b.dtb ::/
	printf 'arm_64bit=1\nkernel=kernel8.img\ndisable_commandline_tags=1\nenable_uart=1\n' > $(BUILD)/config-rpi4.txt
	mcopy -i $(BUILD)/esp-rpi4.img $(BUILD)/config-rpi4.txt ::/config.txt
	mcopy -i $(BUILD)/esp-rpi4.img $(KERNEL8) ::/kernel8.img
	rm -f $(BUILD)/yvakos-rpi4.img
	dd if=/dev/zero of=$(BUILD)/yvakos-rpi4.img bs=1M count=129 status=none
	printf 'label: dos\nunit: sectors\nstart=2048, size=262144, type=0c, bootable\n' | sfdisk $(BUILD)/yvakos-rpi4.img >/dev/null
	dd if=$(BUILD)/esp-rpi4.img of=$(BUILD)/yvakos-rpi4.img bs=512 seek=2048 conv=notrunc status=none
	@echo "Готов образ SD: $(BUILD)/yvakos-rpi4.img"
	@echo "Прошить:  sudo dd if=$(BUILD)/yvakos-rpi4.img of=/dev/sdX bs=4M oflag=sync status=progress"

clean:
	rm -rf $(BUILD)
