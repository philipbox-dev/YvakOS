# ЫвакОС - система сборки. © Ывак Inc.

SHELL := /bin/bash
.DEFAULT_GOAL := all

ARCH ?= x86_64

ifeq ($(ARCH),aarch64)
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

LITE ?= 0
ifeq ($(LITE),1)
  BUILD  := build-lite
  ISO    := $(BUILD)/yvakos-lite.iso
  EXTRACXX += -DYVAK_LITE -Os -ffunction-sections -fdata-sections
  LDEXTRA  := --gc-sections
else
  BUILD  := build
  ISO    := $(BUILD)/yvakos.iso
endif

# Профиль сборки (kernel/src/profile.cpp): одно ядро, разные образы.
#   make PROFILE=text iso | usb      full text legkaya yvak95 mostech kruzhok radio razum tablo aurora zen
# Ядро у всех одно, профиль уходит ему строкой загрузчика. Отличаются limine.conf,
# ISO и образ флешки, поэтому у каждого профиля свои имена файлов.
PROFILE ?= full
PROFILES := full text legkaya yvak95 mostech kruzhok radio razum tablo aurora zen
ifeq ($(filter $(PROFILE),$(PROFILES)),)
  $(error Нет такого профиля: $(PROFILE). Есть: $(PROFILES))
endif
PSUF := $(if $(filter full,$(PROFILE)),,-$(PROFILE))
ifneq ($(PSUF),)
  ISO := $(BUILD)/yvakos$(PSUF).iso
endif

ifeq ($(ARCH),x86_64)
  KERNEL := $(BUILD)/ydro.elf
else
  KERNEL := $(BUILD)/ydro-$(ARCH).elf
endif

OBJDIR := $(BUILD)/obj/$(ARCH)

OPT ?= -O2
ifeq ($(LITE),1)
  OPT :=
endif

CXXFLAGS := $(TARGETFLAGS) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-stack-protector -fno-builtin $(OPT) $(EXTRACXX) \
            -fno-pic -fno-pie $(ARCHCXXFLAGS) \
            -Wall -Wextra -Ikernel/src -Ikernel/third_party/bearssl/inc -Ikernel/third_party/bearssl_compat -DYVAK_KERNEL

ASFLAGS := $(TARGETFLAGS) -ffreestanding $(ARCHASFLAGS) $(if $(filter 1,$(LITE)),-DYVAK_LITE,)

LDFLAGS := -nostdlib -static -z max-page-size=0x1000 $(LDEMU) -T $(LINKERLD) $(LDEXTRA)

ifeq ($(ARCH),aarch64)
  SRCS_CPP := kernel/src/boot_rpi4.cpp kernel/src/framebuffer.cpp \
              kernel/src/font.cpp kernel/src/console.cpp kernel/src/lib/string.cpp \
              kernel/src/mem/pmm.cpp
  SRCS_ASM := kernel/src/start_rpi4.S kernel/src/font_data.S
else
  SRCS_CPP := $(filter-out kernel/src/boot_aarch64.cpp kernel/src/boot_rpi4.cpp,\
                $(shell find kernel/src -name '*.cpp'))
  SRCS_ASM := $(filter-out kernel/src/start_rpi4.S,$(shell find kernel/src -name '*.S'))
endif
BEARSSL_DIR  := kernel/third_party/bearssl
BEARSSL_SKIP := hash/ghash_pclmul.c rand/sysrng.c symcipher/aes_x86ni_ctr.c symcipher/aes_x86ni_cbcdec.c \
                symcipher/chacha20_sse2.c symcipher/aes_x86ni_ctrcbc.c symcipher/aes_x86ni_cbcenc.c symcipher/aes_x86ni.c
ifeq ($(ARCH),aarch64)
  BEARSSL_SRCS :=
else
  BEARSSL_SRCS := $(filter-out $(addprefix $(BEARSSL_DIR)/src/,$(BEARSSL_SKIP)), \
                    $(wildcard $(BEARSSL_DIR)/src/*/*.c) $(BEARSSL_DIR)/src/settings.c) \
                  kernel/third_party/cacerts/mozilla_tas.c kernel/third_party/tweetnacl/tweetnacl.c
endif
# Для теста сетевых папок: AES, GCM, CCM и MD5 сверх того, что собрано для подписи.
SMB_SRCS     := hash/md5 hash/sha2big hash/ghash_ctmul64 aead/gcm aead/ccm symcipher/aes_ct64 symcipher/aes_ct64_enc symcipher/aes_ct64_ctr symcipher/aes_ct64_ctrcbc
SMB_TEST_OBJ := $(patsubst %,build/tests/smb/%.o,$(notdir $(SMB_SRCS)))
# Для теста SSH: протокол целиком, BearSSL без кода под отдельные процессоры, TweetNaCl.
SSH_TEST_OBJ := $(patsubst kernel/src/net/ssh/%.cpp,build/tests/ssh/%.o,$(wildcard kernel/src/net/ssh/*.cpp)) build/tests/ssh/test_ssh.o \
                build/tests/ssh/tweetnacl.o $(patsubst $(BEARSSL_DIR)/src/%.c,build/tests/ssh/bear/%.o,$(filter-out $(BEARSSL_DIR)/src/ssl/% $(BEARSSL_DIR)/src/x509/% $(addprefix $(BEARSSL_DIR)/src/,$(BEARSSL_SKIP)),$(wildcard $(BEARSSL_DIR)/src/*/*.c) $(BEARSSL_DIR)/src/settings.c))
SSH_TEST_CXX := g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc
BT_TEST_OBJ  := $(filter build/tests/ssh/bear/%,$(SSH_TEST_OBJ))
# Для теста подписи обновления на хосте.
SIGN_SRCS    := ec/ecdsa_i31_vrfy_asn1.c ec/ecdsa_i31_vrfy_raw.c ec/ecdsa_i31_bits.c ec/ecdsa_atr.c ec/ec_p256_m31.c \
                ec/ec_secp256r1.c ec/ec_secp384r1.c \
                ec/ec_secp521r1.c mac/hmac.c hash/sha1.c symcipher/chacha20_ct.c symcipher/poly1305_ctmul.c hash/sha2small.c hash/mgf1.c $(patsubst $(BEARSSL_DIR)/src/%,%,$(wildcard $(BEARSSL_DIR)/src/int/i31_*.c $(BEARSSL_DIR)/src/codec/*.c)) int/i32_div32.c
print-sign-srcs:
	@echo $(SIGN_SRCS)
BEARSSL_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(BEARSSL_SRCS))
CC ?= cc
ifeq ($(CXX),x86_64-elf-g++)
  KCC := x86_64-elf-gcc
else
  KCC := clang
endif
BEARSSL_CFLAGS := $(TARGETFLAGS) -std=c99 -ffreestanding -fno-stack-protector -O2 -fno-pic -fno-pie \
                  $(ARCHCXXFLAGS) -w -Ikernel/third_party/bearssl_compat -I$(BEARSSL_DIR)/inc -I$(BEARSSL_DIR)/src \
                  -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 -DBR_POWER8=0 -DBR_USE_URANDOM=0 \
                  -DBR_USE_WIN32_RAND=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -DBR_LE_UNALIGNED=1 -DBR_64=1

# uACPI: интерпретатор AML (батарея, крышка, события EC). Свой libc он несёт сам.
UACPI_DIR := kernel/third_party/uacpi
ifeq ($(ARCH),aarch64)
  UACPI_SRCS :=
else
  UACPI_SRCS := $(wildcard $(UACPI_DIR)/source/*.c)
endif
UACPI_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(UACPI_SRCS))
UACPI_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -fno-stack-protector -O2 -fno-pic -fno-pie \
                -mno-red-zone -mcmodel=kernel -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only -w \
                -I$(UACPI_DIR)/include -DUACPI_USE_BUILTIN_STRING -DUACPI_SIZED_FREES

# Atheros AR9300 и новее: аппаратный слой ath9k_hw из Linux (лицензия ISC).
ATH_DIR := kernel/third_party/ath9k
ifeq ($(ARCH),aarch64)
  ATH_SRCS :=
else
  ATH_SRCS := $(wildcard $(ATH_DIR)/*.c) $(wildcard $(ATH_DIR)/ath9k/*.c) $(ATH_DIR)_compat/yvak_ath_chip.c
endif
ATH_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(ATH_SRCS))
ATH_INC := -I$(ATH_DIR)_compat -I$(ATH_DIR) -I$(ATH_DIR)/ath9k
ATH_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -nostdlibinc -fno-stack-protector -O2 -fno-pic -fno-pie \
              -mno-red-zone -mcmodel=kernel -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only -w \
              -Ikernel/third_party/libc/include $(ATH_INC)

# Тест Wi-Fi на хосте: те же файлы, но регистры отдаёт поддельный чип.
WIFI_T   := $(BUILD)/tests/wifi
WIFI_BR  := aead/ccm codec/ccopy codec/dec32be codec/dec32le codec/enc32be codec/enc32le hash/sha1 mac/hmac \
            symcipher/aes_ct symcipher/aes_ct_enc symcipher/aes_ct_dec symcipher/aes_ct_cbcenc symcipher/aes_ct_cbcdec symcipher/aes_ct_ctrcbc
WIFI_OBJ := $(patsubst kernel/%.c,$(WIFI_T)/%.o,$(ATH_SRCS)) $(patsubst %,$(WIFI_T)/br/%.o,$(WIFI_BR)) \
            $(WIFI_T)/station.o $(WIFI_T)/wpa.o $(WIFI_T)/ccmp.o $(WIFI_T)/test_wifi.o
WIFI_SAN := -g -O1 -fsanitize=address,undefined
$(WIFI_T)/third_party/%.o: kernel/third_party/%.c
	@mkdir -p $(dir $@)
	clang $(WIFI_SAN) -fno-sanitize=shift -std=gnu11 -w -DYVAK_ATH_SIM $(ATH_INC) -MMD -MP -c $< -o $@
$(WIFI_T)/br/%.o: $(BEARSSL_DIR)/src/%.c
	@mkdir -p $(dir $@)
	clang -O2 -w -I$(BEARSSL_DIR)/inc -I$(BEARSSL_DIR)/src -c $< -o $@
$(WIFI_T)/%.o: kernel/src/net/%.cpp
	@mkdir -p $(dir $@)
	clang++ $(WIFI_SAN) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-const-variable -ffreestanding -nostdlibinc \
	    -Ikernel/third_party/bearssl_compat -Ikernel/src -I$(BEARSSL_DIR)/inc -MMD -MP -c $< -o $@
$(WIFI_T)/test_wifi.o: tests/test_wifi.cpp
	@mkdir -p $(dir $@)
	clang++ $(WIFI_SAN) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Ikernel/src -I$(BEARSSL_DIR)/inc -MMD -MP -c $< -o $@
$(WIFI_T)/test_rtl8192eu.o: tests/test_rtl8192eu.cpp
	@mkdir -p $(dir $@)
	clang++ $(WIFI_SAN) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Ikernel/src -I$(BEARSSL_DIR)/inc -MMD -MP -c $< -o $@
$(WIFI_T)/%.S.o: kernel/src/net/%.S
	@mkdir -p $(dir $@)
	clang -c $< -o $@
RTL8192_OBJ := $(patsubst %,$(WIFI_T)/br/%.o,$(WIFI_BR)) $(addprefix $(WIFI_T)/,station.o wpa.o ccmp.o rtl8192eu.o rtl8192eufw.S.o test_rtl8192eu.o)
$(BUILD)/tests/test_rtl8192eu: $(RTL8192_OBJ)
	clang++ $(WIFI_SAN) $^ -o $@
-include $(RTL8192_OBJ:.o=.d)
$(WIFI_T)/test_iwn.o: tests/test_iwn.cpp
	@mkdir -p $(dir $@)
	clang++ $(WIFI_SAN) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Ikernel/src -I$(BEARSSL_DIR)/inc -MMD -MP -c $< -o $@
IWN_OBJ := $(patsubst %,$(WIFI_T)/br/%.o,$(WIFI_BR)) $(addprefix $(WIFI_T)/,station.o wpa.o ccmp.o iwn_chip.o iwnfw.S.o test_iwn.o)
$(BUILD)/tests/test_iwn: $(IWN_OBJ)
	clang++ $(WIFI_SAN) $^ -o $@
-include $(IWN_OBJ:.o=.d)
$(WIFI_T)/test_iwx.o: tests/test_iwx.cpp
	@mkdir -p $(dir $@)
	clang++ $(WIFI_SAN) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Ikernel/src -I$(BEARSSL_DIR)/inc -MMD -MP -c $< -o $@
IWX_OBJ := $(patsubst %,$(WIFI_T)/br/%.o,$(WIFI_BR)) $(addprefix $(WIFI_T)/,station.o wpa.o ccmp.o iwx_chip.o iwxfw.S.o test_iwx.o)
$(BUILD)/tests/test_iwx: $(IWX_OBJ)
	clang++ $(WIFI_SAN) $^ -o $@
-include $(IWX_OBJ:.o=.d)
$(BUILD)/tests/test_wifi: $(WIFI_OBJ)
	clang++ $(WIFI_SAN) $^ -o $@
-include $(WIFI_OBJ:.o=.d)

QJS_DIR := kernel/third_party/quickjs
ifeq ($(ARCH),aarch64)
  QJS_SRCS :=
else
  QJS_SRCS := $(QJS_DIR)/quickjs.c $(QJS_DIR)/libregexp.c $(QJS_DIR)/libunicode.c $(QJS_DIR)/dtoa.c \
              $(wildcard kernel/third_party/musl_math/*.c)
endif
QJS_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(QJS_SRCS))
QJS_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -nostdlibinc -fno-stack-protector -O2 -fno-pic -fno-pie \
              -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse -fno-math-errno -w -D__wasi__ \
              -Ikernel/third_party/libc/include -Ikernel/third_party/musl_math

MPY_DIR := kernel/third_party/micropython
ifeq ($(ARCH),aarch64)
  MPY_SRCS :=
else
  MPY_SRCS := $(wildcard $(MPY_DIR)/py/*.c) $(wildcard $(MPY_DIR)/extmod/*.c) $(wildcard $(MPY_DIR)/port/*.c) \
              $(MPY_DIR)/shared/runtime/gchelper_generic.c $(MPY_DIR)/shared/timeutils/timeutils.c
endif
MPY_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(MPY_SRCS))
MPY_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -nostdlibinc -fno-stack-protector -O2 -fno-pic -fno-pie \
              -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse -fno-math-errno -w -DNDEBUG -DYVAK_KERNEL_MPY \
              -Ikernel/third_party/libc/include -Ikernel/third_party/musl_math -I$(MPY_DIR)

PLM_DIR := kernel/third_party/pl_mpeg
ifeq ($(ARCH),aarch64)
  PLM_SRCS :=
else
  PLM_SRCS := $(PLM_DIR)/plmpeg.c kernel/third_party/minimp4/minimp4.c kernel/third_party/simplewebp/simplewebp.c
endif
PLM_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(PLM_SRCS))
PLM_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -nostdlibinc -fno-stack-protector -O2 -fno-pic -fno-pie \
              -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse -fno-math-errno -w \
              -Ikernel/third_party/libc/include -Ikernel/third_party/musl_math

# Чужие архивы: RAR из libarchive, 7z из LZMA SDK.
ARC_SRCS := $(wildcard kernel/third_party/libarchive/*.c) $(wildcard kernel/third_party/libarchive_compat/*.c) \
            $(wildcard kernel/third_party/lzma/*.c)
QR_SRC := kernel/third_party/qrcodegen/qrcodegen.c
ARC_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(ARC_SRCS) $(QR_SRC))
ARC_DEFS := -DZ7_PPMD_SUPPORT -DZ7_EXTRACT_ONLY -Ikernel/third_party/libarchive_compat -Ikernel/third_party/libarchive -Ikernel/third_party/lzma

H264_DIR := kernel/third_party/openh264
H264_INC := -Ikernel/third_party/openh264_compat -I$(H264_DIR)/codec/api/wels \
            -I$(H264_DIR)/codec/common/inc -I$(H264_DIR)/codec/decoder/core/inc \
            -I$(H264_DIR)/codec/decoder/plus/inc
H264_ENC_INC := -I$(H264_DIR)/codec/encoder/core/inc -I$(H264_DIR)/codec/encoder/plus/inc \
            -I$(H264_DIR)/codec/processing/interface -I$(H264_DIR)/codec/processing/src/common
ifeq ($(ARCH),aarch64)
  H264_SRCS :=
else
  H264_SRCS := $(filter-out $(H264_DIR)/codec/common/src/WelsThreadLib.cpp $(H264_DIR)/codec/common/src/crt_util_safe_x.cpp,\
                 $(wildcard $(H264_DIR)/codec/common/src/*.cpp)) \
               $(wildcard $(H264_DIR)/codec/decoder/core/src/*.cpp) \
               $(wildcard $(H264_DIR)/codec/decoder/plus/src/*.cpp) \
               $(wildcard $(H264_DIR)/codec/encoder/core/src/*.cpp) \
               $(wildcard $(H264_DIR)/codec/encoder/plus/src/*.cpp) \
               $(wildcard $(H264_DIR)/codec/processing/src/*/*.cpp) \
               kernel/third_party/openh264_compat/yvak_wels.cpp
endif
H264_ENC_OBJS := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(filter $(H264_DIR)/codec/encoder/% $(H264_DIR)/codec/processing/%,$(H264_SRCS)))
H264_OBJS := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(H264_SRCS))
ifeq ($(ARCH),aarch64)
  H264_ASM_SRCS :=
else
  H264_ASM_SRCS := $(filter-out %/asm_inc.asm,$(wildcard $(H264_DIR)/codec/common/x86/*.asm) \
                     $(wildcard $(H264_DIR)/codec/decoder/core/x86/*.asm) \
                     $(wildcard $(H264_DIR)/codec/encoder/core/x86/*.asm) \
                     $(wildcard $(H264_DIR)/codec/processing/src/x86/*.asm))
endif
H264_ASM_OBJS := $(patsubst kernel/%.asm,$(OBJDIR)/%.asm.o,$(H264_ASM_SRCS))
# Без AVX2: ядро хранит только состояние SSE (fxsave), регистров ymm в нём нет.
H264_ASMFLAGS := -f elf64 -DUNIX64 -I$(H264_DIR)/codec/common/x86/
H264_CXXFLAGS := $(TARGETFLAGS) -std=c++11 -ffreestanding -fno-exceptions -fno-rtti \
                 -fno-threadsafe-statics -fno-stack-protector -O2 -fno-pic -fno-pie \
                 -m64 -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse -fno-math-errno -w \
                 -nostdlibinc -DX86_ASM -Ikernel/third_party/libc/include $(H264_INC)

FDK_DIR := kernel/third_party/fdk_aac
FDK_LIBS := libAACdec libFDK libMpegTPDec libSBRdec libPCMutils libSYS libArithCoding libDRCdec libSACdec
FDK_INC := $(foreach l,$(FDK_LIBS),-I$(FDK_DIR)/$(l)/include -I$(FDK_DIR)/$(l)/src)
ifeq ($(ARCH),aarch64)
  FDK_SRCS :=
else
  FDK_SRCS := $(foreach l,$(FDK_LIBS),$(wildcard $(FDK_DIR)/$(l)/src/*.cpp))
endif
FDK_OBJS := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(FDK_SRCS))
FDK_CXXFLAGS := $(TARGETFLAGS) -std=c++11 -ffreestanding -fno-exceptions -fno-rtti \
                -fno-threadsafe-statics -fno-stack-protector -O2 -fno-pic -fno-pie \
                -m64 -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse -fno-math-errno -w \
                -nostdlibinc -Ikernel/third_party/libc/include $(FDK_INC)

OPUS_DIR := kernel/third_party/opus
OPUS_INC := -I$(OPUS_DIR)/include -I$(OPUS_DIR)/celt -I$(OPUS_DIR)/silk -I$(OPUS_DIR)/silk/fixed -I$(OPUS_DIR)/src
ifeq ($(ARCH),aarch64)
  OPUS_SRCS :=
else
  OPUS_SRCS := $(wildcard $(OPUS_DIR)/celt/*.c) $(wildcard $(OPUS_DIR)/silk/*.c) \
               $(wildcard $(OPUS_DIR)/silk/fixed/*.c) \
               $(OPUS_DIR)/src/opus.c $(OPUS_DIR)/src/opus_decoder.c $(OPUS_DIR)/src/opus_encoder.c \
               $(OPUS_DIR)/src/repacketizer.c $(OPUS_DIR)/src/extensions.c
endif
OPUS_OBJS := $(patsubst kernel/%.c,$(OBJDIR)/%.c.o,$(OPUS_SRCS))
# Целочисленный Opus, временные массивы в своём буфере: стек потока всего 32 КБ.
OPUS_CFLAGS := $(TARGETFLAGS) -std=gnu11 -ffreestanding -nostdlibinc -fno-stack-protector -O2 \
               -fno-pic -fno-pie -mno-red-zone -mcmodel=kernel -msse -msse2 -mfpmath=sse \
               -fno-math-errno -w -DOPUS_BUILD -DFIXED_POINT=1 -DDISABLE_FLOAT_API \
               -DNONTHREADSAFE_PSEUDOSTACK -DGLOBAL_STACK_SIZE=200000 \
               -Ikernel/third_party/libc/include $(OPUS_INC)

OBJS     := $(BEARSSL_OBJS) $(UACPI_OBJS) $(ATH_OBJS) $(QJS_OBJS) $(MPY_OBJS) $(PLM_OBJS) $(OPUS_OBJS) $(H264_OBJS) $(H264_ASM_OBJS) $(FDK_OBJS) $(ARC_OBJS) $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(SRCS_CPP)) \
            $(patsubst kernel/%.S,$(OBJDIR)/%.S.o,$(SRCS_ASM))

AI_SRCS := kernel/src/audio/edition.cpp $(wildcard kernel/src/ai/*.cpp) $(wildcard kernel/src/js/*.cpp) $(wildcard kernel/src/web/*.cpp) $(wildcard kernel/src/ui/*.cpp) $(wildcard kernel/src/desk/*.cpp) $(wildcard kernel/src/media/*.cpp) $(wildcard kernel/src/doc/*.cpp)
AI_OBJS := $(patsubst kernel/%.cpp,$(OBJDIR)/%.cpp.o,$(AI_SRCS))
AI_CXXFLAGS := $(filter-out -mno-sse -mno-sse2 -mno-mmx -mgeneral-regs-only,$(CXXFLAGS)) \
               -msse -msse2 -mfpmath=sse -fno-math-errno

USER_PROGS := hello catch paint tetris snake 2048 mines arkanoid pong life mandel matrix calc sekundomer \
              labirint shesterni trassa ceh
USER_BINS  := $(patsubst %,$(BUILD)/userland/%.bin,$(USER_PROGS))
UCFLAGS    := --target=x86_64-elf -ffreestanding -fPIC -fno-stack-protector \
              -mno-sse -mno-mmx -mno-red-zone -mgeneral-regs-only -O2 -Wall -Iuserland
# Программам с числами с плавающей точкой (Мандельброт): SSE2 и double. Ядро сохраняет
# FPU потока при переключении и на входе в свои вызовы (syscall.cpp), так что можно.
USER_FP_PROGS := mandel calc ceh trassa labirint shesterni
UCFLAGS_FP := --target=x86_64-elf -ffreestanding -fPIC -fno-stack-protector \
              -msse2 -mfpmath=sse -fno-math-errno -fno-jump-tables -mno-red-zone -O2 -Wall -Iuserland

ifeq ($(LITE),1)
ALL_IMGS :=
else
# Файлы с пробелами в имени make разбил бы на слова, а там лежат старые архивные.
ALL_IMGS := $(shell find images -maxdepth 1 -type f ! -name '* *' \( -name '*.png' -o -name '*.jpg' -o -name '*.jpeg' \) | sort)
endif
ifeq ($(LITE),1)
WALL_SRC :=
else
WALL_SRC := $(firstword $(wildcard images/wall.png images/wall.jpg images/wall.jpeg))
endif
WALL_BIN := $(if $(WALL_SRC),$(BUILD)/img/wall.ykt,)
IMG_SRCS := $(filter-out images/wall.png images/wall.jpg images/wall.jpeg,$(ALL_IMGS))

ifeq ($(LITE),1)
WALLPAPER_SRCS :=
else
WALLPAPER_SRCS := $(wildcard wallpapers/*.png) $(wildcard wallpapers/*.jpg) $(wildcard wallpapers/*.jpeg)
endif
# Папка в wallpapers/ - одна картинка в нескольких размерах (tools/mkwall.py).
# Такие едут как есть, сжатыми: версию под экран система выбирает сама.
ifeq ($(LITE),1)
WALLSET_SRCS :=
else
WALLSET_SRCS := $(wildcard wallpapers/*/*.jpg)
endif
wallset_bin = $(BUILD)/img/oboi-$(notdir $(patsubst %/,%,$(dir $(1))))@$(notdir $(1))
WALLSET_BINS := $(foreach f,$(WALLSET_SRCS),$(call wallset_bin,$(f)))
WALLPAPER_BINS := $(patsubst wallpapers/%.png,$(BUILD)/img/oboi-%.ykt,$(filter %.png,$(WALLPAPER_SRCS))) \
                  $(patsubst wallpapers/%.jpg,$(BUILD)/img/oboi-%.ykt,$(filter %.jpg,$(WALLPAPER_SRCS))) \
                  $(patsubst wallpapers/%.jpeg,$(BUILD)/img/oboi-%.ykt,$(filter %.jpeg,$(WALLPAPER_SRCS)))

ifeq ($(LITE),1)
AVATAR_SRCS :=
else
AVATAR_SRCS := $(wildcard avatars/*.png) $(wildcard avatars/*.jpg) $(wildcard avatars/*.jpeg)
endif
AVATAR_BINS := $(patsubst avatars/%.png,$(BUILD)/img/avatar-%.ykt,$(filter %.png,$(AVATAR_SRCS))) \
               $(patsubst avatars/%.jpg,$(BUILD)/img/avatar-%.ykt,$(filter %.jpg,$(AVATAR_SRCS))) \
               $(patsubst avatars/%.jpeg,$(BUILD)/img/avatar-%.ykt,$(filter %.jpeg,$(AVATAR_SRCS)))

ifeq ($(LITE),1)
SOUND_SRCS :=
else
SOUND_SRCS := $(wildcard sounds/*.wav)
endif
SOUND_BINS := $(patsubst sounds/%.wav,$(BUILD)/snd/zvuk-%.ykw,$(SOUND_SRCS))
# Тема звуков FreeDesktop едет в пакете документации: модулей у Limine всего 64.
FD_SOUND_SRCS := $(wildcard sounds/freedesktop/*.wav)
FD_SOUND_BINS := $(patsubst sounds/freedesktop/%.wav,$(BUILD)/snd/fd/%.ykw,$(FD_SOUND_SRCS))
# Тема "Ывак Legacy" (tools/mksounds.py) и гимн тоже едут в пакете документации.
LEGACY_SOUND_SRCS := $(wildcard sounds/legacy/*.wav)
LEGACY_SOUND_BINS := $(patsubst sounds/legacy/%.wav,$(BUILD)/snd/legacy/%.ykw,$(LEGACY_SOUND_SRCS))
ANTHEM := sounds/anthem/гимн.opus
OBED := kernel/assets/obed.png
PASHALKI := $(wildcard kernel/assets/pashalki/*.png)

# Пакет с документацией, примерами и готовыми приложениями. Едет модулем
# Limine и распаковывается в /usr/share при загрузке.
ifeq ($(LITE),1)
DOCPAK :=
else
DOCPAK := $(BUILD)/doc/docs.ypak
endif
DOCPAK_SRCS := $(wildcard docs/web/*) $(wildcard examples/ys/*) $(wildcard examples/cc/*) \
               $(shell find examples/apps -type f 2>/dev/null)

$(DOCPAK): tools/mkypak.py tools/mkpdf.sh $(DOCPAK_SRCS) $(FD_SOUND_BINS) $(LEGACY_SOUND_BINS) $(ANTHEM) $(OBED) $(PASHALKI)
	@mkdir -p $(@D)
	@rm -rf $(BUILD)/docpak
	@mkdir -p $(BUILD)/docpak/doc/yvakos/html $(BUILD)/docpak/doc/yvakos/examples $(BUILD)/docpak/yvakos/apps
	@cp docs/web/* $(BUILD)/docpak/doc/yvakos/html/
	@cp examples/ys/* examples/cc/* $(BUILD)/docpak/doc/yvakos/examples/
	@cp -r examples/apps/* $(BUILD)/docpak/yvakos/apps/
	@mkdir -p $(BUILD)/docpak/sounds/freedesktop
	@cp $(FD_SOUND_BINS) sounds/freedesktop/CREDITS.txt $(BUILD)/docpak/sounds/freedesktop/
	@mkdir -p $(BUILD)/docpak/sounds/yvak-legacy
	@cp $(LEGACY_SOUND_BINS) $(BUILD)/docpak/sounds/yvak-legacy/
	@cp $(ANTHEM) "$(BUILD)/docpak/sounds/Гимн ЫвакОС.opus"
	@cp $(OBED) $(BUILD)/docpak/yvakos/.obed.png
	@mkdir -p $(BUILD)/docpak/yvakos/.pashalki && cp $(PASHALKI) $(BUILD)/docpak/yvakos/.pashalki/
	@./tools/mkpdf.sh docs/web "$(BUILD)/docpak/doc/yvakos/Руководство ЫвакОС.pdf"
	@python3 tools/mkypak.py $(BUILD)/docpak $@

IMG_BINS := $(patsubst images/%.png,$(BUILD)/img/%.ykt,$(filter %.png,$(IMG_SRCS))) \
            $(patsubst images/%.jpg,$(BUILD)/img/%.ykt,$(filter %.jpg,$(IMG_SRCS))) \
            $(patsubst images/%.jpeg,$(BUILD)/img/%.ykt,$(filter %.jpeg,$(IMG_SRCS))) \
            $(WALL_BIN) $(WALLPAPER_BINS) $(WALLSET_BINS) $(AVATAR_BINS) $(SOUND_BINS) $(DOCPAK)

# Полная сборка везёт все обои, остальные - свои: картинки и делали образ одинаково большим.
WALLS_text    :=
WALLS_legkaya :=
WALLS_aurora  := Aurora Зима Запад Берёзы Брусок
WALLS_zen     := Zen Галька Роса Берёзы Зима
WALLS_yvak95  := Машзал Пульт Цех
WALLS_mostech := Москва Мостех Кружок Берёзы
WALLS_kruzhok := Кружок Берёзы Кольцо
WALLS_radio   := Радиола Перекур Запад
WALLS_razum   := Машзал
WALLS_tablo   := Кольцо Пульт Цех
WALLS_BASE    := $(BUILD)/img/oboi-Шестерёнки@720.jpg $(BUILD)/img/oboi-Шестерёнки@1080.jpg
ifneq ($(PROFILE),full)
IMG_BINS := $(filter-out $(BUILD)/img/oboi-%,$(IMG_BINS)) \
            $(filter $(foreach w,$(WALLS_$(PROFILE)),$(BUILD)/img/oboi-$(w)@%) $(WALLS_BASE),$(IMG_BINS))
endif

# Модель (~900 МБ) едет только в сборке Разум: остальным она не нужна, а образ
# вырос бы в разы. В полную сборку - по желанию: make WITH_MODEL=1 iso.
ifeq ($(LITE),1)
MODEL_SRC :=
else ifeq ($(PROFILE),razum)
MODEL_SRC := $(wildcard models/model.ykm)
else ifeq ($(WITH_MODEL),1)
MODEL_SRC := $(wildcard models/model.ykm)
else
MODEL_SRC :=
endif

MODMAP := $(BUILD)/modmap$(PSUF)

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

LIMINECONF := $(BUILD)/limine$(PSUF).conf
# Для флешки обои не едут модулями: прошивка читала бы 60 МБ при каждом старте.
# Они лежат на разделе EFI, ядро берёт нужную по оглавлению oboi.idx, когда она
# понадобится. Модулями остаются только фирменные Шестерёнки: без них стол пустой,
# если раздел EFI не прочитался. ISO (CD) не трогаем: там ядру EFI не прочитать.
LIMINECONF_USB := $(BUILD)/limine$(PSUF)-usb.conf
WALLIDX := $(BUILD)/oboi$(PSUF).idx
WALL_KEEP := oboi-Шестерёнки@720.jpg oboi-Шестерёнки@1080.jpg

OVMF := $(firstword $(wildcard \
          /usr/share/ovmf/x64/OVMF.4m.fd \
          /usr/share/edk2/x64/OVMF.4m.fd \
          /usr/share/edk2-ovmf/x64/OVMF.4m.fd \
          /usr/share/OVMF/OVMF.4m.fd \
          /usr/share/OVMF/OVMF_CODE.fd))

QEMU      := qemu-system-x86_64
QEMU_MEM  := 6G
# У каждой сборки свой диск данных в QEMU: иначе настройки одной (Пуск "Спросить" от
# Разума, метка profile.applied) переживали запуск другой.
DISK      := build/yvak$(PSUF).img
AUDIO     := -audiodev pipewire,id=snd0
SOUNDCARD := -device intel-hda -device hda-output,audiodev=snd0
USB       := -device qemu-xhci,id=xhci -device usb-kbd -device usb-mouse

KVM ?= $(if $(wildcard /dev/kvm),1,0)
ifeq ($(KVM),1)
  ACCEL := -accel kvm -cpu host
else
  ACCEL :=
endif

QEMUFLAGS := -machine q35,pcspk-audiodev=snd0 $(ACCEL) $(AUDIO) $(SOUNDCARD) -m $(QEMU_MEM) -smp 4 -serial stdio -no-reboot

.PHONY: all iso run run-sdl run-usb usb vm run-usbimg run-usbdisk run-disk run-bios kernel8 run-rpi4 sdimg-rpi4 clean toolinfo

all: $(KERNEL)

toolinfo:
	@echo "CXX = $(CXX)   LD = $(LD)   OVMF = $(OVMF)"

$(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(BEARSSL_CFLAGS) -MMD -MP -c $< -o $@

build/tests/ssh/bear/%.o: $(BEARSSL_DIR)/src/%.c
	@mkdir -p $(@D)
	@$(CC) -O2 -w -I$(BEARSSL_DIR)/inc -I$(BEARSSL_DIR)/src -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 -c $< -o $@
build/tests/ssh/tweetnacl.o: kernel/third_party/tweetnacl/tweetnacl.c
	@mkdir -p $(@D)
	@$(CC) -O2 -w -c $< -o $@
build/tests/ssh/%.o: kernel/src/net/ssh/%.cpp $(wildcard kernel/src/net/ssh/*.hpp)
	@mkdir -p $(@D)
	$(SSH_TEST_CXX) -c $< -o $@
build/tests/ssh/test_ssh.o: tests/test_ssh.cpp $(wildcard kernel/src/net/ssh/*.hpp)
	@mkdir -p $(@D)
	$(SSH_TEST_CXX) -c $< -o $@
$(BUILD)/tests/test_ssh: $(SSH_TEST_OBJ)
	@$(SSH_TEST_CXX) -o $@ $^
$(BUILD)/tests/test_bt: tests/test_bt.cpp $(filter-out %/service.cpp %/sound.cpp %/pan.cpp,$(wildcard kernel/src/net/bt/*.cpp)) $(wildcard kernel/src/net/bt/*.hpp) kernel/src/net/bt/btfw.S $(BT_TEST_OBJ)
	@$(SSH_TEST_CXX) -o $@ $(filter %.cpp %.o %.S,$^)

$(OBJDIR)/%.S.o: kernel/%.S
	@mkdir -p $(@D)
	$(CXX) $(ASFLAGS) -c $< -o $@

$(ATH_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(dir $@)
	$(KCC) $(ATH_CFLAGS) -MMD -MP -c $< -o $@

$(UACPI_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(UACPI_CFLAGS) -MMD -MP -c $< -o $@

$(OBJDIR)/src/acpi/%.cpp.o: CXXFLAGS += -I$(UACPI_DIR)/include -DUACPI_USE_BUILTIN_STRING -DUACPI_SIZED_FREES

$(QJS_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(QJS_CFLAGS) -MMD -MP -c $< -o $@

$(OPUS_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(OPUS_CFLAGS) -MMD -MP -c $< -o $@

$(MPY_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(MPY_CFLAGS) $(if $(findstring gchelper,$<),-fomit-frame-pointer) -MMD -MP -c $< -o $@

$(PLM_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(PLM_CFLAGS) -MMD -MP -c $< -o $@

$(ARC_OBJS): $(OBJDIR)/%.c.o: kernel/%.c
	@mkdir -p $(@D)
	$(KCC) $(PLM_CFLAGS) $(ARC_DEFS) -MMD -MP -c $< -o $@

$(FDK_OBJS): $(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(FDK_CXXFLAGS) -MMD -MP -c $< -o $@

$(H264_ASM_OBJS): $(OBJDIR)/%.asm.o: kernel/%.asm
	@mkdir -p $(@D)
	nasm $(H264_ASMFLAGS) -o $@ $<

# У кодировщика и декодера есть заголовки с одинаковыми именами: каждому свои пути.
$(H264_ENC_OBJS): H264_CXXFLAGS := $(filter-out -I%,$(H264_CXXFLAGS)) -Ikernel/third_party/libc/include \
            -Ikernel/third_party/openh264_compat -I$(H264_DIR)/codec/api/wels -I$(H264_DIR)/codec/common/inc $(H264_ENC_INC)
$(H264_OBJS): $(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(H264_CXXFLAGS) -MMD -MP -c $< -o $@

$(AI_OBJS): $(OBJDIR)/%.cpp.o: kernel/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(AI_CXXFLAGS) $(if $(findstring /src/js/,$@),-Ikernel/third_party/libc/include -Ikernel/third_party/quickjs -D__wasi__) $(if $(findstring /src/media/mpeg,$@),-Ikernel/third_party/pl_mpeg) $(if $(findstring /src/media/opusenc,$@),-nostdlibinc -Ikernel/third_party/libc/include $(OPUS_INC) -DFIXED_POINT=1) $(if $(findstring /src/media/ogg,$@),-nostdlibinc -Ikernel/third_party/libc/include $(OPUS_INC) -DFIXED_POINT=1) $(if $(findstring /src/media/m4a,$@),-nostdlibinc -Ikernel/third_party/libc/include -Ikernel/third_party/minimp4 $(FDK_INC) $(OPUS_INC) -DFIXED_POINT=1) $(if $(findstring /src/media/mp4,$@),-nostdlibinc -Ikernel/third_party/libc/include -Ikernel/third_party/minimp4 $(H264_INC) $(FDK_INC) $(OPUS_INC) -DFIXED_POINT=1) -MMD -MP -c $< -o $@

# Крупные ресурсы идут в ядро сжатыми: прошивка читает образ с флешки медленно.
PACKDIR := $(BUILD)/gen
$(PACKDIR)/%.z: kernel/assets/% tools/packasset.py
	@mkdir -p $(@D)
	python3 tools/packasset.py $< $@
$(OBJDIR)/src/ui/assets.S.o: $(PACKDIR)/ui.ykf2.z $(PACKDIR)/ui.yki2.z kernel/assets/fonts.ypf
$(OBJDIR)/src/ui/assets.S.o: ASFLAGS += -Ikernel/assets
$(OBJDIR)/src/ui/assets.S.o $(OBJDIR)/src/ui/unifontasset.S.o $(OBJDIR)/src/ui/spellasset.S.o: ASFLAGS += -I$(PACKDIR)
$(OBJDIR)/src/tg/tlasset.S.o: kernel/assets/tl.bin
$(OBJDIR)/src/ui/emojiasset.S.o: kernel/assets/emoji.bin
$(OBJDIR)/src/ui/unifontasset.S.o: $(PACKDIR)/unifont.bin.z
$(OBJDIR)/src/desk/connectapk.S.o: ASFLAGS += -Ikernel/assets
$(OBJDIR)/src/desk/connectapk.S.o: kernel/assets/connect.apk
$(OBJDIR)/src/desk/newyear_assets.S.o: ASFLAGS += -Ikernel/assets
$(OBJDIR)/src/desk/newyear_assets.S.o: kernel/assets/newyear.bin kernel/assets/newyear.mp3
$(OBJDIR)/src/ui/spellasset.S.o: $(PACKDIR)/spell-ru.bin.z $(PACKDIR)/spell-en.bin.z
# Сведения о сборке для "О системе": коммит, дата, компилятор, строки кода.
# Файл переписывается, только когда что-то поменялось.
$(PACKDIR)/buildinfo.hpp: FORCE
	@python3 tools/genbuildinfo.py $@ "$$($(CXX) --version 2>/dev/null | head -1)"
$(OBJDIR)/src/desk/about_info.cpp.o: $(PACKDIR)/buildinfo.hpp
$(OBJDIR)/src/desk/about_info.cpp.o: AI_CXXFLAGS += -I$(PACKDIR)
FORCE:
$(OBJDIR)/src/ui/bootassets.S.o: kernel/assets/browser-logo.png kernel/assets/browser-home.html kernel/assets/home-shop.jpg kernel/assets/home-aurora.jpg kernel/assets/home-zen.jpg kernel/assets/home-plan.jpg kernel/assets/boot-sign.qoi kernel/assets/boot-gear.qoi kernel/assets/boot-text.qoi kernel/assets/boot-os.qoi
$(OBJDIR)/src/net/rtl8192eufw.S.o: kernel/third_party/rtl8192eu/rtl8192eu_nic.bin
$(OBJDIR)/src/net/iwnfw.S.o: kernel/assets/firmware/iwlwifi-5000-5.ucode
$(OBJDIR)/src/net/iwxfw.S.o: kernel/assets/firmware/iwlwifi-so-a0-hr-b0-77.ucode
$(OBJDIR)/src/net/rt3070fw.S.o: kernel/third_party/rt3070/rt2870.bin
$(OBJDIR)/src/net/rtl8125fw.S.o: kernel/third_party/rtl8125/rtl8125b-2.fw
$(OBJDIR)/src/net/rtl8168fw.S.o: kernel/third_party/rtl8168/rtl8168h-2.fw
$(OBJDIR)/src/js/prelude.S.o: kernel/src/js/prelude.js kernel/src/js/webaudio.js kernel/src/js/tinymce.js
$(OBJDIR)/src/lx/vdsoblob.S.o: build/vdso.so

# vDSO для программ Linux: своя маленькая разделяемая библиотека (время без вызова ядра).
build/vdso.so: kernel/src/lx/vdso/vdso.c kernel/src/lx/vdso/vdso.map kernel/src/lx/vdso/vdso.lds
	@mkdir -p $(@D)
	gcc -O2 -fPIC -fno-stack-protector -fno-asynchronous-unwind-tables -nostdlib -shared \
	    -Wl,-soname=linux-vdso.so.1 -Wl,--hash-style=both -Wl,--build-id=none \
	    -Wl,--version-script=kernel/src/lx/vdso/vdso.map -Wl,-T,kernel/src/lx/vdso/vdso.lds \
	    -Wl,-z,max-page-size=4096 -o $@ $<

-include $(OBJS:.o=.d)

$(BUILD)/userland/%.bin: userland/%.c userland/yvakos.h userland/yvlib.h userland/yvgfx.h userland/yvui.h userland/yv3d.h userland/yv3dmesh.h userland/yv3dapp.h userland/user.ld
	@mkdir -p $(@D)
	clang $(if $(filter $*,$(USER_FP_PROGS)),$(UCFLAGS_FP),$(UCFLAGS)) -c $< -o $(BUILD)/userland/$*.o
	@# Программы грузятся не по адресу компоновки и ничего не перемещают: абсолютный
	@# адрес в данных (указатель в константе) указывал бы в пустоту. Ловлю при сборке.
	@if readelf -r $(BUILD)/userland/$*.o | grep -qE 'R_X86_64_(64|32|32S) '; then \
	    echo "userland/$*.c: абсолютный адрес в данных (указатель в инициализаторе), так в кольце 3 нельзя:"; \
	    readelf -r $(BUILD)/userland/$*.o | grep -E 'R_X86_64_(64|32|32S) '; exit 1; fi
	$(LD) -T userland/user.ld $(BUILD)/userland/$*.o -o $(BUILD)/userland/$*.elf
	objcopy -O binary $(BUILD)/userland/$*.elf $@
	@echo "Собрана программа: $@"

$(BUILD)/img/wall.ykt: $(WALL_SRC) tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 900
$(BUILD)/img/avatar-%.ykt: avatars/%.png tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 160
$(BUILD)/img/avatar-%.ykt: avatars/%.jpg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 160
$(BUILD)/img/avatar-%.ykt: avatars/%.jpeg tools/png2ykt.py
	@mkdir -p $(@D)
	python3 tools/png2ykt.py $< $@ 160

$(BUILD)/snd/fd/%.ykw: sounds/freedesktop/%.wav tools/wav2ykw.py
	@mkdir -p $(@D)
	python3 tools/wav2ykw.py $< $@

$(BUILD)/snd/legacy/%.ykw: sounds/legacy/%.wav tools/wav2ykw.py
	@mkdir -p $(@D)
	python3 tools/wav2ykw.py $< $@

$(BUILD)/snd/zvuk-%.ykw: sounds/%.wav tools/wav2ykw.py
	@mkdir -p $(@D)
	python3 tools/wav2ykw.py $< $@

define WALLSET_RULE
$(call wallset_bin,$(1)): $(1)
	@mkdir -p $$(@D)
	@cp $$< $$@
endef
$(foreach f,$(WALLSET_SRCS),$(eval $(call WALLSET_RULE,$(f))))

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

$(LIMINECONF): limine.base.conf Makefile $(USER_BINS) $(MODMAP)
	@mkdir -p $(@D)
	@# Ядро в ISO сжато (Limine разжимает сам, знак $$ перед путём): 21 МБ вместо 34.
	@sed 's|path: boot():/boot/ydro.elf|path: $$boot():/boot/ydro.elf.gz|' limine.base.conf > $@
	@printf '    cmdline: profile=%s\n' "$(PROFILE)" >> $@
	@for p in $(USER_PROGS); do \
	  printf '    module_path: boot():/boot/%s.bin\n    module_string: %s.bin\n' "$$p" "$$p" >> $@; \
	done
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  printf '    module_path: boot():/boot/%s\n    module_string: %s\n' "$$alias" "$$orig" >> $@; \
	done < $(MODMAP)
	@echo "Сгенерирован $@ (программ: $(words $(USER_PROGS)), ресурсов: $(words $(IMG_BINS)))"

$(WALLIDX): $(LIMINECONF_USB)
$(LIMINECONF_USB): limine.base.conf Makefile $(USER_BINS) $(MODMAP)
	@mkdir -p $(@D)
	@cp limine.base.conf $(LIMINECONF_USB)
	@: > $(WALLIDX)
	@printf '    cmdline: profile=%s\n' "$(PROFILE)" >> $(LIMINECONF_USB)
	@for p in $(USER_PROGS); do \
	  printf '    module_path: boot():/boot/%s.bin\n    module_string: %s.bin\n' "$$p" "$$p" >> $(LIMINECONF_USB); \
	done
	@keep=" $(WALL_KEEP) "; while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  case "$$orig" in oboi-*) case "$$keep" in *" $$orig "*) ;; *) \
	    printf '%s\t%s\n' "$$alias" "$${orig#oboi-}" >> $(WALLIDX); continue;; esac;; esac; \
	  printf '    module_path: boot():/boot/%s\n    module_string: %s\n' "$$alias" "$$orig" >> $(LIMINECONF_USB); \
	done < $(MODMAP)
	@echo "Сгенерирован $(LIMINECONF_USB), обоев с EFI по требованию: $$(wc -l < $(WALLIDX))"

COMMA := ,
.PHONY: test
TG_BEARSSL := $(addprefix $(BEARSSL_DIR)/src/,hash/sha1.c hash/sha2small.c hash/sha2big.c mac/hmac.c \
    symcipher/aes_ct64.c symcipher/aes_ct64_enc.c symcipher/aes_ct64_dec.c symcipher/aes_ct64_cbcenc.c \
    symcipher/aes_ct64_cbcdec.c symcipher/aes_ct.c symcipher/aes_common.c rsa/rsa_i31_pub.c codec/ccopy.c \
    codec/dec32be.c codec/enc32be.c codec/dec32le.c codec/enc32le.c codec/dec64be.c codec/enc64be.c \
    codec/dec64le.c codec/enc64le.c int/i32_div32.c) $(wildcard $(BEARSSL_DIR)/src/int/i31_*.c)

test:
	@mkdir -p $(BUILD)/tests
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -o $(BUILD)/tests/test_newyear tests/test_newyear.cpp kernel/src/desk/newyear_show.cpp
	@$(BUILD)/tests/test_newyear
	@# Python: те же исходники MicroPython и порт, что в ядре; ядро заменено заглушками.
	gcc -std=gnu11 -O1 -g -w -fomit-frame-pointer -I$(MPY_DIR) -o $(BUILD)/tests/test_python tests/test_python.c \
	    $(filter-out %/port/modyvak.c,$(MPY_SRCS)) $(MPY_DIR)/port/modyvak.c -lm -lpthread
	@$(BUILD)/tests/test_python
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_wallcolor tests/test_wallcolor.cpp
	@$(BUILD)/tests/test_wallcolor
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_gesture tests/test_gesture.cpp
	@$(BUILD)/tests/test_gesture
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_profile tests/test_profile.cpp kernel/src/profile.cpp
	@$(BUILD)/tests/test_profile
	g++ -std=c++20 -O2 -Wall -Wextra -Ikernel/src -o $(BUILD)/tests/test_locale tests/test_locale.cpp kernel/src/ui/locale.cpp
	@$(BUILD)/tests/test_locale
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_board_games tests/test_board_games.cpp
	@$(BUILD)/tests/test_board_games
	g++ -std=c++20 -O2 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_clip tests/test_clip.cpp tests/stubs.cpp kernel/src/framebuffer.cpp
	@$(BUILD)/tests/test_clip
	g++ -std=c++20 -O2 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_display tests/test_display.cpp kernel/src/framebuffer.cpp
	@$(BUILD)/tests/test_display
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_gear tests/test_gear.cpp kernel/src/cpu/gearframe.cpp
	@$(BUILD)/tests/test_gear
	@g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -o $(BUILD)/tests/test_tcp_ranges tests/test_tcp_ranges.cpp
	@$(BUILD)/tests/test_tcp_ranges
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia tests/test_nvidia.cpp
	@$(BUILD)/tests/test_nvidia
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_vbios tests/test_nvidia_vbios.cpp
	@$(BUILD)/tests/test_nvidia_vbios
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_firmware tests/test_nvidia_firmware.cpp
	@$(BUILD)/tests/test_nvidia_firmware
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_gsp tests/test_nvidia_gsp.cpp
	@$(BUILD)/tests/test_nvidia_gsp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_gsp_queue tests/test_nvidia_gsp_queue.cpp
	@$(BUILD)/tests/test_nvidia_gsp_queue
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_gsp_rpc tests/test_nvidia_gsp_rpc.cpp
	@$(BUILD)/tests/test_nvidia_gsp_rpc
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_gsp_disp tests/test_nvidia_gsp_disp.cpp
	@$(BUILD)/tests/test_nvidia_gsp_disp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_disp tests/test_nvidia_disp.cpp
	@$(BUILD)/tests/test_nvidia_disp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_snap_zone tests/test_snap_zone.cpp
	@$(BUILD)/tests/test_snap_zone
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_tg_split tests/test_tg_split.cpp
	@$(BUILD)/tests/test_tg_split
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_tg_netlog tests/test_tg_netlog.cpp kernel/src/tg/netlog.cpp
	@$(BUILD)/tests/test_tg_netlog
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_journal tests/test_journal.cpp
	@$(BUILD)/tests/test_journal
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_held_locks tests/test_held_locks.cpp
	@$(BUILD)/tests/test_held_locks
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_vt tests/test_vt.cpp kernel/src/apps/vt.cpp
	@$(BUILD)/tests/test_vt
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_ldisc tests/test_ldisc.cpp
	@$(BUILD)/tests/test_ldisc
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_scale_row tests/test_scale_row.cpp
	@$(BUILD)/tests/test_scale_row
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_lx_netlink tests/test_lx_netlink.cpp
	@$(BUILD)/tests/test_lx_netlink
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_vpn_route tests/test_vpn_route.cpp
	@$(BUILD)/tests/test_vpn_route
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_vpn_sub tests/test_vpn_sub.cpp
	@$(BUILD)/tests/test_vpn_sub $(BUILD)/tests/vpn_conf.json
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_vpn_clash tests/test_vpn_clash.cpp
	@$(BUILD)/tests/test_vpn_clash
	@# Конфиг проверяет сам sing-box, если он уже скачан (tools/singbox.sh).
	@SB=$$(SINGBOX_CACHE=$${SINGBOX_CACHE:-$$HOME/.cache/yvakos-lx/singbox}; ls $$SINGBOX_CACHE/sing-box-*-musl/sing-box 2>/dev/null | head -1); \
	  if [ -n "$$SB" ]; then $$SB check -c $(BUILD)/tests/vpn_conf.json && echo "sing-box check: OK"; \
	  else echo "sing-box не скачан, check пропущен"; fi
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_dpi tests/test_dpi.cpp
	@$(BUILD)/tests/test_dpi
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_filename tests/test_filename.cpp
	@$(BUILD)/tests/test_filename
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_damage tests/test_damage.cpp
	@$(BUILD)/tests/test_damage
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_magnet_bday tests/test_magnet_bday.cpp
	@$(BUILD)/tests/test_magnet_bday
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DYVAK_HOST_TEST -Ikernel/src \
	    -o $(BUILD)/tests/test_heap tests/test_heap.cpp kernel/src/mem/heap.cpp
	@ASAN_OPTIONS=detect_leaks=0 $(BUILD)/tests/test_heap
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_warp tests/test_warp.cpp
	@$(BUILD)/tests/test_warp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_closefx tests/test_closefx.cpp
	@$(BUILD)/tests/test_closefx
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_fxsound tests/test_fxsound.cpp
	@$(BUILD)/tests/test_fxsound
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_edition_sound tests/test_edition_sound.cpp
	@$(BUILD)/tests/test_edition_sound
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_jack tests/test_jack.cpp
	@$(BUILD)/tests/test_jack
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_music_cache tests/test_music_cache.cpp
	@$(BUILD)/tests/test_music_cache
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_player tests/test_player.cpp
	@$(BUILD)/tests/test_player
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_winter tests/test_winter.cpp
	@$(BUILD)/tests/test_winter
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_trail tests/test_trail.cpp
	@$(BUILD)/tests/test_trail
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_launchfx tests/test_launchfx.cpp
	@$(BUILD)/tests/test_launchfx
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_topcount tests/test_topcount.cpp
	@$(BUILD)/tests/test_topcount
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_boxblur tests/test_boxblur.cpp
	@$(BUILD)/tests/test_boxblur
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_ywidget tests/test_ywidget.cpp
	@$(BUILD)/tests/test_ywidget
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_icon_filter tests/test_icon_filter.cpp
	@$(BUILD)/tests/test_icon_filter
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_circle tests/test_circle.cpp
	@$(BUILD)/tests/test_circle
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_challenge tests/test_challenge.cpp
	@$(BUILD)/tests/test_challenge
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_gain tests/test_gain.cpp
	@$(BUILD)/tests/test_gain
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_fifo tests/test_nvidia_fifo.cpp
	@$(BUILD)/tests/test_nvidia_fifo
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_nvidia_chan tests/test_nvidia_chan.cpp
	@$(BUILD)/tests/test_nvidia_chan
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_flip tests/test_flip.cpp kernel/src/framebuffer.cpp
	@ASAN_OPTIONS=detect_leaks=0 $(BUILD)/tests/test_flip
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_blit tests/test_blit.cpp
	@$(BUILD)/tests/test_blit
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_backend_cpu tests/test_backend_cpu.cpp kernel/src/ui/backend_cpu.cpp
	@$(BUILD)/tests/test_backend_cpu
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_wmpolicy tests/test_wmpolicy.cpp
	@$(BUILD)/tests/test_wmpolicy
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_mixer tests/test_mixer.cpp kernel/src/audio/mixer.cpp
	@$(BUILD)/tests/test_mixer
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -Itests -o $(BUILD)/tests/test_hidtouch tests/test_hidtouch.cpp
	@$(BUILD)/tests/test_hidtouch
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_hidinput tests/test_hidinput.cpp
	@$(BUILD)/tests/test_hidinput
	@g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_cdcncm tests/test_cdcncm.cpp
	@$(BUILD)/tests/test_cdcncm
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_smbios tests/test_smbios.cpp
	@$(BUILD)/tests/test_smbios
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_uac tests/test_uac.cpp
	@$(BUILD)/tests/test_uac
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_uvc tests/test_uvc.cpp
	@$(BUILD)/tests/test_uvc
	clang -O1 -g -Wall -Wextra -Wno-unused-function -fno-math-errno -msse2 -fsanitize=address,undefined \
	    -o $(BUILD)/tests/test_yv3d tests/test_yv3d.c -lpthread
	@$(BUILD)/tests/test_yv3d
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_micring tests/test_micring.cpp
	@$(BUILD)/tests/test_micring
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_dsp tests/test_dsp.cpp
	@$(BUILD)/tests/test_dsp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_midi tests/test_midi.cpp
	@$(BUILD)/tests/test_midi
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_board tests/test_board.cpp
	@$(BUILD)/tests/test_board
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_board_ink tests/test_board_ink.cpp
	@$(BUILD)/tests/test_board_ink
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_ide_parts tests/test_ide_parts.cpp
	@$(BUILD)/tests/test_ide_parts
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DYVAK_HOST_TEST -Ikernel/src \
	    -o $(BUILD)/tests/test_webaudio tests/test_webaudio.cpp kernel/src/web/webaudio.cpp
	@$(BUILD)/tests/test_webaudio
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_zip tests/test_zip.cpp
	@$(BUILD)/tests/test_zip $(BUILD)/tests/t.zip
	@python3 -I tools/checkzip.py $(BUILD)/tests/t.zip
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_tg_store tests/test_tg_store.cpp
	@ASAN_OPTIONS=detect_leaks=0 $(BUILD)/tests/test_tg_store
	g++ -std=c++20 -O1 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_theme tests/test_theme.cpp tests/stubs_theme.cpp \
	    kernel/src/ui/theme.cpp kernel/src/ui/theme_presets.cpp
	@$(BUILD)/tests/test_theme
	g++ -std=c++20 -O1 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_theme_contrast tests/test_theme_contrast.cpp tests/stubs_theme.cpp \
	    kernel/src/ui/theme.cpp kernel/src/ui/theme_presets.cpp
	@$(BUILD)/tests/test_theme_contrast
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_unifont tests/test_unifont.cpp kernel/src/ui/unifont.cpp kernel/src/ui/packed.cpp kernel/src/ui/png.cpp
	@$(BUILD)/tests/test_unifont
	python3 tools/packasset.py kernel/assets/unifont.bin $(BUILD)/tests/unifont.z
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_inflate tests/test_inflate.cpp -lz
	@$(BUILD)/tests/test_inflate
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_packed tests/test_packed.cpp kernel/src/ui/packed.cpp kernel/src/ui/png.cpp
	@$(BUILD)/tests/test_packed kernel/assets/unifont.bin $(BUILD)/tests/unifont.z
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_widget_look tests/test_widget_look.cpp kernel/src/desk/widget_look.cpp
	@$(BUILD)/tests/test_widget_look
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_ylayer tests/test_ylayer.cpp kernel/src/media/ylayer.cpp kernel/src/media/ylayerenc.cpp
	@$(BUILD)/tests/test_ylayer 1
	@$(BUILD)/tests/test_ylayer 2
	@$(BUILD)/tests/test_ylayer 3
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_tags tests/test_tags.cpp kernel/src/media/tags.cpp kernel/src/media/ylayer.cpp
	@$(BUILD)/tests/test_tags $(ANTHEM)
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_hotkeys tests/test_hotkeys.cpp kernel/src/desk/hotkeys.cpp
	@$(BUILD)/tests/test_hotkeys
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_layouts tests/test_layouts.cpp kernel/src/drivers/layouts.cpp
	@$(BUILD)/tests/test_layouts
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_codepage tests/test_codepage.cpp kernel/src/lib/codepage.cpp
	@$(BUILD)/tests/test_codepage
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_tablo tests/test_tablo.cpp
	@$(BUILD)/tests/test_tablo
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_radio tests/test_radio.cpp
	@$(BUILD)/tests/test_radio
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_pmm tests/test_pmm.cpp
	@$(BUILD)/tests/test_pmm
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
	    -o $(BUILD)/tests/test_yvlib tests/test_yvlib.cpp
	@$(BUILD)/tests/test_yvlib
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_script tests/test_script.cpp kernel/src/lang/script.cpp
	@$(BUILD)/tests/test_script
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_files_tabs tests/test_files_tabs.cpp
	@$(BUILD)/tests/test_files_tabs
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_term_split tests/test_term_split.cpp
	@$(BUILD)/tests/test_term_split
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_term_find tests/test_term_find.cpp
	@$(BUILD)/tests/test_term_find
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_files_marks tests/test_files_marks.cpp
	@$(BUILD)/tests/test_files_marks
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_mkexfat tests/test_mkexfat.cpp kernel/src/fs/mkexfat.cpp
	@$(BUILD)/tests/test_mkexfat
	$(CXX) -std=c++20 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_update tests/test_update.cpp kernel/src/update/list.cpp
	@$(BUILD)/tests/test_update
	@mkdir -p $(BUILD)/tests/sign
	(cd $(BUILD)/tests/sign && gcc -O2 -w -I$(CURDIR)/$(BEARSSL_DIR)/src -I$(CURDIR)/$(BEARSSL_DIR)/inc -c $(addprefix $(CURDIR)/$(BEARSSL_DIR)/src/,$(SIGN_SRCS)) && \
	    g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I$(CURDIR)/kernel/src -I$(CURDIR)/$(BEARSSL_DIR)/inc \
	    -o ../test_update_sign $(CURDIR)/tests/test_update_sign.cpp *.o)
	@$(BUILD)/tests/test_update_sign
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_sealed tests/test_sealed.cpp $(BUILD)/tests/sign/*.o
	@$(BUILD)/tests/test_sealed
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_backup tests/test_backup.cpp $(BUILD)/tests/sign/*.o
	@$(BUILD)/tests/test_backup
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_pdfwrite tests/test_pdfwrite.cpp
	@$(BUILD)/tests/test_pdfwrite
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_wifi
	@$(BUILD)/tests/test_wifi
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_rtl8192eu
	@$(BUILD)/tests/test_rtl8192eu
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_iwn
	@$(BUILD)/tests/test_iwn
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_iwx
	@$(BUILD)/tests/test_iwx
	$(MAKE) --no-print-directory -j8 $(SMB_TEST_OBJ)
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_ssh
	@$(BUILD)/tests/test_ssh
	@python3 tests/test_ssh.py $(BUILD)/tests/test_ssh
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_bt
	@$(BUILD)/tests/test_bt
	g++ -std=c++20 -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -o $(BUILD)/tests/test_btusb tests/test_btusb.cpp
	@$(BUILD)/tests/test_btusb
	g++ -std=c++20 -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -o $(BUILD)/tests/test_hdainput tests/test_hdainput.cpp
	@$(BUILD)/tests/test_hdainput
	g++ -std=c++20 -O2 -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -o $(BUILD)/tests/test_rot tests/test_rot.cpp
	@$(BUILD)/tests/test_rot
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_smb tests/test_smb.cpp $(SMB_TEST_OBJ) $(BUILD)/tests/sign/*.o
	@$(BUILD)/tests/test_smb
	$(MAKE) --no-print-directory -j8 $(BUILD)/tests/test_pdf
	@$(BUILD)/tests/test_pdf
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_print tests/test_print.cpp
	@$(BUILD)/tests/test_print
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_vecfont tests/test_vecfont.cpp
	@$(BUILD)/tests/test_vecfont
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -o $(BUILD)/tests/test_bundle tests/test_bundle.cpp
	@$(BUILD)/tests/test_bundle
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_preset tests/test_preset.cpp $(BUILD)/tests/sign/*.o
	@$(BUILD)/tests/test_preset
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_link tests/test_link.cpp $(BUILD)/tests/sign/*.o
	@$(BUILD)/tests/test_link
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_ntp tests/test_ntp.cpp
	@$(BUILD)/tests/test_ntp
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_cliphist tests/test_cliphist.cpp
	@$(BUILD)/tests/test_cliphist
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_undo tests/test_undo.cpp
	@$(BUILD)/tests/test_undo
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_overview tests/test_overview.cpp
	@$(BUILD)/tests/test_overview
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_session tests/test_session.cpp
	@$(BUILD)/tests/test_session
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_dnd tests/test_dnd.cpp
	@$(BUILD)/tests/test_dnd
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_recplan tests/test_recplan.cpp
	@$(BUILD)/tests/test_recplan
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_video tests/test_video.cpp
	@$(BUILD)/tests/test_video
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_photo tests/test_photo.cpp
	@$(BUILD)/tests/test_photo
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_weather tests/test_weather.cpp
	@$(BUILD)/tests/test_weather
	gcc -O1 -g -Wall -c $(QR_SRC) -o $(BUILD)/tests/qrcodegen.o
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_share tests/test_share.cpp $(BUILD)/tests/qrcodegen.o
	@$(BUILD)/tests/test_share
	g++ -std=c++20 -O2 -g -Wall -Wextra -fsanitize=address,undefined -include cstdlib -Ikernel/src \
	    -o $(BUILD)/tests/test_spell tests/test_spell.cpp
	@$(BUILD)/tests/test_spell
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_filetools tests/test_filetools.cpp
	@$(BUILD)/tests/test_filetools
	@mkdir -p $(BUILD)/tests/arc
	for f in $(ARC_SRCS); do gcc -O1 -g -w -fsanitize=address $(ARC_DEFS) -c $$f -o $(BUILD)/tests/arc/$$(basename $$f).o || exit 1; done; \
	    g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address -o $(BUILD)/tests/test_arc tests/test_arc.cpp $(BUILD)/tests/arc/*.o
	@$(BUILD)/tests/test_arc
	g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -DEXAMPLES='$(subst $(eval) ,$(COMMA),$(patsubst %,"%",$(wildcard examples/cc/*.c)))' \
	    -o $(BUILD)/tests/test_cc tests/test_cc.cpp $(wildcard kernel/src/lang/cc*.cpp)
	@ASAN_OPTIONS=detect_leaks=0 $(BUILD)/tests/test_cc
	g++ -std=c++20 -g -O1 -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_pkg tests/test_pkg.cpp kernel/src/desk/pkg.cpp
	@$(BUILD)/tests/test_pkg
	@# Клиент Telegram: BearSSL собирается под хост только нужными кусками, а живой
	@# разговор с серверами (tests/tg_live.cpp) сюда не входит, ему нужна сеть.
	@mkdir -p $(BUILD)/tests/tgbr
	@for f in $(TG_BEARSSL); do o=$(BUILD)/tests/tgbr/$$(basename $$f .c).o; [ -f $$o ] || $(CC) -O2 -w -I$(BEARSSL_DIR)/src -I$(BEARSSL_DIR)/inc -c $$f -o $$o || exit 1; done
	g++ -std=c++20 -O1 -g -Wall -Wextra -DTG_HOST_TAP -fsanitize=address,undefined -Ikernel/src -I$(BEARSSL_DIR)/inc \
	    -o $(BUILD)/tests/test_tg tests/test_tg.cpp tests/tg_io_host.cpp kernel/src/tg/crypto.cpp \
	    kernel/src/tg/tl.cpp kernel/src/tg/mtproto.cpp kernel/src/tg/netlog.cpp kernel/src/tg/client.cpp kernel/src/tg/client_chat.cpp \
	    kernel/src/tg/client_updates.cpp kernel/src/tg/client_cmd.cpp kernel/src/tg/client_info.cpp kernel/src/tg/client_links.cpp kernel/src/tg/entities.cpp \
	    kernel/src/tg/srp.cpp $(BUILD)/tests/tgbr/*.o -lz
	@python3 tools/gentl.py --functions $(BUILD)/tests/tl_all.bin
	@$(BUILD)/tests/test_tg kernel/assets/tl.bin $(BUILD)/tests/tl_all.bin
	g++ -std=c++20 -O1 -g -fsanitize=address,undefined -w -Ikernel/src -o $(BUILD)/tests/test_jpeg tests/test_jpeg.cpp \
	    kernel/src/ui/jpegenc.cpp kernel/src/lib/string.cpp
	@mkdir -p $(BUILD)/tests/jpeg && $(BUILD)/tests/test_jpeg $(BUILD)/tests/jpeg
	@python3 -c "import PIL.Image as I, glob; [I.open(p).load() for p in glob.glob('$(BUILD)/tests/jpeg/*.jpg')]; print('jpeg pillow: OK')" 2>/dev/null || echo "jpeg: Pillow не найден, чтение файла не проверено"
	@mkdir -p $(BUILD)/tests/webp
	@python3 tests/gen_webp.py $(BUILD)/tests/webp
	gcc -std=gnu11 -O1 -g -fsanitize=address,undefined -w -c kernel/third_party/simplewebp/simplewebp.c -o $(BUILD)/tests/simplewebp.o
	g++ -std=c++20 -O1 -g -fsanitize=address,undefined -w -Ikernel/src -o $(BUILD)/tests/test_webp tests/test_webp.cpp \
	    kernel/src/ui/webp.cpp $(BUILD)/tests/simplewebp.o
	@$(BUILD)/tests/test_webp $(BUILD)/tests/webp
	@# Тест языковой модели: собирает ядерные ai/ykm.cpp и ai/tokenizer.cpp под
	@# хост и сверяет их с числами из эталона tools/ykm_ref.py. Без файла
	@# models/model.ykm тест сам себя пропускает.
	g++ -std=c++20 -O2 -msse2 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_ai tests/test_ai.cpp tests/stubs_ai.cpp \
	    kernel/src/ai/ykm.cpp kernel/src/ai/tokenizer.cpp kernel/src/ai/llama.cpp
	@$(BUILD)/tests/test_ai
	@# Тачпад ALPS v3 Rushmore: драйвер собирается под хост и получает пакеты
	@# из трассы, снятой с Dell Precision M4800 (tests/alps_trace.h).
	g++ -std=c++20 -O1 -Wall -Wextra -Ikernel/src \
	    -o $(BUILD)/tests/test_alps tests/test_alps.cpp tests/stubs_alps.cpp
	@$(BUILD)/tests/test_alps
	@# Запись FAT и exFAT: образы через mkfs, проверка fsck (если они есть).
	g++ -std=c++20 -O1 -Wall -Wextra -Wno-unused-parameter -Ikernel/src \
	    -o $(BUILD)/tests/test_fat tests/test_fat.cpp tests/stubs_fat.cpp kernel/src/lib/string.cpp \
	    $(addprefix kernel/src/fs/,vfat.cpp extfs.cpp ntfs.cpp isofs.cpp btrfs.cpp xfs.cpp)
	@if command -v mkfs.fat >/dev/null && command -v fsck.fat >/dev/null; then \
	  pids=; for cfg in "12 4 1" "16 64 4" "32 300 6"; do ( set -- $$cfg; img=$(BUILD)/tests/fat$$1.img; \
	    rm -f $$img; truncate -s $${2}M $$img; mkfs.fat -F $$1 $$img >/dev/null; \
	    $(BUILD)/tests/test_fat $$img $$3 && fsck.fat -n $$img >/dev/null && echo "FAT$$1: ok" ) & pids="$$pids $$!"; \
	  done; for p in $$pids; do wait $$p || exit 1; done; else echo "mkfs.fat нет, тест FAT пропущен"; fi
	@if command -v mkfs.exfat >/dev/null && command -v fsck.exfat >/dev/null; then \
	  pids=; for cfg in "64 1 4K" "300 2 32K"; do ( set -- $$cfg; img=$(BUILD)/tests/exfat$$1.img; \
	    rm -f $$img; truncate -s $${1}M $$img; mkfs.exfat -c $$3 $$img >/dev/null; \
	    $(BUILD)/tests/test_fat $$img $$2 >/dev/null && fsck.exfat -n $$img >/dev/null && echo "exFAT $$3: ok" ) & pids="$$pids $$!"; \
	  done; for p in $$pids; do wait $$p || exit 1; done; else echo "mkfs.exfat нет, тест exFAT пропущен"; fi
	@# Отложенная запись: что идёт под замком ФС, гонки с правкой и удалением.
	g++ -std=c++20 -g -O1 -Wall -Wextra -fsanitize=address,undefined -Ikernel/src \
	    -o $(BUILD)/tests/test_writeback tests/test_writeback.cpp kernel/src/fs/writeback.cpp
	@$(BUILD)/tests/test_writeback
	@# Документы: образцы всех форматов сверяются с эталонами, под ASan.
	g++ -std=c++20 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -Ikernel/src \
	    -o $(BUILD)/tests/test_office tests/test_office.cpp $(addprefix kernel/src/doc/,office.cpp zipdocs.cpp textdocs.cpp msoffice.cpp)
	bash tests/office/check.sh $(CURDIR)/$(BUILD)/tests/test_office
	@# Чтение ext4, Btrfs и ISO: образ из папки с трудными случаями, сверка с ней.
	g++ -std=c++20 -O1 -Wall -Wextra -Wno-unused-parameter -DHAVE_MORE -Ikernel/src \
	    -o $(BUILD)/tests/test_rofs tests/test_rofs.cpp tests/stubs_fat.cpp kernel/src/lib/string.cpp \
	    $(addprefix kernel/src/fs/,vfat.cpp extfs.cpp ntfs.cpp isofs.cpp btrfs.cpp xfs.cpp)
	@rm -rf $(BUILD)/tests/rofs; python3 tools/rofscheck.py make $(BUILD)/tests/rofs
	@check() { $(BUILD)/tests/test_rofs $$2 > $(BUILD)/tests/rofs.txt && python3 tools/rofscheck.py check $(BUILD)/tests/rofs $(BUILD)/tests/rofs.txt $$3 >/dev/null && { echo "$$1: ok"; rm -f $$2; }; }; \
	img=$(BUILD)/tests/rofs.img; \
	if command -v mkfs.ext4 >/dev/null; then rm -f $$img; truncate -s 160M $$img; mkfs.ext4 -q -d $(BUILD)/tests/rofs $$img && check ext4 $$img || exit 1; fi; \
	if command -v mkfs.btrfs >/dev/null; then rm -f $$img; truncate -s 300M $$img; mkfs.btrfs -q -r $(BUILD)/tests/rofs $$img && check Btrfs $$img || exit 1; fi; \
	if command -v xorriso >/dev/null; then rm -f $$img; xorriso -as mkisofs -quiet -R -o $$img $(BUILD)/tests/rofs 2>/dev/null && check ISO $$img nolinks || exit 1; fi

$(KERNEL): $(OBJS) $(LINKERLD)
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS) -o $@ $(OBJS)
	@echo "Собрано ядро: $@ ($(ARCH))"

LIMINE_DIR := /usr/share/limine
.PHONY: lite lite-run
lite:
	@$(MAKE) LITE=1 iso
	@ls -l $(BUILD_LITE_ISO) 2>/dev/null || true
lite-run:
	@$(MAKE) LITE=1 run
BUILD_LITE_ISO := build-lite/yvakos-lite.iso

iso: $(ISO)
# Начало диска для прошивальщика: MBR и вторая ступень Limine на своих местах. Готовая
# разметка пустая, прошивальщик пишет GPT сам, под размер диска.
DISKHEAD := build/diskhead.bin
$(DISKHEAD): Makefile
	@mkdir -p $(@D)
	rm -f $@.img && truncate -s 1200M $@.img
	sgdisk -n 1:2048:+1024M -t 1:ef00 -a 1 -n 4:34:2047 -t 4:ef02 $@.img >/dev/null
	limine bios-install $@.img >/dev/null 2>&1
	dd if=$@.img of=$@ bs=512 count=2048 status=none
	rm -f $@.img

# Номер сборки один на весь выпуск: по нему система понимает, что вышла новая.
ifndef YVAK_BUILD
YVAK_BUILD := $(shell date +%Y%m%d%H%M)
endif

$(ISO): $(KERNEL) $(USER_BINS) $(MODMAP) $(LIMINECONF) $(LIMINECONF_USB) $(WALLIDX) $(DISKHEAD)
	rm -rf $(BUILD)/iso_root$(PSUF)
	mkdir -p $(BUILD)/iso_root$(PSUF)/boot/limine $(BUILD)/iso_root$(PSUF)/EFI/BOOT
	@# Страховка от чужой архитектуры в образе. Limine на ARM-ядре говорит
	@# "PANIC: elf: Not an x86-64 ELF file" уже при загрузке, и по этому
	@# сообщению совершенно непонятно, что виновата сборка. Лучше поймать здесь.
	@file -b $(KERNEL) | grep -q x86-64 \
	  || { echo "ОШИБКА: $(KERNEL) собран не под x86-64 - образ делать нельзя."; \
	       echo "        Сделай: make clean && make"; exit 1; }
	strip -s -o $(BUILD)/iso_root$(PSUF)/boot/ydro.elf $(KERNEL)
	gzip -9n $(BUILD)/iso_root$(PSUF)/boot/ydro.elf
	cp $(USER_BINS) $(BUILD)/iso_root$(PSUF)/boot/
	@# strip обязателен: пустой список после конкатенации остаётся строкой из
	@# пробелов, и $(if) считает её непустой - cp уходит без аргументов.
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  cp "$$src" $(BUILD)/iso_root$(PSUF)/boot/"$$alias"; \
	done < $(MODMAP)
	cp $(LIMINECONF) $(BUILD)/iso_root$(PSUF)/boot/limine/limine.conf
	@# То, что нужно на диске и не нужно самому CD: настройка загрузчика, обои по
	@# требованию и начало диска (tools/updatelist.py, docs/obnovleniya.md).
	mkdir -p $(BUILD)/iso_root$(PSUF)/boot/disk
	sed 's|path: boot():/boot/ydro.elf|path: $$boot():/boot/ydro.elf.gz|' $(LIMINECONF_USB) > $(BUILD)/iso_root$(PSUF)/boot/disk/limine.conf
	cp $(WALLIDX) $(BUILD)/iso_root$(PSUF)/boot/disk/oboi.idx
	cp $(DISKHEAD) $(BUILD)/iso_root$(PSUF)/boot/disk/head.bin
	cp $(LIMINE_DIR)/limine-bios.sys      $(BUILD)/iso_root$(PSUF)/boot/limine/
	cp $(LIMINE_DIR)/limine-bios-cd.bin   $(BUILD)/iso_root$(PSUF)/boot/limine/
	cp $(LIMINE_DIR)/BOOTX64.EFI          $(BUILD)/iso_root$(PSUF)/EFI/BOOT/
ifneq ($(filter 1 legkaya text,$(LITE) $(PROFILE)),)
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
	cp $(BUILD)/esp-lite.img $(BUILD)/iso_root$(PSUF)/boot/limine/limine-uefi-cd.bin
else
	cp $(LIMINE_DIR)/limine-uefi-cd.bin   $(BUILD)/iso_root$(PSUF)/boot/limine/
endif
ifneq ($(MODEL_SRC),)
	@# Модель раздаётся вместе с текстом её лицензии и указанием автора.
	cp docs/licenses/llama-3.2.txt $(BUILD)/iso_root$(PSUF)/LLAMA-LICENSE.txt
	printf 'Built with Llama\nModel: Llama 3.2 1B Instruct, converted to .ykm\nLlama 3.2 is licensed under the Llama 3.2 Community License, Copyright (c) Meta Platforms, Inc. All Rights Reserved.\n' > $(BUILD)/iso_root$(PSUF)/NOTICE.txt
endif
	xorriso -as mkisofs -R -r -J \
	  -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
	  -hfsplus -apm-block-size 2048 \
	  --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
	  --protective-msdos-label \
	  $(BUILD)/iso_root$(PSUF) -o $(ISO)
	limine bios-install $(ISO)
	python3 tools/updatelist.py iso $(ISO) $(BUILD)/iso_root$(PSUF) --edition $(PROFILE) --build $(YVAK_BUILD)
	@echo "Собран образ: $(ISO)"


# Yvak Driver Kit. Демо вынесено в отдельный ISO, обычные образы без модулей YDK.
YDK_MODULES ?= $(BUILD)/ydk/hostbridge.ydrv
.PHONY: ydk ydk-iso test-ydk
ydk: $(YDK_MODULES)

$(BUILD)/ydk/%.ydrv: ydk/examples/%.c ydk/include/yvak/driver.h ydk/yvcc
	@mkdir -p $(@D)
	ydk/yvcc $< -o $@

test-ydk: $(BUILD)/ydk/hostbridge.ydrv
	g++ -std=c++20 -Wall -Wextra -O1 -g -fsanitize=address,undefined -Ikernel/src \
	    tests/test_ydk.cpp kernel/src/ydk/loader.cpp -o $(BUILD)/ydk/test_ydk
	$(BUILD)/ydk/test_ydk $<

ydk-iso: $(ISO) $(YDK_MODULES)
	@set -e; root=$$(mktemp -d $(BUILD)/ydk-iso.XXXXXX); \
	trap 'rm -rf "$$root"' EXIT; \
	cp -a $(BUILD)/iso_root$(PSUF)/. "$$root/"; \
	for mod in $(YDK_MODULES); do \
	    name=$$(basename "$$mod"); \
	    test ! -e "$$root/boot/$$name"; \
	    cp "$$mod" "$$root/boot/$$name"; \
	    printf '    module_path: boot():/boot/%s\n    module_string: ydk:%s\n' "$$name" "$$name" >> "$$root/boot/limine/limine.conf"; \
	done; \
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus -apm-block-size 2048 \
	    --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
	    --protective-msdos-label "$$root" -o $(BUILD)/yvakos-ydk.iso
	limine bios-install $(BUILD)/yvakos-ydk.iso

SATADISK := -drive id=disk,if=none,file=$(DISK),format=raw -device ide-hd,drive=disk

run: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO) $(SATADISK)

run-usb: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -cdrom $(ISO) $(SATADISK)

run-sdl: $(ISO) $(DISK)
	$(QEMU) $(QEMUFLAGS) -bios $(OVMF) -cdrom $(ISO) $(SATADISK) -display sdl

$(DISK):
	@mkdir -p $(@D)
	dd if=/dev/zero of=$(DISK) bs=1M count=64 status=none
	@sgdisk -Z $(DISK) >/dev/null 2>&1 || true
	@sgdisk -n 1:2048:0 -t 1:8300 -c 1:YVAK $(DISK) >/dev/null 2>&1 || \
	  echo "ВНИМАНИЕ: нет sgdisk - диск без разделов, файлы сохраняться не будут"

USBIMG := $(BUILD)/yvakos$(PSUF)-usb.img
# Корень Linux для раздела EFI (tools/webkitroot.py). Пусто или нет папки - образ без него.
PACKROOT ?= $(HOME)/.cache/yvakos-lx/full-root

# Диски для VirtualBox и VMware из образа флешки (tools/mkvm.sh).
vm: $(USBIMG)
	@./tools/mkvm.sh $(USBIMG) $(BUILD)/vm

usb: $(USBIMG)
$(USBIMG): $(KERNEL) $(USER_BINS) $(MODMAP) $(LIMINECONF_USB) $(WALLIDX)
	@# Та же страховка, что и в правиле ISO: образ для флешки собирается из того
	@# же $(KERNEL), и ARM-ядро сюда попадёт так же незаметно.
	@file -b $(KERNEL) | grep -q x86-64 \
	  || { echo "ОШИБКА: $(KERNEL) собран не под x86-64 - образ делать нельзя."; \
	       echo "        Сделай: make clean && make"; exit 1; }
	rm -f $(BUILD)/esp$(PSUF).img
	dd if=/dev/zero of=$(BUILD)/esp$(PSUF).img bs=1M count=1024 status=none
	mkfs.fat -F32 $(BUILD)/esp$(PSUF).img >/dev/null
	mmd   -i $(BUILD)/esp$(PSUF).img ::/EFI ::/EFI/BOOT ::/boot ::/boot/limine
	mcopy -i $(BUILD)/esp$(PSUF).img $(LIMINE_DIR)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $(BUILD)/esp$(PSUF).img $(LIMINECONF_USB) ::/limine.conf
	mcopy -i $(BUILD)/esp$(PSUF).img $(LIMINECONF_USB) ::/EFI/BOOT/limine.conf
	mcopy -i $(BUILD)/esp$(PSUF).img $(LIMINECONF_USB) ::/boot/limine/limine.conf
	mcopy -i $(BUILD)/esp$(PSUF).img $(WALLIDX) ::/boot/oboi.idx
	mcopy -i $(BUILD)/esp$(PSUF).img $(KERNEL) ::/boot/ydro.elf
	@# Вторая ступень Limine для старых BIOS и CSM (OPS в панелях часто стоят в Legacy).
	mcopy -i $(BUILD)/esp$(PSUF).img $(LIMINE_DIR)/limine-bios.sys ::/boot/limine/limine-bios.sys
	for b in $(USER_BINS); do mcopy -i $(BUILD)/esp$(PSUF).img $$b ::/boot/; done
	@# Прошивки NVIDIA с хоста: без них второй монитор на GeForce не зажечь.
	sh tools/nvfw.sh $(BUILD)/nvfw
	@if [ -f $(BUILD)/nvfw/gsp-570.144.bin ]; then \
	  mmd -i $(BUILD)/esp$(PSUF).img ::/firmware && mcopy -s -i $(BUILD)/esp$(PSUF).img $(BUILD)/nvfw ::/firmware/nvidia; fi
	@# Корень Linux (WebKit, FFmpeg) одним сжатым файлом: браузер работает без раздела
	@# данных. Пересжимается, только если в корне что-то поменялось.
	@# sing-box для VPN - в тот же корень, до упаковки.
	@if [ -f "$(PACKROOT)/usr/bin/ywpe" ]; then sh tools/singbox.sh $(PACKROOT); fi
	@if [ -f "$(PACKROOT)/usr/bin/ywpe" ]; then \
	  if [ ! -f $(BUILD)/root.ylx ] || [ -n "$$(find $(PACKROOT) -newer $(BUILD)/root.ylx -print -quit)" ]; then \
	    python3 tools/packroot.py $(PACKROOT) $(BUILD)/root.ylx || exit 1; fi; \
	  mmd -i $(BUILD)/esp$(PSUF).img ::/linux && mcopy -i $(BUILD)/esp$(PSUF).img $(BUILD)/root.ylx ::/linux/root.ylx; \
	else echo "корня Linux в $(PACKROOT) нет: образ без браузера WebKit"; fi
	@while IFS=$$'\t' read -r alias src orig; do \
	  [ -n "$$alias" ] || continue; \
	  mcopy -i $(BUILD)/esp$(PSUF).img "$$src" ::/boot/"$$alias"; \
	done < $(MODMAP)
	python3 tools/updatelist.py esp $(BUILD)/files$(PSUF).txt --edition $(PROFILE) --build $(YVAK_BUILD) --conf $(LIMINECONF_USB) --idx $(WALLIDX) \
	  boot/ydro.elf=$(KERNEL) $(foreach b,$(USER_BINS),boot/$(notdir $(b))=$(b)) \
	  $$(while IFS=$$'\t' read -r alias src orig; do [ -n "$$alias" ] && printf 'boot/%s=%s ' "$$alias" "$$src"; done < $(MODMAP))
	mmd   -i $(BUILD)/esp$(PSUF).img ::/os
	mcopy -i $(BUILD)/esp$(PSUF).img $(BUILD)/files$(PSUF).txt ::/os/files.txt
	dd if=/dev/zero of=$(USBIMG) bs=1M count=1200 status=none
	sgdisk -Z $(USBIMG) >/dev/null 2>&1 || true
	sgdisk -n 1:2048:+1024M -t 1:ef00 -c 1:ЫвакОС \
	       -n 2:0:0         -t 2:8300 -c 2:YVAK $(USBIMG) >/dev/null
	@# Раздел BIOS boot в щели перед первым: туда Limine кладёт вторую ступень.
	@# Номер 4, потому что 3 занимает раздел данных, который делает прошивка.
	sgdisk -a 1 -n 4:34:2047 -t 4:ef02 -c 4:BIOS $(USBIMG) >/dev/null
	dd if=$(BUILD)/esp$(PSUF).img of=$(USBIMG) bs=512 seek=2048 conv=notrunc status=none
	@# Загрузочный код BIOS: первая ступень в MBR, вторая между GPT и первым разделом.
	limine bios-install $(USBIMG) >/dev/null
	@echo "Готов образ для флешки: $(USBIMG)  (раздел 2 YVAK - под ФС)"
	@echo "Записать:  sudo dd if=$(USBIMG) of=/dev/sdX bs=4M oflag=sync status=progress"

# Образы для скачивания в release/: флешка (.img.xz), с корнем Linux, если указан
# LINUXROOT (папка из tools/webkitroot.py), и live-CD.
# Все профили разом: ISO для QEMU и образы флешки. Ядро собирается один раз.
.PHONY: profiles profiles-usb
profiles: $(KERNEL)
	@for p in $(PROFILES); do $(MAKE) --no-print-directory PROFILE=$$p iso || exit 1; done
profiles-usb: $(KERNEL)
	@for p in $(PROFILES); do $(MAKE) --no-print-directory PROFILE=$$p usb || exit 1; done

.PHONY: release
release: $(USBIMG) $(ISO)
	python3 tools/release.py $(if $(LINUXROOT),--full $(LINUXROOT))

# Запись на флешку с окном: выбор флешки, прогресс, проверка.
.PHONY: flash
flash:
	./flash.sh

run-usbimg: $(USBIMG)
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -drive file=$(USBIMG),format=raw,if=none,id=ud -device usb-storage,drive=ud 2>/dev/null || \
	$(QEMU) $(QEMUFLAGS) $(USB) -bios $(OVMF) -drive file=$(USBIMG),format=raw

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

KERNEL8  := $(BUILD)/kernel8.img
QEMU_ARM := qemu-system-aarch64
RPI_FW   := $(BUILD)/rpi4/fw

kernel8:
	+$(MAKE) ARCH=aarch64 $(KERNEL8)

$(KERNEL8): $(KERNEL)
	$(OBJCOPY) -O binary $(KERNEL) $@
	@echo "Собран kernel8.img: $@ ($$(stat -c%s $@) байт)"

run-rpi4: kernel8
	$(QEMU_ARM) -M raspi4b -kernel $(KERNEL8) -serial stdio -no-reboot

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

# Чтение PDF собирается из восьми файлов ядра: по одному и разом, так втрое быстрее.
PDF_TEST_SRC := tests/test_pdf.cpp kernel/src/doc/pdf.cpp $(addprefix kernel/src/ui/,gfx.cpp text.cpp image.cpp vecface.cpp png.cpp jpeg.cpp)
PDF_TEST_OBJ := $(PDF_TEST_SRC:%.cpp=$(BUILD)/tests/obj/%.o)
$(PDF_TEST_OBJ): $(BUILD)/tests/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	g++ -std=c++20 -O1 -g -MMD -fsanitize=address,undefined -Ikernel/src -c $< -o $@
$(BUILD)/tests/test_pdf: $(PDF_TEST_OBJ)
	g++ -fsanitize=address,undefined $^ -o $@
-include $(PDF_TEST_OBJ:.o=.d)

define SMB_OBJ
build/tests/smb/$(notdir $(1)).o: $(BEARSSL_DIR)/src/$(1).c
	@mkdir -p $$(@D)
	gcc -O2 -w -I$(BEARSSL_DIR)/inc -I$(BEARSSL_DIR)/src -c $$< -o $$@
endef
$(foreach f,$(SMB_SRCS),$(eval $(call SMB_OBJ,$(f))))

# Автономная версия новогоднего отсчёта для телефонов.
.PHONY: newyear-web
newyear-web: $(BUILD)/newyear/index.html
$(BUILD)/newyear/show.wasm: tools/newyear_web/wasm.cpp kernel/src/desk/newyear_show.cpp kernel/src/desk/newyear_show.hpp kernel/src/types.h
	@mkdir -p $(@D)
	clang++ --target=wasm32 -std=c++20 -O3 -flto -ffreestanding -fno-exceptions -fno-rtti \
	    -nostdlib -Ikernel/src -Wl,--no-entry,--export=buffer,--export=setup,--export=draw,--export=fast,--strip-all \
	    -o $@ $(filter %.cpp,$^)
$(BUILD)/newyear/index.html: $(BUILD)/newyear/show.wasm tools/newyear_web/index.html tools/newyear_web/pack.py kernel/assets/newyear.bin kernel/assets/newyear.mp3
	python3 tools/newyear_web/pack.py $< $@

.PHONY: newyear-qr
newyear-qr: newyear-web
	python3 tools/newyear_web/share.py $(BUILD)/newyear/index.html "$(NY_HOST)"
