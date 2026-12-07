# SPDX-License-Identifier: MIT
# Build for Switch 2 kaiHEN nx-ovlloader plugin (/kaihen/plugins/nx-ovlloader.nso)
# plus host unit tests for VirtualFramebuffer and Tegra block-linear deswizzling.
DEVKITPRO       ?= /opt/devkitpro
LIBOUNCE        ?= $(DEVKITPRO)/libounce
KAIHEN_DIR      ?= ../../libokaihen
KAIHEN_INCLUDE  ?= $(KAIHEN_DIR)/include

include $(LIBOUNCE)/switch2_cpu.mk

PREFIX          := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CXX             := $(PREFIX)g++
AS              := $(PREFIX)gcc
ELF2NSO         := $(DEVKITPRO)/tools/bin/elf2nso
OUT             := build

ARCH            := $(SWITCH2_CPU) -mtp=soft -fPIE
CXXFLAGS        := $(ARCH) -std=gnu++20 -O2 -Wall -Wextra -Werror \
                   -Wno-missing-field-initializers -fno-exceptions -fno-rtti \
                   -ffunction-sections -fdata-sections \
                   -D__SWITCH__ -D__SWITCH2__ \
                   -I$(KAIHEN_INCLUDE) -I$(LIBOUNCE)/include \
                   -I../common -Isource

OBJS            := $(OUT)/main.o $(OUT)/ovl_fb.o $(OUT)/ovl_loader.o \
                   $(OUT)/vi_nv_virt.o $(OUT)/deswizzle.o $(OUT)/trampoline.o

.PHONY: all test clean

all: $(OUT)/nx-ovlloader.nso

$(OUT):
	mkdir -p $@

$(OUT)/switch.specs: $(LIBOUNCE)/switch.specs | $(OUT)
	sed 's|%:getenv(DEVKITPRO /lib\(nx\|ounce\)/switch.ld)|$(abspath $(LIBOUNCE))/switch.ld|' $< > $@

$(OUT)/%.o: source/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/%.o: source/%.S | $(OUT)
	$(AS) $(ARCH) -c $< -o $@

$(OUT)/nx-ovlloader.elf: $(OBJS) $(OUT)/switch.specs
	$(CXX) $(ARCH) -specs=$(OUT)/switch.specs -Wl,--gc-sections \
	    $(OBJS) \
	    -L$(KAIHEN_DIR)/build -lkaihen_plugin \
	    -L$(LIBOUNCE)/lib -lounce_core -o $@

$(OUT)/nx-ovlloader.nso: $(OUT)/nx-ovlloader.elf
	$(ELF2NSO) $< $@

# Host unit tests (ASan + UBSan)
$(OUT)/ovlloader_test: tests/ovlloader_test.cpp source/ovl_fb.cpp source/deswizzle.cpp | $(OUT)
	g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -I../common -Isource $^ -o $@

test: $(OUT)/ovlloader_test
	$(OUT)/ovlloader_test

clean:
	rm -rf $(OUT)
