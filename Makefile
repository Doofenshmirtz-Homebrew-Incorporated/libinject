# SPDX-License-Identifier: MIT
# Top-level build for mangohud-ounce (Switch 2):
#   core/build/libmangohud_core.a       Portable MangoHud config, frametime/1%-low stats & ImGui HUD
#   hook/hook.nso                       exlaunch-ounce subsdk9 Present hook (NVN2 / NVN1 / Vulkan)
#   overlay/build/mangohud.nso          kaiHEN resident plugin (/kaihen/plugins/mangohud.nso)
#   overlay/build/mangohud-overlay.nro  drako3d (GA10F) Dear ImGui MangoHud overlay NRO
DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO

.PHONY: all core hook overlay test clean

all: core hook overlay

core:
	$(MAKE) -C core

hook:
	$(MAKE) -C hook

overlay: core hook
	$(MAKE) -C overlay

test:
	$(MAKE) -C core test

clean:
	$(MAKE) -C core clean
	$(MAKE) -C hook clean
	$(MAKE) -C overlay clean
