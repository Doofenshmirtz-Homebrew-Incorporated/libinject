// SPDX-License-Identifier: MIT
// Switch 2 / Switch 1 subsdk module startup for standalone libinject overlays.
// Loaded by Horizon rtld via kaiHEN LayeredFS (/kaihen/modules/*.nso).
// rtld relocates the module, binds weak libinjectGetApi from libinject's
// subsdk9, and invokes DT_INIT (libinjectModuleInit).

.section ".text.crt0", "ax"
.global __module_start
.hidden __module_start
__module_start:
    b __module_entry
    .word __nx_mod0 - __module_start

// Switch 2 nn::ro::detail::FindModuleHeader requires the first word to be
// 0, 0xEA000000, or 0x14000002 (b +8) for headerless MOD0 modules.
__module_entry:
.if __module_entry - __module_start != 8
.error "__module_entry must follow the MOD0 offset"
.endif
    b .

.section ".rodata.mod0", "a"
.align 2
__nx_mod0:
    .ascii "MOD0"
    .word __dynamic_start__ - __nx_mod0
    .word __bss_start__ - __nx_mod0
    .word __bss_end__ - __nx_mod0
    .word __eh_frame_hdr_start__ - __nx_mod0
    .word __eh_frame_hdr_end__ - __nx_mod0
    .word libinjectModuleObject - __nx_mod0
