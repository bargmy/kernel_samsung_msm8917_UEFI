/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Copied to the firmware half of each ACPI parking page. PSCI supplies
 * its physical base in r0. No stack, absolute references or MMU required.
 */
.syntax unified
.arm
.section .rodata.J250fPark,"a",%progbits
.balign 4
.global J250fParkStart
.global J250fParkEnd
J250fParkStart:
    cpsid   if
    mrc     p15, 0, r1, c0, c0, 5
    ubfx    r2, r1, #0, #16
    str     r2, [r0, #0xf00]
    dsb     sy
    and     r1, r1, #0xff
1:
    ldr     r2, [r0]
    cmp     r2, r1
    bne     1b
    dmb     sy
    ldr     r2, [r0, #12]
    cmp     r2, #0
    bne     1b
    ldr     r3, [r0, #8]
    cmp     r3, #0
    beq     1b
    str     r2, [r0, #8]
    dsb     sy
    isb
    bx      r3
J250fParkEnd:
