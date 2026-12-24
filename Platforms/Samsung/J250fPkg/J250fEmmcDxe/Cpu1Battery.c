/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <stdint.h>

/* Keep these words in sync with J250fBattery.asl. */
#define BATTERY_STATE 0xD8007008U
#define BATTERY_RATE  0xD800700CU
#define BATTERY_SEQ   0xD8007010U
#define BATTERY_VALID (1U << 31)
#define AC_VALID      (1U << 30)
#define AC_ONLINE     (1U << 29)

#define TLMM_BASE 0x01000000U
#define GPIO_OUTPUT_ENABLE (1U << 9)

static volatile uint32_t *gpio(unsigned pin)
{
    return (volatile uint32_t *)(uintptr_t)(TLMM_BASE + pin * 0x1000U);
}

typedef struct {
    volatile uint32_t *Sda;
    volatile uint32_t *Scl;
    uint32_t Delay;
} BUS;

static uint32_t ticks(void)
{
    uint32_t low, high;
    __asm__ volatile("mrrc p15, 0, %0, %1, c14" : "=r"(low), "=r"(high));
    return low;
}

static void wait(const BUS *bus)
{
    uint32_t start = ticks();
    while (ticks() - start < bus->Delay) {}
}

static void line(volatile uint32_t *pin, int high)
{
    if (high)
        pin[0] &= ~GPIO_OUTPUT_ENABLE;
    else {
        pin[1] &= ~2U;
        pin[0] |= GPIO_OUTPUT_ENABLE;
    }
}

static int clock_high(const BUS *bus)
{
    line(bus->Scl, 1);
    for (unsigned attempt = 0; attempt < 20; ++attempt) {
        wait(bus);
        if (bus->Scl[1] & 1U)
            return 1;
    }
    return 0;
}

static int start(const BUS *bus)
{
    line(bus->Sda, 1);
    wait(bus);
    if (!clock_high(bus) || !(bus->Sda[1] & 1U))
        return 0;
    line(bus->Sda, 0);
    wait(bus);
    line(bus->Scl, 0);
    return 1;
}

static int write_byte(const BUS *bus, unsigned value)
{
    for (unsigned mask = 0x80; mask; mask >>= 1) {
        line(bus->Sda, value & mask);
        wait(bus);
        if (!clock_high(bus))
            return 0;
        line(bus->Scl, 0);
    }
    line(bus->Sda, 1);
    wait(bus);
    int ok = clock_high(bus) && !(bus->Sda[1] & 1U);
    line(bus->Scl, 0);
    return ok;
}

static int read_byte(const BUS *bus, int ack, uint32_t *result)
{
    uint32_t value = 0;
    line(bus->Sda, 1);
    for (unsigned bit = 0; bit < 8; ++bit) {
        wait(bus);
        if (!clock_high(bus))
            return 0;
        value = (value << 1) | (bus->Sda[1] & 1U);
        line(bus->Scl, 0);
    }
    line(bus->Sda, !ack);
    wait(bus);
    int ok = clock_high(bus);
    line(bus->Scl, 0);
    *result = value;
    return ok;
}

static int transfer(const BUS *bus, unsigned address, unsigned reg,
                    int word, uint32_t *result)
{
    uint32_t sda = bus->Sda[0], scl = bus->Scl[0];
    uint32_t sda_out = bus->Sda[1] & 2U, scl_out = bus->Scl[1] & 2U;
    bus->Sda[0] = (sda & ~0x3FFU) | 3U;
    bus->Scl[0] = (scl & ~0x3FFU) | 3U;
    uint32_t first = 0, second = 0;
    int ok = start(bus) && write_byte(bus, address << 1) &&
             write_byte(bus, reg);
    if (word < 0)
        ok = ok && write_byte(bus, *result & 255) && write_byte(bus, *result >> 8);
    else
        ok = ok && start(bus) && write_byte(bus, (address << 1) | 1U) &&
             read_byte(bus, word, &first) && (!word || read_byte(bus, 0, &second));

    line(bus->Scl, 0);
    line(bus->Sda, 0);
    wait(bus);
    ok = clock_high(bus) && ok;
    line(bus->Sda, 1);
    wait(bus);
    bus->Sda[1] = sda_out;
    bus->Scl[1] = scl_out;
    bus->Sda[0] = sda;
    bus->Scl[0] = scl;
    if (ok && word >= 0)
        *result = first | (second << 8);
    return ok;
}

static int fg_read(const BUS *bus, unsigned reg, uint32_t *v)
{
    return transfer(bus, 0x71, reg, 1, v);
}

static int fg_write(const BUS *bus, unsigned reg, uint32_t v)
{
    return transfer(bus, 0x71, reg, -1, &v);
}

#include "Sm5703Gauge.h"

int cpu1_sample_battery(uint32_t frequency)
{
    static Gauge fg;
    volatile uint32_t *state_reg = (volatile uint32_t *)(uintptr_t)BATTERY_STATE;
    volatile uint32_t *rate_reg = (volatile uint32_t *)(uintptr_t)BATTERY_RATE;
    volatile uint32_t *sequence = (volatile uint32_t *)(uintptr_t)BATTERY_SEQ;
    uint32_t delay = frequency / 200000U;
    BUS gauge = {gpio(6), gpio(7), delay};
    BUS charger = {gpio(18), gpio(19), delay};
    uint32_t soc, voltage, current, vbus, mode;
    uint32_t state = 0, rate = UINT32_MAX;
    if (fg.step) return gauge_service(&fg, &gauge, 0);
    if (transfer(&charger, 0x49, 0x6B, 0, &vbus) &&
        transfer(&charger, 0x49, 0x0C, 0, &mode) &&
        vbus != 0xFF && mode != 0xFF) {
        state |= AC_VALID;
        /* In boost mode the phone itself is driving VBUS. */
        if ((vbus & 0x20U) && (mode & 7U) != 7U)
            state |= AC_ONLINE;
    }

    if (fg_read(&gauge, 0x05, &soc) &&
        fg_read(&gauge, 0x07, &voltage)) {
        uint32_t permille = soc * 10U >> 8;
        uint32_t millivolts = ((voltage & 0x7FFU) * 1000U) >> 8;
        if (permille <= 1100U && millivolts >= 2500U && millivolts <= 4700U) {
            if (permille > 1000U)
                permille = 1000U;
            state |= BATTERY_VALID | (millivolts << 10) | permille;
            if (fg_read(&gauge, 0x08, &current) && current != 0xFFFFU) {
                uint32_t milliamps = ((current & 0x7FFU) * 1000U) >> 8;
                if (milliamps != 0) {
                    if (current & 0x8000U) {
                        state |= 1U << 23;
                        rate = millivolts * milliamps / 1000U;
                    } else if (state & AC_ONLINE) {
                        state |= 2U << 23;
                        rate = millivolts * milliamps / 1000U;
                    }
                }
            }
        }
    }
    uint32_t next = *sequence + 2U;
    *sequence = next - 1U;
    __asm__ volatile("dsb sy" ::: "memory");
    *rate_reg = rate;
    *state_reg = state;
    __asm__ volatile("dsb sy" ::: "memory");
    *sequence = next;
    int busy = gauge_service(&fg, &gauge, (state & (2U << 23)) && rate > 120);
    volatile uint32_t *diag = (volatile uint32_t *)0xD8007014U;
    diag[0] = fg.control << 16 | fg.status;
    diag[1] = (fg.failures << 24) | (fg.step << 16) | ((state & BATTERY_VALID) ? soc : 0xffff);
    return busy;
}
