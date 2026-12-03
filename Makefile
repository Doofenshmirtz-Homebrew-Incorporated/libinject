# SPDX-License-Identifier: MIT
# Top-level build for libinject (Switch 2):
#   core/build/libmangohud_core.a         Portable frame stats & Dear ImGui core
#   hook/deploy/subsdk9                   libinject in-game overlay host (NO MangoHud baked in)
#   modules/build/mangohud.nso            Standalone MangoHud example overlay (/kaihen/modules/)
#   modules/build/sample_mod.nso          Standalone Sample C example overlay (/kaihen/modules/)
#   overlay/build/mangohud.nso            Optional kaiHEN resident telemetry/config helper plugin
#   overlay/build/libinject-manager.nro   drako3d Dear ImGui libinject Overlay Manager NRO
DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO

.PHONY: all core hook modules overlay test clean

all: core hook modules overlay

core:
	$(MAKE) -C core

hook:
	$(MAKE) -C hook

modules:
	$(MAKE) -C modules

overlay: core hook
	$(MAKE) -C overlay

test:
	$(MAKE) -C core test

clean:
	$(MAKE) -C core clean
	$(MAKE) -C hook clean
	$(MAKE) -C modules clean
	$(MAKE) -C overlay clean
