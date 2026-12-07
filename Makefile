# SPDX-License-Identifier: MIT
# Top-level build for libinject (Switch 2):
#   core/build/libmangohud_core.a         Portable frame stats & Dear ImGui core
#   hook/deploy/subsdk9                   libinject in-game overlay host (NO MangoHud baked in)
#   modules/build/mangohud-overlay.nso    Standalone MangoHud example overlay (/kaihen/modules/)
#   modules/build/sample_mod.nso          Standalone Sample C example overlay (/kaihen/modules/)
#   overlay/build/libinject-plugin.nso    Resident kaiHEN telemetry/config helper plugin (/kaihen/plugins/)
#   overlay/build/libinject-manager.nro   drako3d Dear ImGui libinject Overlay Manager NRO
DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO

# Auto-detect libokaihen / libkaihen (works with both custom libokaihen and upstream kaiHEN)
ifneq ($(wildcard third_party/libokaihen/include/kaihen.h),)
KAIHEN_DIR ?= third_party/libokaihen
else ifneq ($(wildcard ../libokaihen/include/kaihen.h),)
KAIHEN_DIR ?= ../libokaihen
else
KAIHEN_DIR ?= ../civ7-fs-kaihen/kaihen/libkaihen
endif
KAIHEN_INCLUDE ?= $(KAIHEN_DIR)/include
KAIHEN_DIR_ABS     := $(abspath $(KAIHEN_DIR))
KAIHEN_INCLUDE_ABS := $(abspath $(KAIHEN_INCLUDE))
KAIHEN_SUBMAKE_ARGS := KAIHEN_DIR="$(KAIHEN_DIR_ABS)" KAIHEN_INCLUDE="$(KAIHEN_INCLUDE_ABS)"

.PHONY: all core hook modules overlay ovlloader test clean

all: core hook modules overlay ovlloader

core:
	$(MAKE) -C core

hook:
	$(MAKE) -C hook $(KAIHEN_SUBMAKE_ARGS)

modules:
	$(MAKE) -C modules

overlay: core hook
	$(MAKE) -C overlay $(KAIHEN_SUBMAKE_ARGS)

ovlloader:
	$(MAKE) -C ovlloader $(KAIHEN_SUBMAKE_ARGS)

test:
	$(MAKE) -C core test
	$(MAKE) -C ovlloader test

clean:
	$(MAKE) -C core clean
	$(MAKE) -C hook clean
	$(MAKE) -C modules clean
	$(MAKE) -C overlay clean
	$(MAKE) -C ovlloader clean
