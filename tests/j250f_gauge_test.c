#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint32_t reg[256];
    unsigned writes, fail_reg, corrupt, stuck;
} BUS;

static int fg_read(const BUS *bus, unsigned reg, uint32_t *value)
{
    *value = bus->reg[reg];
    if (reg == bus->corrupt && reg >= 0xa0) *value ^= 1;
    return 1;
}

static int fg_write(const BUS *bus, unsigned reg, uint32_t value)
{
    BUS *b = (BUS *)bus;
    ++b->writes;
    if (reg == b->fail_reg) return 0;
    if (reg >= 0xa0) assert(b->reg[0x13] == 0x370f);
    if (reg == 0x2e) {
        assert(b->reg[0x13] == 15);
        if (!b->stuck) b->reg[0x10] = 7;
    }
    b->reg[reg] = value;
    return 1;
}
#include "Sm5703Gauge.h"

static BUS reset_gauge(void)
{
    BUS b = {0};
    b.reg[0] = 10;
    b.reg[1] = 0x2008;
    b.reg[9] = 25 << 8;
    for (unsigned i = 0x30; i <= 0x37; ++i) b.reg[i] = 0x1ffe;
    b.reg[0x30] = 0x1f00;
    b.reg[0x37] = 0x2050;
    return b;
}

int main(void)
{
    BUS b = reset_gauge();
    Gauge g = {0};
    b.reg[0] = 0xffff;
    for (int i=0;i<5;i++) gauge_service(&g,&b,0);
    b.reg[0] = 10;
    b.reg[0x31] = 0xffff;
    for (int i=0;i<5;i++) gauge_service(&g,&b,0);
    assert(!b.writes);
    b = reset_gauge();
    g = (Gauge){0};
    gauge_service(&g,&b,0);
    assert(!b.writes);
    for (int i=0;i<150;i++) gauge_service(&g,&b,0);
    assert(!g.step && !g.failures && g.attempts == 1 && g.status == 7);
    assert(b.reg[0x2e] == 0x1ffe && b.reg[1] == 0xe468);
    assert(b.reg[0xcf] == 0x140c && b.reg[0x2b] == 0x8095);
    unsigned n = b.writes;
    for (int i=0;i<600;i++) gauge_service(&g,&b,0);
    assert(b.writes == n);
    gauge_service(&g,&b,1);
    assert(b.reg[0x2c] == 0x7d85);
    for (int fault=0;fault<3;fault++) {
        b = reset_gauge();
        g = (Gauge){0};
        if (fault == 0) b.fail_reg = 0x22;
        if (fault == 1) b.corrupt = 0xb9;
        if (fault == 2) b.stuck = 1;
        for (int i=0;i<500;i++) gauge_service(&g,&b,0);
        /* After control has been committed, a stuck status alone must
         * never authorize a second initialization. */
        unsigned expected = fault == 2 ? 1 : 2;
        assert(g.failures == expected && g.attempts == expected && !g.step && b.reg[0x13] == 15);
        if (fault != 2) assert(!b.reg[0x2e]);
    }
    puts("PASS: identity, voltage history, reset, calibration, stable SOC, failure/relock, bounded retries");
}
