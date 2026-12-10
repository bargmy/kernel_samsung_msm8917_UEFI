/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <stdint.h>
#include "J250fSdccTrace.h"

#define READ32(address) (*(const volatile uint32_t *)(uintptr_t)(address))
#define HC 0x07824900U
#define GCC_AHB 0x0184201CU
#define GCC_CFG 0x01842008U
#define PRESENT_LINE_LEVELS 0x01F00000U

/* Capture changes for twelve seconds after the active test is armed. The
   snapshot is best effort: Windows owns the registers and may clear status
   or issue another command between samples. */
void cpu1_trace_sdcc_commands(uint32_t tick, uint32_t hz)
{
    static const uint8_t offsets[] = {
        0x04, 0x08, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x24,
        0x28, 0x2C, 0x30, 0x34, 0x38, 0x54, 0x3C,
    };
    _Static_assert(sizeof(offsets) + 7 == J250F_SDCC_COMMAND_WORDS,
                   "Incorrect SDHCI trace record size");
    volatile uint32_t *log = (volatile uint32_t *)J250F_SDCC_COMMAND_BASE;
    static uint32_t next, started;
    uint32_t sample[J250F_SDCC_COMMAND_WORDS];
    uint32_t count = log[1];
    uint32_t i;
    int changed = count == 0;

    if ((int32_t)(tick - next) < 0 && log[0])
        return;
    next = tick + hz / 100000U;
    if (log[0] && (tick - started >= 12U * hz || log[3]))
        return;
    if (READ32(GCC_AHB) & (1U << 31))
        return;
    if (!log[0]) {
        started = tick;
        log[2] = hz;
        log[4] = READ32(HC + 0x40);
        log[5] = READ32(HC + 0x44);
        log[6] = READ32(GCC_CFG);
        log[7] = J250F_SDCC_COMMAND_WORDS;
        log[0] = J250F_SDCC_COMMAND_MAGIC;
    }

    /* No access to the data port at 0x20, and no MMIO writes. */
    uint32_t command = READ32(HC + 0x0C);
    for (i = 0; i < sizeof(offsets); ++i)
        sample[i + 1] = READ32(HC + offsets[i]);
    sample[16] = *(const volatile uint16_t *)(uintptr_t)(HC + 0x0C);
    sample[17] = READ32(HC + 0x100);
    sample[18] = READ32(HC + 0x10C);
    sample[19] = READ32(HC + 0x11C);
    sample[20] = READ32(0x07824078U);
    sample[21] = READ32(GCC_CFG);
    if (command != sample[3] || command != READ32(HC + 0x0C))
        return;

    volatile uint32_t *entry = log + J250F_SDCC_COMMAND_HEADER / 4
                              + count * J250F_SDCC_COMMAND_WORDS;
    if (count != 0) {
        volatile const uint32_t *previous = entry - J250F_SDCC_COMMAND_WORDS;
        for (i = 1; i < J250F_SDCC_COMMAND_WORDS; ++i) {
            uint32_t difference = previous[i] ^ sample[i];
            /* Command/data wire levels change throughout a transaction.
               Keep the raw levels in snapshots triggered by other fields. */
            if (i == 8)
                difference &= ~PRESENT_LINE_LEVELS;
            changed |= difference != 0;
        }
    }
    if (!changed)
        return;
    if (count >= J250F_SDCC_COMMAND_MAX) {
        log[3] = 1U;
        return;
    }

    entry[0] = tick;
    for (i = 1; i < J250F_SDCC_COMMAND_WORDS; ++i)
        entry[i] = sample[i];
    __asm__ volatile ("dsb sy" ::: "memory");
    log[1] = count + 1U;
}
