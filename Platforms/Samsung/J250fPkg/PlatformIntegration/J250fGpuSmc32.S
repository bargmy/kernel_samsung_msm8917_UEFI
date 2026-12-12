/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Original AArch32 SMC shim. Capture all eight argument/result registers so
 * the bounded C retry path can resume a secure-world continuation exactly.
 * AAPCS callee-saved registers and 8-byte stack alignment are preserved.
 */
.syntax unified
.arch armv7-a
.arch_extension sec
.arm
.text
.align 2
.global J250fGpuSmc32
.type J250fGpuSmc32, %function
J250fGpuSmc32:
    push {r4-r11,lr}
    sub sp,sp,#4
    str r0,[sp]
    ldm r0,{r0-r7}
    dsb sy
    smc #0
    ldr r8,[sp]
    stm r8,{r0-r7}
    dsb sy
    add sp,sp,#4
    pop {r4-r11,pc}
.size J250fGpuSmc32, .-J250fGpuSmc32
.section .note.GNU-stack,"",%progbits
