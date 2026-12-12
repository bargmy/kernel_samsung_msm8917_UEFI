/* SPDX-License-Identifier: GPL-2.0-only
 * J250F MSM8917, shared A53 cluster. CPU1 owns the clock after handoff.
 * Reference: Samsung msm8917.dtsi, clock-gcc-8952.c, clock-pll.c,
 * msm-tsens.c and cpr-regulator.c. Never program a regulator here.
 */
#include <stdint.h>
#define J250F_CPU1_PAYLOAD
#include "J250fDvfs.h"

#define CMD 0x0b011050u
#define CFG (CMD+4)
#define PLL 0x0b016000u
#define LOCK (1u<<16)
#define BOOT 0x401u
#define FAST 0x501u
#define S5_OBS (0x02c00000u + 37u*0x8000u)
#define TSENS 0x004a9044u
#define FUSE 0x000a4000u

#ifdef DVFS_TEST
extern uint32_t rd(uint32_t);
extern void wr(uint32_t,uint32_t);
extern void delay_us(uint32_t);
#else
static inline uint32_t rd(uint32_t addr) {
  return *(volatile uint32_t *)(uintptr_t)addr;
}
static inline void wr(uint32_t addr,uint32_t v) {
  *(volatile uint32_t *)(uintptr_t)addr=v;
  __asm__ volatile("dsb sy" ::: "memory");
}
static uint32_t ticks(void) {
  uint32_t lo,hi;
  __asm__ volatile("mrrc p15,0,%0,%1,c14":"=r"(lo),"=r"(hi));
  return lo;
}
static void delay_us(uint32_t us) {
  uint32_t start=ticks();
  while (ticks()-start < 20u*us) {}
}
#endif

/* 19.2 MHz reference. The selector for GPLL0 stays available throughout. */
static const uint8_t multiplier[]={0,50,57,65,73};
enum { BAD_PROFILE=1, BAD_VOLTAGE, BAD_SENSOR, BAD_CLOCK, NO_LOCK, NO_SWITCH, LATE };
static int wait_bit(uint32_t addr,uint32_t mask,uint32_t value) {
  for(unsigned n=0;n<200;n++) {
    if((rd(addr)&mask)==value)return 1;
    delay_us(1);
  }
  return 0;
}

/* Observer channel only. Read four bytes, no PMIC write commands. */
static int observe(uint32_t reg,uint32_t *value) {
  if((rd(0x0200f800u+37*4)&0xfff00u)!=0x12000u)return 0;
  wr(S5_OBS+4,0);
  wr(S5_OBS,(1u<<27)|(reg<<4)|3u);
  for(unsigned n=0;n<100;n++) {
    uint32_t s=rd(S5_OBS+8);
    if(s==1){*value=rd(S5_OBS+24);return 1;}
    if(s)return 0;
    delay_us(1);
  }
  return 0;
}

/* Restrict the trial to the measured bin 0, PVS 5, revision 2 profile.
 * Fuse row 67 signed-magnitude offsets give 1095/1125/1240 mV.
 * The 1094.4..1750 MHz interpolation gives 1180 mV rounded up for
 * corner 4. Keep the existing 1225 mV boot vote and verify the actual
 * FTS2.5 selector before every change. No automatic overvolting. */
static int profile(void) {
  uint32_t lo=rd(FUSE+0x218),hi=rd(FUSE+0x21c),bin=rd(FUSE+0x12c);
  return ((bin>>2)&7)==0 && ((bin>>8)&7)==5 &&
         ((rd(FUSE+0x22c)>>7)&7)==2 && ((rd(FUSE+0x238)>>17)&7)==0 &&
         ((hi>>4)&63)==38 && ((lo>>18)&63)==42 && (lo&63)==43 &&
         rd(0x01942120)==0 && rd(0x01942124)==0 &&
         rd(PLL+8)==0 && rd(PLL+12)==1 && rd(PLL+16)==9 &&
         rd(PLL+20)==0x7805c765u;
}
static int voltage_ok(void) {
  uint32_t v;
  return observe(0x2004,&v) && (v&0xffff)==0x091c &&
         observe(0x2040,&v) && (v&0xffffff)==0xe5e500;
}

/* Each sensor has two six-bit offsets in the 30 and 120 C fuse data.
 * Use the hottest valid channel and round toward higher temperatures. */
static int temperature(volatile struct cpu_freq *state) {
  uint32_t hash=0;
  static const int8_t adjust30[]={1,-6,-6,-2,-7,-5,-2,-8,-10,-6};
  static const int8_t adjust120[]={-3,1,-2,7,-9,-18,-7,-2,1,16};
  uint32_t a=rd(FUSE+0x1d8),b=rd(FUSE+0x1dc),c=rd(FUSE+0x210);
  uint32_t d=rd(FUSE+0x214),e=rd(FUSE+0x230);
  if((c&7)!=3)return -1;
  uint32_t pairs[]={c>>3,c>>15,(c>>27)|(d<<5),d>>7,d>>19,
                    a>>8,a>>20,b,b>>12,e};
  int peak=0;
  for(unsigned i=0;i<10;i++) {
    int cold=4*((int)(a&255)+(int)(pairs[i]&63))+adjust30[i];
    int hot=4*((int)(b>>24)+(int)((pairs[i]>>6)&63))+adjust120[i];
    uint32_t s=rd(TSENS+4*i);
    for(unsigned retry=0;!(s&0x4000) && retry<2;retry++) {
      delay_us(1);
      s=rd(TSENS+4*i);
    }
    if(!(s&0x4000)||cold<250||cold>600||hot-cold<180||hot-cold>400)return -1;
    int adc=(int)(s&1023);
    hash=hash*31u+adc;
    if(adc<cold-100 || adc>hot+80)return -1;
    int temp=30+((adc-cold)*90+(hot-cold)-1)/(hot-cold);
    if(temp>peak)peak=temp;
  }
  if(state->sensor_hash!=hash)state->stale=0;
  else if(++state->stale>=20)return -1;
  state->sensor_hash=hash;
  return peak;
}

static int select_clock(uint32_t cfg) {
  if(!wait_bit(CMD,1,0))return 0;
  wr(CFG,cfg);
  wr(CMD,rd(CMD)|1);
  return wait_bit(CMD,1,0) && rd(CFG)==cfg && !(rd(CMD)&0x800000f1u);
}

/* Never disable a possibly selected PLL, even on a failed update. */
static int restore(volatile struct cpu_freq *s) {
  if(!select_clock(BOOT))return 0;
  if(s->owned) {
    wr(PLL,0);
    if(!wait_bit(PLL+28,LOCK,0))return 0;
    wr(PLL+4,s->original_l);
    s->owned=0;
  }
  s->step=0;
  return 1;
}

static int change(volatile struct cpu_freq *s,unsigned step) {
  if(s->owned && !restore(s))return NO_SWITCH;
  if(!step)return 0;
  if(rd(CFG)!=BOOT || rd(CMD)!=2 || rd(PLL)!=0 || (rd(PLL+28)&LOCK))
    return BAD_CLOCK;
  s->original_l=rd(PLL+4);
  s->owned=1;
  wr(PLL+4,multiplier[step]);
  wr(PLL,2);
  delay_us(10);
  wr(PLL,6);
  if(!wait_bit(PLL+28,LOCK,LOCK))return NO_LOCK;
  wr(PLL,7);
  if(rd(PLL)!=7 || rd(PLL+4)!=multiplier[step] || !(rd(PLL+28)&LOCK))return NO_LOCK;
  if(!select_clock(FAST))return NO_SWITCH;
  s->step=step;
  return 0;
}

/* One invocation per 100 ms. After a fault, only attempt to get home. */
void cpu1_scale(volatile struct cpu_freq *s,uint32_t elapsed) {
  if(s->fault) {
    if(s->owned)restore(s);
    return;
  }
  s->samples++;
  int t=temperature(s);
  s->peak=t;
  if(elapsed>9600000u && s->owned)s->fault=LATE;
  else if(t<0)s->fault=BAD_SENSOR;
  else if(!profile())s->fault=BAD_PROFILE;
  else if(!voltage_ok())s->fault=BAD_VOLTAGE;
  else if(s->step>4 || !!s->step!=!!s->owned)s->fault=BAD_CLOCK;
  else if(s->step && (rd(CFG)!=FAST || !(rd(PLL+28)&LOCK) ||
          rd(PLL+4)!=multiplier[s->step]))s->fault=BAD_CLOCK;
  if(!s->fault) {
    unsigned target=s->step;
    if(t>=60) {s->cooldown=1;target=0;}
    else if(t<=50)s->cooldown=0;
    if(!s->cooldown) {
      if(t>=56 && target>1)target=1;
      else if(t<=53 && s->stable>=19 && target<4)target++;
    }
    if(target!=s->step) {
      s->stable=0;
      s->fault=change(s,target);
    } else if(t<=53 && !s->cooldown && s->stable<19)s->stable++;
    else if(t>53 || s->cooldown)s->stable=0;
  }
  if(s->fault && s->owned)restore(s);
  s->cfg=rd(CFG);
  s->l=rd(PLL+4);
}
