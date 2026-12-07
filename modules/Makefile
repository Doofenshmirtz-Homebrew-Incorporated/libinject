# SPDX-License-Identifier: MIT
# Standalone drop-in overlay modules for libinject (/kaihen/modules/*.nso).
# Each module compiles freestanding (-nostdlib) into a tiny (~8-12 KiB) Switch 2
# NSO importing ONLY weak libinjectGetApi from libinject's subsdk9.
DEVKITPRO ?= /opt/devkitpro
LIBOUNCE  ?= $(DEVKITPRO)/libounce
include $(LIBOUNCE)/switch2_cpu.mk

PREFIX  := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
ELF2NSO := $(DEVKITPRO)/tools/bin/elf2nso
OUT     := build

ARCH    := $(SWITCH2_CPU) -mtp=soft -fPIC
COMMON  := $(ARCH) -O2 -Wall -Wextra -Werror -fvisibility=hidden \
           -ffunction-sections -fdata-sections -fno-stack-protector \
           -I../include -DLIBINJECT_STANDALONE_MODULE=1
CFLAGS  := $(COMMON) -std=gnu11
CXXFLAGS:= $(COMMON) -std=gnu++20 -fno-exceptions -fno-rtti
LDFLAGS := $(ARCH) -nostdlib -shared -Wl,-T,sdk/module.ld -Wl,--gc-sections \
           -Wl,-z,text -Wl,--build-id=sha1 -Wl,--hash-style=sysv \
           -Wl,-init=libinjectModuleInit -Wl,-Bsymbolic -Wl,--exclude-libs=ALL

SDK_OBJS := $(OUT)/crt0.o $(OUT)/module_entry.o

.PHONY: all clean

all: $(OUT)/mangohud-overlay.nso $(OUT)/sample_mod.nso $(OUT)/cheatengine.nso

$(OUT):
	mkdir -p $@

$(OUT)/crt0.o: sdk/crt0.s | $(OUT)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

$(OUT)/module_entry.o: sdk/module_entry.c ../include/libinject.h ../include/ounce_overlay.h | $(OUT)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

# --- Example Overlay 1: MangoHud ---
$(OUT)/mangohud_mod.o: mangohud/mangohud_mod.cpp mangohud/mangohud_mod.hpp ../include/libinject.h | $(OUT)
	$(PREFIX)g++ $(CXXFLAGS) -c $< -o $@

$(OUT)/mangohud-overlay.elf: $(SDK_OBJS) $(OUT)/mangohud_mod.o sdk/module.ld
	$(PREFIX)gcc $(LDFLAGS) $(SDK_OBJS) $(OUT)/mangohud_mod.o -lgcc -o $@

$(OUT)/mangohud-overlay.nso: $(OUT)/mangohud-overlay.elf
	$(ELF2NSO) $< $@

# --- Example Overlay 2: Sample C Mod ---
$(OUT)/sample_mod.o: ../examples/sample_mod/sample_mod.c ../include/libinject.h | $(OUT)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(OUT)/sample_mod.elf: $(SDK_OBJS) $(OUT)/sample_mod.o sdk/module.ld
	$(PREFIX)gcc $(LDFLAGS) $(SDK_OBJS) $(OUT)/sample_mod.o -lgcc -o $@

$(OUT)/sample_mod.nso: $(OUT)/sample_mod.elf
	$(ELF2NSO) $< $@

# --- Cheat Engine: in-game memory viewer/editor ---
$(OUT)/cheatengine_mod.o: cheatengine/cheatengine_mod.cpp ../include/libinject.h ../include/ounce_overlay.h | $(OUT)
	$(PREFIX)g++ $(CXXFLAGS) -c $< -o $@

$(OUT)/cheatengine.elf: $(SDK_OBJS) $(OUT)/cheatengine_mod.o sdk/module.ld
	$(PREFIX)gcc $(LDFLAGS) $(SDK_OBJS) $(OUT)/cheatengine_mod.o -lgcc -o $@

$(OUT)/cheatengine.nso: $(OUT)/cheatengine.elf
	$(ELF2NSO) $< $@

clean:
	rm -rf $(OUT)
