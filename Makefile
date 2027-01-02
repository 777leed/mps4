# Cinnamonroll - a Crunchyroll-inspired local video player for the PS4
# (FFmpeg + OpenOrbis toolchain)
#
#   make          build IV0000-CINN00001_00-CINNAMONROLL0000.pkg
#   make host     build the PC test binary:  build/player_host <file> [seconds]
#   make clean
#
# See README.md and docs/building.md for how to set up the toolchain and FFmpeg.

TITLE       := cinnamon
VERSION     := 0.64
APP_VERSION := 0.6.4
TITLE_ID    := CINN00001
CONTENT_ID  := IV0000-$(TITLE_ID)_00-CINNAMONROLL0000

# Everything the build needs lives under one folder (override: make PS4TC=/path).
PS4TC       ?= $(abspath ../PS4-Toolchain)
OO_PS4_TOOLCHAIN ?= $(PS4TC)/OpenOrbis/PS4Toolchain
TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
export OO_PS4_TOOLCHAIN
FFMPEG      ?= $(PS4TC)/ffmpeg-ps4
FFMPEG_HOST ?= $(PS4TC)/ffmpeg-host
DAV1D       ?= $(PS4TC)/dav1d-ps4
LD          := $(or $(shell command -v ld.lld),$(PS4TC)/lld/usr/lib/llvm-18/bin/ld.lld)
CC          := clang
TOOLS       := $(TOOLCHAIN)/bin/linux

# PkgTool.Core is an old .NET build that needs libssl 1.1; SSL11 points at an
# unpacked copy (see README). Harmless if the folder does not exist.
SSL11       ?= $(PS4TC)/libssl11/usr/lib/x86_64-linux-gnu
PKGTOOL     := DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 LD_LIBRARY_PATH=$(SSL11) $(TOOLS)/PkgTool.Core

FFLIBS      := -lavformat -lavcodec -lswscale -lswresample -lavutil
LIBS        := $(FFLIBS) -ldav1d -lm -lc -lkernel -lSceVideoOut -lSceAudioOut -lSceUserService -lScePad -lSceNet -lSceSsl -lSceHttp -lSceNetCtl -lSceImeDialog -lSceSysmodule
# The player engine is in player/ (shared upstream with PCMozi); src/ is the
# Cinnamonroll PS4 app: platform back end, file list and menu.
INCLUDES    := -Iplayer -Isrc -isystem player/third_party
DEFINES     := -DAPP_VERSION='"$(APP_VERSION)"' \
               -DFONT_UI_FILE='"player/fonts/NotoSans-Regular.ttf"' \
               -DFONT_SUB_FILE='"player/fonts/DejaVuSans-Bold.ttf"'
CFLAGS      := -DCINNAMON_PS4 --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -march=btver2 \
               -Wall -Wextra -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include -I$(FFMPEG)/include \
               $(INCLUDES) $(DEFINES)
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr \
               --wrap=pthread_create -L$(FFMPEG)/lib -L$(DAV1D)/lib -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

BUILD       := build
SRCS        := $(wildcard src/*.c)
PLAYER_SRCS := $(wildcard player/*.c)
HEADERS     := $(wildcard src/*.h player/*.h)
OBJS        := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS)) $(patsubst player/%.c,$(BUILD)/player_%.o,$(PLAYER_SRCS))

# System files every package needs. They are not kept in this repository;
# they are copied from the toolchain's samples on first build.
SAMPLE      := $(TOOLCHAIN)/samples/hello_world
# Linked into the program as they are: the menu's pictures (made by
# tools/mkuiart.py) and the two font files. Kept in the repository.
BLOBS       := src/uiart.bin $(wildcard player/fonts/*.ttf)
SYSFILES    := sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx

all: $(CONTENT_ID).pkg

$(CONTENT_ID).pkg: pkg.gp4
	$(PKGTOOL) pkg_build $< .

pkg.gp4: eboot.bin sce_sys/param.sfo sce_sys/icon0.png $(SYSFILES)
	$(TOOLS)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

$(SYSFILES): %: $(SAMPLE)/%
	mkdir -p $(dir $@)
	cp $< $@

sce_sys/param.sfo: Makefile
	$(PKGTOOL) sfo_new $@
	$(PKGTOOL) sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(PKGTOOL) sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	# 2 = Cross confirms in the system's dialogs (keyboard); with 0 it is Circle, and Cross cancels.
	$(PKGTOOL) sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 2
	$(PKGTOOL) sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(PKGTOOL) sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(PKGTOOL) sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(PKGTOOL) sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(PKGTOOL) sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(PKGTOOL) sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(PKGTOOL) sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS)
	$(LD) $(OBJS) -o $(BUILD)/player.elf $(LDFLAGS)
	$(TOOLS)/create-fself -in=$(BUILD)/player.elf -out=$(BUILD)/player.oelf --eboot "eboot.bin" --paid 0x3800000000000011

# Everything is rebuilt when a header, a linked-in file or this Makefile
# (the version number) changes.
$(BUILD)/%.o: src/%.c $(HEADERS) $(BLOBS) Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/player_%.o: player/%.c $(HEADERS) $(BLOBS) Makefile | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

# PC test build: the same program with a fake screen, sound device and
# controller (player/test/plat_null.c). Needs FFmpeg built for the PC too
# (run tools/build-ffmpeg.sh without FFMPEG_PS4_ONLY).
HOST_SRCS := $(filter-out src/plat_ps4.c src/update.c,$(SRCS)) $(PLAYER_SRCS) player/test/plat_null.c host/plat_host.c
host: $(BUILD)/player_host
$(BUILD)/player_host: $(HOST_SRCS) $(HEADERS) $(BLOBS) Makefile | $(BUILD)
	clang -O2 -g -Wall -Wextra -DPLAT_NULL_CONSOLE $(INCLUDES) $(DEFINES) \
	      -I$(FFMPEG_HOST)/include -o $@ $(HOST_SRCS) \
	      -L$(FFMPEG_HOST)/lib $(FFLIBS) -ldav1d -lm -lpthread

clean:
	rm -rf $(BUILD) *.pkg pkg.gp4 eboot.bin sce_sys/param.sfo

.PHONY: all host clean
