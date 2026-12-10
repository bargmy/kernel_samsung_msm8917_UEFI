/* SPDX-License-Identifier: GPL-2.0-only */
#include "j250f_emmc.h"
#include "j250f_board.h"
#include "J250fSdccTrace.h"

static void barrier(void *context)
{
    (void)context;
    __asm__ volatile ("dsb sy" ::: "memory");
}

static void delay_us(void *context, uint32_t us)
{
    uint32_t start, ignored, now;
    uint32_t ticks = *(const uint32_t *)context * us / 1000000U + 1U;
    __asm__ volatile ("mrrc p15, 0, %0, %1, c14" : "=r"(start), "=r"(ignored));
    do {
        __asm__ volatile ("mrrc p15, 0, %0, %1, c14" : "=r"(now), "=r"(ignored));
    } while (now - start < ticks);
}

static uint32_t read32(void *context, j250f_region region, uint32_t offset)
{
    (void)context;
    if (region == J250F_REGION_CORE && offset == 0xDCU)
        return *(volatile uint32_t *)(J250F_CORE_PHYS + offset);
    if (region == J250F_REGION_HC && offset == 0x10CU)
        return *(volatile uint32_t *)(J250F_HC_PHYS + offset);
    return 0;
}

static void write32(void *context, j250f_region region, uint32_t offset, uint32_t value)
{
    (void)context;
    if (region == J250F_REGION_CORE && (offset == 0xE4U || offset == 0xE8U))
        *(volatile uint32_t *)(J250F_CORE_PHYS + offset) = value;
    else if (region == J250F_REGION_HC && offset == 0x10CU)
        *(volatile uint32_t *)(J250F_HC_PHYS + offset) = value;
}

static uint32_t read_pin(void *context, uint32_t address)
{
    (void)context;
    return *(volatile uint32_t *)address;
}

static void write_pin(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    *(volatile uint32_t *)address = value;
}

static int set_pins(void *context, int active)
{
    j250f_board board = {
        .ctx = context, .reg_read32 = read_pin, .reg_write32 = write_pin,
        .barrier = barrier, .delay_us = delay_us,
    };
    return j250f_tlmm_sdcc1_pins(&board, active);
}

static int fixed_rails(void *context, int active, uint32_t vdd, uint32_t vqmmc)
{
    (void)context;
    (void)active;
    /* Arming is contingent on the live UEFI provider having confirmed
       the active votes. Logical BUS_OFF only parks the pins. Both voltage
       requests map to the same fixed 1.8 V rail on this board. */
    return *(volatile uint32_t *)J250F_SDCC_POWER_ARM != 1U ||
           vdd != J250F_VDD_UV || vqmmc != J250F_VQMMC_UV;
}

int cpu1_service_sdcc_power(uint32_t counter_hz)
{
    static j250f_emmc host = {
        .io = {
            .read32 = read32, .write32 = write32, .barrier = barrier,
            .delay_us = delay_us, .set_pins = set_pins, .set_rails = fixed_rails,
        },
        .rails_on = 1, .pins_active = 1,
    };
    host.context = &counter_hz;
    return j250f_service_power(&host);
}
