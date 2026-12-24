/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* J2Y18LTE r04, battery0 profile v3. Only the fuel gauge at 0x71. */
#ifndef J250F_SM5703_GAUGE_H
#define J250F_SM5703_GAUGE_H

typedef struct {
    uint32_t status, control, iocv;
    unsigned step, pending, failures, retries, attempts;
} Gauge;

/* Discard a high and low outlier from each hardware voltage history. */
static int gauge_average(const BUS *bus, unsigned base, unsigned count,
                         uint32_t *average, uint32_t *spread)
{
    uint32_t lo = 65535, hi = 0, sum = 0, v;
    for (unsigned i = 0; i < count; ++i) {
        if (!fg_read(bus, base + i, &v) || v < 0x1400 || v > 0x2400)
            return 0;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        sum += v;
    }
    *average = (sum - lo - hi) / (count - 2);
    *spread = hi - lo;
    return 1;
}

static int gauge_iocv(const BUS *bus, uint32_t *out)
{
    uint32_t idx, l, s, spread, unused;
    if (!gauge_average(bus, 0x30, 8, &l, &spread) ||
        !fg_read(bus, 0x2f, &idx) || idx == 0xffff)
        return 0;
    *out = l;
    if ((idx & 0x30) == 0x30) {
        if (!gauge_average(bus, 0x40, 4, &s, &unused)) return 0;
        if ((l > s ? l - s : s - l) <= 0x29 || spread >= 0xcc)
            *out = s;
    }
    return 1;
}

static int gauge_checked(const BUS *bus, unsigned reg, unsigned value)
{
    uint32_t actual;
    return fg_write(bus, reg, value) && fg_read(bus, reg, &actual) && actual == value;
}

/* Advance at most one table word per call, at least 10 ms after the
 * previous write. Keep CPU1 available for USB and display service. */
static int gauge_service(Gauge *g, const BUS *bus, int charging)
{
    static const uint16_t voltage[] = {
        0x1400,0x1b85,0x1ca4,0x1d62,0x1d79,0x1d91,0x1ded,0x1e28,
        0x1ebe,0x1ebe,0x1f2b,0x1fd6,0x2060,0x20b4,0x21df,0x2400
    };
    /* Samsung's long-life step 0 uses Qmax + Qmax/1000 for the last word. */
    static const uint16_t charge[] = {
        0,0x2f,0x7a,0xe4,0x11a,0x2a9,0x3b3,0x543,
        0xafb,0xafb,0xc05,0xf24,0x102e,0x1138,0x1407,0x140c
    };
    static const uint16_t setup[][2] = {
        {0x13,0x370f},{0x20,0x749},{0x21,0x580},{0x22,0x371},
        {0x23,1},{0x24,0x1ae},{0x1a,0x3506},{0x13,0x370f}
    };
    static const uint16_t finish[][2] = {
        {0x25,0x47a},{0x26,0x3800},{0x27,0x7a},{0x1b,0x403},
        {0x1c,4},{0x2b,0x8095},{0x2c,0x7a85},{0x12,5},
        {0x01,0xe468},{0x13,0x000f}
    };
    uint32_t id, value, temp;
    if (g->step == 0) {
        if (!fg_read(bus, 0, &id) || id != 0x0a ||
            !fg_read(bus, 0x10, &g->status) || g->status == 0xffff ||
            !fg_read(bus, 1, &g->control)) {
            g->pending = 0;
            return 0;
        }
        if ((g->status & 255) == 7) {
            g->pending = 0;
            if ((g->control & 0xe0e0) != 0xe060 ||
                !fg_read(bus, 0x13, &value) || value != 15) return 0;
            /* Keep an initialized profile, including its age-dependent tables.
             * Use only gauge temperature, never invent a pack thermistor value. */
            if (g->failures < 2 && fg_read(bus, 9, &temp) && temp <= 0x3c00 &&
                fg_read(bus, 0x2c, &value) && (value & 255) == 0x85) {
                int offset = (25 - (int)(temp >> 8)) / 10 + (charging ? 3 : 0);
                unsigned cal = 0x7a85 + offset * 256;
                if (cal != value && !gauge_checked(bus, 0x2c, cal)) ++g->failures;
            }
            return 0;
        }
        /* Don't reset a live gauge because SOC is steady. Require two
         * consecutive samples with the actual reset control signature. */
        if (g->control != 0x2008 || g->failures >= 2 || g->attempts >= 2) {
            g->pending = 0;
            return 0;
        }
        if (!g->pending) {
            g->pending = 1;
            return 0;
        }
        if (!gauge_iocv(bus, &g->iocv)) return 0;
        ++g->attempts;
        g->pending = 0;
        g->step = 1;
    }
    unsigned i = g->step - 1;
    if (i < 8) {
        if (!gauge_checked(bus, setup[i][0], setup[i][1])) goto fail;
    } else if (i < 56) {
        unsigned word = i - 8;
        unsigned reg = 0xa0 + word;
        unsigned data = (word < 32 ? voltage : charge)[word & 15];
        if (!g->pending) {
            if (!fg_write(bus, reg, data)) goto fail;
            g->pending = 1;
            return 1;
        }
        g->pending = 0;
        if (!fg_read(bus, reg, &value) || value != data) {
            if (!g->retries++) return 1;
            goto fail;
        }
        g->retries = 0;
    } else if (i < 56 + sizeof(finish)/sizeof(finish[0])) {
        if (!gauge_checked(bus, finish[i-56][0], finish[i-56][1])) goto fail;
    } else if (i == 56 + sizeof(finish)/sizeof(finish[0])) {
        if (!fg_write(bus, 0x2e, g->iocv)) goto fail;
        ++g->step;
        return 0; /* Allow a normal one-second sample interval to settle. */
    } else {
        if (!fg_read(bus, 0x10, &g->status) || (g->status & 255) != 7 ||
            !fg_read(bus, 1, &g->control) || (g->control & 0xe0e0) != 0xe060)
            ++g->failures;
        g->step = 0;
        return 0;
    }
    ++g->step;
    return 1;
fail:
    if (!gauge_checked(bus, 0x13, 15) && !gauge_checked(bus, 0x13, 15))
        g->failures = 2;
    ++g->failures;
    g->step = g->pending = g->retries = 0;
    return 0;
}
#endif
