# SPDX-License-Identifier: MIT
DEVKITPRO ?= /opt/devkitpro
LIBOUNCE  ?= $(DEVKITPRO)/libounce
include $(LIBOUNCE)/switch2_cpu.mk

PREFIX    := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CXX       := $(PREFIX)g++
AR        := $(PREFIX)ar
HOST_CXX  ?= g++

IMGUI_DIR := ../third_party/imgui
OUT       := build

CXXFLAGS  := $(SWITCH2_CPU) -mtp=soft -fPIC -std=gnu++20 -O2 -Wall -Wextra -Werror \
             -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections \
             -D__SWITCH__ -D__SWITCH2__ -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS \
             -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS \
             -Iinclude -I../common -I$(IMGUI_DIR)

CORE_SRCS := source/mangohud_config.cpp source/mangohud_stats.cpp source/mangohud_hud.cpp
IMGUI_SRCS := $(IMGUI_DIR)/imgui.cpp $(IMGUI_DIR)/imgui_draw.cpp \
              $(IMGUI_DIR)/imgui_tables.cpp $(IMGUI_DIR)/imgui_widgets.cpp

CORE_OBJS := $(patsubst source/%.cpp,$(OUT)/%.o,$(CORE_SRCS))
IMGUI_OBJS := $(patsubst $(IMGUI_DIR)/%.cpp,$(OUT)/imgui/%.o,$(IMGUI_SRCS))

.PHONY: all clean test

all: $(OUT)/libmangohud_core.a

$(OUT) $(OUT)/imgui:
	mkdir -p $@

$(OUT)/%.o: source/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/imgui/%.o: $(IMGUI_DIR)/%.cpp | $(OUT)/imgui
	$(CXX) $(CXXFLAGS) -Wno-unused-parameter -c $< -o $@

$(OUT)/libmangohud_core.a: $(CORE_OBJS) $(IMGUI_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

HOST_CC   ?= gcc

test: | $(OUT)
	$(HOST_CXX) -std=gnu++20 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -Iinclude -I../common source/mangohud_config.cpp source/mangohud_stats.cpp \
	    tests/core_test.cpp -o $(OUT)/core_test
	$(OUT)/core_test
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -I../include -c ../examples/sample_mod/sample_mod.c -o $(OUT)/sample_mod_host.o
	$(HOST_CXX) -std=gnu++20 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS \
	    -I../include -I../common -I$(IMGUI_DIR) -I../hook/source/program \
	    ../hook/source/program/overlay_host.cpp \
	    ../hook/source/program/builtin_mods.cpp \
	    ../hook/source/modules/mangohud_mod.cpp \
	    $(IMGUI_SRCS) $(OUT)/sample_mod_host.o \
	    tests/test_overlay_api.cpp -o $(OUT)/test_overlay_api
	$(OUT)/test_overlay_api

clean:
	rm -rf $(OUT)
