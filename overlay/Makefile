# SPDX-License-Identifier: MIT
DEVKITPRO       ?= /opt/devkitpro
LIBOUNCE        ?= $(DEVKITPRO)/libounce
KAIHEN_DIR      ?= ../../libokaihen
KAIHEN_INCLUDE  ?= $(KAIHEN_DIR)/include
DRAKO3D_DIR     ?= ../third_party/drako3d
IMGUI_DIR       ?= ../third_party/imgui
CORE_LIB        ?= ../core/build/libmangohud_core.a

include $(LIBOUNCE)/switch2_cpu.mk

PREFIX          := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CXX             := $(PREFIX)g++
ELF2NSO         := $(DEVKITPRO)/tools/bin/elf2nso
ELF2NRO         := $(DEVKITPRO)/tools/bin/elf2nro
NACPTOOL        := $(DEVKITPRO)/tools/bin/nacptool
OUT             := build

ARCH            := $(SWITCH2_CPU) -mtp=soft -fPIE
CXXFLAGS        := $(ARCH) -std=gnu++20 -O2 -Wall -Wextra -Werror \
                   -MMD -MP \
                   -Wno-missing-field-initializers -fno-exceptions -fno-rtti \
                   -ffunction-sections -fdata-sections \
                   -D__SWITCH__ -D__SWITCH2__ \
                   -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS \
                   -I$(KAIHEN_INCLUDE) -I$(LIBOUNCE)/include \
                   -I$(DRAKO3D_DIR)/include -I$(IMGUI_DIR) \
                   -I../common -I../core/include -Isource

.PHONY: all plugin overlay clean

all: plugin overlay

plugin: $(OUT)/libinject-plugin.nso
overlay: $(OUT)/libinject-manager.nro

$(OUT):
	mkdir -p $@

$(OUT)/switch.specs: $(LIBOUNCE)/switch.specs | $(OUT)
	sed 's|%:getenv(DEVKITPRO /lib\(nx\|ounce\)/switch.ld)|$(abspath $(LIBOUNCE))/switch.ld|' $< > $@

$(OUT)/%.o: source/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/%.o: source/%.S shaders/imgui_vsh.dksh shaders/imgui_fsh.dksh ../hook/deploy/subsdk9 | $(OUT)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

# 1. Resident kaiHEN telemetry/config/sys_control plugin (/kaihen/plugins/libinject-plugin.nso)
#    (Global VI2 overlay & ovlloader now live in kaiHEN's built-in "kaihen-overlay" daemon.)
$(OUT)/libinject-plugin.elf: $(OUT)/plugin_main.o $(OUT)/sys_control.o $(OUT)/telemetry.o ../core/build/mangohud_stats.o $(OUT)/switch.specs
	$(CXX) $(ARCH) -specs=$(OUT)/switch.specs -Wl,--gc-sections \
	    $(OUT)/plugin_main.o $(OUT)/sys_control.o $(OUT)/telemetry.o ../core/build/mangohud_stats.o \
	    -L$(KAIHEN_DIR)/build -lkaihen_plugin \
	    -L$(LIBOUNCE)/lib -lounce_core -lm -o $@

$(OUT)/libinject-plugin.nso: $(OUT)/libinject-plugin.elf
	$(ELF2NSO) $< $@

# 2. Switch 2 drako3d Dear ImGui libinject Overlay Manager NRO
$(OUT)/libinject-manager.elf: $(OUT)/overlay_main.o $(OUT)/drako_imgui.o $(OUT)/game_picker.o $(OUT)/embedded_assets.o $(CORE_LIB) $(OUT)/switch.specs
	$(CXX) $(ARCH) -specs=$(OUT)/switch.specs -Wl,--gc-sections \
	    $(OUT)/overlay_main.o $(OUT)/drako_imgui.o $(OUT)/game_picker.o $(OUT)/embedded_assets.o $(CORE_LIB) \
	    -L$(DRAKO3D_DIR)/lib -ldrako3d \
	    -L$(LIBOUNCE)/lib -lounce -lm -o $@

$(OUT)/libinject-manager.nacp: | $(OUT)
	$(NACPTOOL) --create "libinject Manager" "libinject" "0.2.0" $@

$(OUT)/libinject-manager.nro: $(OUT)/libinject-manager.elf $(OUT)/libinject-manager.nacp
	$(ELF2NRO) $< $@ --nacp=$(OUT)/libinject-manager.nacp

clean:
	rm -rf $(OUT)

-include $(wildcard $(OUT)/*.d)
