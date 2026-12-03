// SPDX-License-Identifier: MIT
// Embedded Switch 2 GA10F ImGui shaders (.dksh) and exlaunch-ounce subsdk9
// so mangohud-overlay.nro is 100% self-contained.
.section .rodata, "a"

.balign 256
.global g_embedded_vsh_dksh
.global g_embedded_vsh_dksh_end
g_embedded_vsh_dksh:
    .incbin "shaders/imgui_vsh.dksh"
g_embedded_vsh_dksh_end:

.balign 256
.global g_embedded_fsh_dksh
.global g_embedded_fsh_dksh_end
g_embedded_fsh_dksh:
    .incbin "shaders/imgui_fsh.dksh"
g_embedded_fsh_dksh_end:

.balign 16
.global g_embedded_subsdk9
.global g_embedded_subsdk9_end
g_embedded_subsdk9:
    .incbin "../hook/deploy/subsdk9"
g_embedded_subsdk9_end:
