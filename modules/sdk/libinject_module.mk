# SPDX-License-Identifier: MIT
# Reusable Makefile include for standalone Switch 2 libinject overlay modules.
#
# Usage in an external module's Makefile:
#
#   MODULE_NAME   := my_mod
#   SRCS          := my_mod.cpp
#   LIBINJECT_DIR := /path/to/mangohud-ounce
#   include $(LIBINJECT_DIR)/modules/sdk/libinject_module.mk
#
# Produces build/$(MODULE_NAME).nso (~8-15 KiB freestanding NSO).
# Deploy to sdmc:/kaihen/modules/$(MODULE_NAME).nso.

ifndef MODULE_NAME
$(error MODULE_NAME must be set before including libinject_module.mk)
endif
ifndef SRCS
$(error SRCS must be set before including libinject_module.mk)
endif

LIBINJECT_DIR ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
LIBINJECT_SDK := $(LIBINJECT_DIR)/modules/sdk
LIBINJECT_INC := $(LIBINJECT_DIR)/include

DEVKITPRO ?= /opt/devkitpro
LIBOUNCE  ?= $(DEVKITPRO)/libounce
include $(LIBOUNCE)/switch2_cpu.mk

PREFIX  := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
ELF2NSO := $(DEVKITPRO)/tools/bin/elf2nso
OUT     ?= build

ARCH     := $(SWITCH2_CPU) -mtp=soft -fPIC
COMMON   := $(ARCH) -O2 -Wall -Wextra -Werror -fvisibility=hidden \
            -ffunction-sections -fdata-sections -fno-stack-protector \
            -I$(LIBINJECT_INC) -DLIBINJECT_STANDALONE_MODULE=1 $(EXTRA_INCLUDES)
CFLAGS   := $(COMMON) -std=gnu11 $(EXTRA_CFLAGS)
CXXFLAGS := $(COMMON) -std=gnu++20 -fno-exceptions -fno-rtti $(EXTRA_CXXFLAGS)
LDFLAGS  := $(ARCH) -nostdlib -shared -Wl,-T,$(LIBINJECT_SDK)/module.ld \
            -Wl,--gc-sections -Wl,-z,text -Wl,--build-id=sha1 -Wl,--hash-style=sysv \
            -Wl,-init=libinjectModuleInit -Wl,-Bsymbolic -Wl,--exclude-libs=ALL

SDK_OBJS := $(OUT)/sdk_crt0.o $(OUT)/sdk_module_entry.o
MOD_OBJS := $(patsubst %.c,$(OUT)/%.o,$(patsubst %.cpp,$(OUT)/%.o,$(notdir $(SRCS))))
VPATH    := $(sort $(dir $(SRCS)))

.PHONY: all clean

all: $(OUT)/$(MODULE_NAME).nso

$(OUT):
	mkdir -p $@

$(OUT)/sdk_crt0.o: $(LIBINJECT_SDK)/crt0.s | $(OUT)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

$(OUT)/sdk_module_entry.o: $(LIBINJECT_SDK)/module_entry.c $(LIBINJECT_INC)/libinject.h $(LIBINJECT_INC)/ounce_overlay.h | $(OUT)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(OUT)/%.o: %.c $(LIBINJECT_INC)/libinject.h $(LIBINJECT_INC)/ounce_overlay.h | $(OUT)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(OUT)/%.o: %.cpp $(LIBINJECT_INC)/libinject.h $(LIBINJECT_INC)/ounce_overlay.h | $(OUT)
	$(PREFIX)g++ $(CXXFLAGS) -c $< -o $@

$(OUT)/$(MODULE_NAME).elf: $(SDK_OBJS) $(MOD_OBJS) $(LIBINJECT_SDK)/module.ld
	$(PREFIX)gcc $(LDFLAGS) $(SDK_OBJS) $(MOD_OBJS) -lgcc -o $@

$(OUT)/$(MODULE_NAME).nso: $(OUT)/$(MODULE_NAME).elf
	$(ELF2NSO) $< $@

clean:
	rm -rf $(OUT)
