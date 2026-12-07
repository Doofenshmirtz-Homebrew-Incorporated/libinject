// SPDX-License-Identifier: ISC
// AArch64 NRO entrypoint trampoline for Switch 2 nx-ovlloader kaiHEN plugin.
//
// Unlike standalone nx-ovlloader (which owns the whole process stack and
// branches directly back to loadNro), the kaiHEN plugin runs overlays on a
// dedicated loader thread while IPC and SM-proxy threads stay alive.
//
// Signature:
//   int32_t ovlCallEntrypoint(u64 entries_ptr, u64 handle, u64 entrypoint);
//
// Saves callee-saved registers and SP into g_ovl_saved_sp so that even if the
// .ovl crt0 returns via saved_lr with a modified SP, control returns cleanly
// to the C++ loader loop with the .ovl's exit code in w0.

.section .bss
.align 4
g_ovl_saved_sp:
    .quad 0

.section .text.ovlCallEntrypoint, "ax", %progbits
.global ovlCallEntrypoint
.type   ovlCallEntrypoint, %function
.align 2

.cfi_startproc
ovlCallEntrypoint:
    // Save callee-saved registers x19-x30 (96 bytes, 16-byte aligned).
    stp  x29, x30, [sp, #-96]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]

    // Record SP so we can recover cleanly if the NRO's exit() unwinds weirdly.
    adrp x8, g_ovl_saved_sp
    mov  x9, sp
    str  x9, [x8, #:lo12:g_ovl_saved_sp]

    // Jump to NRO entrypoint: x0 = ConfigEntry*, x1 = -1 (main_thread_handle).
    blr  x2

    // Restore SP and callee-saved registers; preserve w0 (NRO exit result).
    adrp x8, g_ovl_saved_sp
    ldr  x9, [x8, #:lo12:g_ovl_saved_sp]
    mov  sp, x9

    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #96
    ret
.cfi_endproc
