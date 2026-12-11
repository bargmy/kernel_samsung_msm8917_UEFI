/* SPDX-License-Identifier: GPL-2.0-only */
/* Independent narrow implementation of Samsung MSM8917's byte-access SMD ABI.
 * No heap allocation, no remote spinlock manipulation, no inherited takeover.
 * Source references: smem.c, smd_private.h, smd.c, wcnss_wlan.c, wcnss_vreg.c,
 * clock-rpm.h, msm-clocks-8952.h, pinctrl-msm8917.c, rev04 board DTS.
 */
#include "WcnssTrialCore.h"
#define RD(a) i->read32(i->ctx,i->base+(a))
#define RB(a) i->read8(i->ctx,i->base+(a))
#define WR(a,v) i->write32(i->ctx,i->base+(a),(v))
#define WB(a,v) i->write8(i->ctx,i->base+(a),(v))
#define MB() i->barrier(i->ctx)
#define WAIT(us) i->delay_us(i->ctx,(us))
#define BELL 0x0b011008u
#define SMD_MASK 0x00020000u
#define HALF 20u
#define TAIL 12u
#define HEAD 16u
#define SMD_PREFIX 20u
#define RESERVE 4u
#define MAX_PKT 4096u
struct extent { uint32_t pos,len; };
struct partition { uint32_t pos,len; };
static int range(uint32_t p,uint32_t n,uint32_t cap){return p<=cap && n<=cap-p;}
static int intersect(struct extent a,struct extent b){return a.pos<b.pos+b.len&&b.pos<a.pos+a.len;}
static unsigned shortword(const struct wt_io *i,uint32_t a){return (unsigned)RB(a)|((unsigned)RB(a+1)<<8);}
static int hosts(const struct wt_io *i,uint32_t a){unsigned x=shortword(i,a),y=shortword(i,a+2);return (x==0&&y==4)||(x==4&&y==0);}
static int locate_partition(const struct wt_io *i,struct partition *p){
  uint32_t toc=i->size-4096u,n,j; p->pos=p->len=0;
  if(RD(toc)!=0x434f5424u)return WT_OK;
  if(RD(toc+4)!=1)return WT_UNSUPPORTED;
  n=RD(toc+8);if(n>(4096u-32u)/48u)return WT_BAD;
  for(j=0;j<n;j++){
    uint32_t e=toc+32+j*48,a,z;
    if(!hosts(i,e+12))continue;
    a=RD(e);z=RD(e+4);
    if(p->len||a<0x20d0u||(a&7u)||z<32||!range(a,z,toc))return WT_BAD;
    if(RD(a)!=0x54525024u||!hosts(i,a+4)||RD(a+8)!=z)return WT_BAD;
    p->pos=a;p->len=z;
  }return WT_OK;
}
static int lookup(const struct wt_io *i,const struct partition *p,unsigned id,struct extent *out){
  uint32_t e,a,z,base,free,cached,pad,dp;out->pos=out->len=0;
  if(p->len){
    free=RD(p->pos+12);cached=RD(p->pos+16);
    if(free<32||free>cached||cached>p->len)return WT_BAD;MB();
    for(a=32;a<free;){
      if((a&3)||!range(a,16,free))return WT_BAD;
      e=p->pos+a;if(shortword(i,e)!=0xa5a5u)return WT_BAD;
      z=RD(e+4);dp=shortword(i,e+8);pad=shortword(i,e+10);
      if(!z||dp>z||!range(a+16,pad,free)||!range(a+16+pad,z,free))return WT_BAD;
      if(shortword(i,e+2)==id){
        uint32_t n=z-dp; if(!n||out->len||((e+16+pad)&3u)||n>0xfffffff8u)return WT_BAD;
        n=(n+7u)&~7u; if(n>z)return WT_BAD;
        out->pos=e+16+pad;out->len=n;
      }a+=16+pad+z;
    }MB();if(RD(p->pos+12)!=free||RD(p->pos+16)!=cached)return WT_WAIT;
    return out->len?WT_OK:WT_MISSING;
  }
  if(id>=512||RD(0xc0)!=1)return WT_MISSING;
  e=0xd0+id*16;if(RD(e)!=1)return WT_MISSING;MB();
  a=RD(e+4);z=RD(e+8);base=RD(e+12)&~3u;
  if(base&&base!=i->base)return WT_UNSUPPORTED;
  if(a<0x20d0u||(a&3u)||!z||!range(a,z,i->size-4096u))return WT_BAD;
  MB();if(RD(e)!=1||RD(e+4)!=a||RD(e+8)!=z||(RD(e+12)&~3u)!=base)return WT_WAIT;
  out->pos=a;out->len=z;return WT_OK;
}
static int name_eq(const struct wt_io *i,uint32_t a,const char *name){
  unsigned j;for(j=0;j<20;j++){uint8_t v=(uint8_t)name[j];if(RB(a+j)!=v)return 0;if(!v)return 1;}return 0;
}
int wt_find(const struct wt_io *i,const char *name,struct wt_chan *c){
  static const unsigned table[2]={13,266},hdr[2]={14,138},fifo[2]={338,202};
  struct partition p;struct extent t,h,f;unsigned j,k,cid,type,ref,e,found=0;int rc;
  if(!i||!c||!name||!*name||!i->read32||!i->read8||!i->write32||!i->write8||!i->barrier||!i->delay_us||i->size<0x4000||i->size>0x1000000||i->base<0x80000000u||i->base>0xe0000000u-i->size||((i->base|i->size)&4095u))return WT_BAD;
  c->local=c->remote=c->tx=c->rx=c->n=0;c->owned=0;
  rc=locate_partition(i,&p);if(rc!=WT_OK)return rc;
  for(j=0;j<2;j++){
    rc=lookup(i,&p,table[j],&t);if(rc==WT_MISSING)continue;if(rc!=WT_OK)return rc;
    if(t.len%32||t.len>64*32)return WT_BAD;
    for(k=0;k<t.len/32;k++){
      e=t.pos+32*k;ref=RD(e+28);if(!ref||!name_eq(i,e,name))continue;
      type=RD(e+24);cid=RD(e+20);if((type&255u)!=6)continue;
      if(cid>=64||((type>>8)&15)!=2)return WT_UNSUPPORTED;
      rc=lookup(i,&p,hdr[j]+cid,&h);if(rc!=WT_OK)return rc;
      rc=lookup(i,&p,fifo[j]+cid,&f);if(rc!=WT_OK)return rc;
      if(h.len!=2*HALF||f.len<128||f.len>0x20000||f.len%32||intersect(t,h)||intersect(t,f)||intersect(h,f))return WT_BAD;
      MB();if(RD(e+28)!=ref||RD(e+20)!=cid||RD(e+24)!=type||!name_eq(i,e,name))return WT_WAIT;
      if(found++)return WT_BAD;
      c->local=h.pos;c->remote=h.pos+HALF;c->tx=f.pos;c->n=f.len/2;c->rx=f.pos+c->n;
    }
  }return found?WT_OK:WT_MISSING;
}
static int indices(const struct wt_io *i,const struct wt_chan *c,uint32_t a,uint32_t *head,uint32_t *tail){
  *head=RD(a+HEAD);*tail=RD(a+TAIL);MB();return *head<c->n&&*tail<c->n;
}
static void notify(const struct wt_io *i){MB();i->write32(i->ctx,BELL,SMD_MASK);MB();}
static void state(const struct wt_io *i,const struct wt_chan *c,uint32_t s){uint8_t up=(s==2);WB(c->local+4,up);WB(c->local+5,up);WB(c->local+6,up);MB();WR(c->local,s);MB();WB(c->local+10,1);notify(i);}
int wt_open(const struct wt_io *i,struct wt_chan *c){
  uint32_t h,t,r;unsigned n;
  if(!c||!c->n||c->owned)return WT_BAD;
  r=RD(c->remote);if(RD(c->local)!=0||(r!=0&&r!=1))return WT_BUSY;
  if(!indices(i,c,c->local,&h,&t)||!indices(i,c,c->remote,&h,&t))return WT_BAD;
  WR(c->local+HEAD,0);WR(c->remote+TAIL,0);WB(c->local+11,0);c->owned=1;state(i,c,1);
  for(n=0;n<2000;n++){
    r=RD(c->remote);if(r==2){if(!indices(i,c,c->local,&h,&t)||h!=t||!indices(i,c,c->remote,&h,&t))return WT_BAD;state(i,c,2);return WT_OK;}
    if(r>2||RD(c->local)!=1)return WT_PEER;WAIT(1000);
  }return WT_TIMEOUT;
}
int wt_close(const struct wt_io *i,struct wt_chan *c){if(!c||!c->owned)return WT_BAD;state(i,c,0);c->owned=0;return WT_OK;}
static uint32_t adv(uint32_t p,uint32_t n,uint32_t cap){p+=n;return p>=cap?p-cap:p;}
static int active(const struct wt_io *i,const struct wt_chan *c,int receive){uint32_t r=RD(c->remote);return c->owned&&RD(c->local)==2&&(r==2||(receive&&r==3));}
int wt_send(const struct wt_io *i,struct wt_chan *c,const uint8_t *b,uint32_t n){
  uint32_t h,t,k,free;
  if(!b||!n||n>MAX_PKT||c->n<n+SMD_PREFIX+RESERVE)return WT_BAD;
  if(!active(i,c,0))return WT_PEER;if(!indices(i,c,c->local,&h,&t))return WT_BAD;
  free=t>h?t-h:c->n-h+t;if(free<n+SMD_PREFIX+RESERVE)return WT_WAIT;
  for(k=0;k<SMD_PREFIX;k++){WB(c->tx+h,k<4?(uint8_t)(n>>(k*8)):0);h=adv(h,1,c->n);}
  for(k=0;k<n;k++){WB(c->tx+h,b[k]);h=adv(h,1,c->n);}
  MB();if(!active(i,c,0))return WT_PEER;WR(c->local+HEAD,h);MB();WB(c->local+8,1);notify(i);return WT_OK;
}
int wt_receive(const struct wt_io *i,struct wt_chan *c,uint8_t *b,uint32_t cap,uint32_t *actual){
  uint32_t h,t,k,n=0,avail;if(!b||!actual)return WT_BAD;*actual=0;
  if(!active(i,c,1))return WT_PEER;if(!indices(i,c,c->remote,&h,&t))return WT_BAD;
  avail=adv(c->n-t,h,c->n);if(avail<SMD_PREFIX)return WT_WAIT;
  for(k=0;k<4;k++)n|=(uint32_t)RB(c->rx+adv(t,k,c->n))<<(k*8);
  if(n>MAX_PKT||n>cap||n+SMD_PREFIX+RESERVE>c->n)return WT_BAD;
  if(avail<n+SMD_PREFIX)return WT_WAIT;t=adv(t,SMD_PREFIX,c->n);
  for(k=0;k<n;k++)b[k]=RB(c->rx+adv(t,k,c->n));
  MB();if(!active(i,c,1))return WT_PEER;WR(c->remote+TAIL,adv(t,n,c->n));MB();WB(c->local+9,1);notify(i);*actual=n;return n?WT_OK:WT_WAIT;
}
static uint32_t le(const uint8_t *b){return (uint32_t)b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24);}
int wt_version(const struct wt_io *i,struct wt_chan *c,uint32_t *version){
  /* WCNSS_VERSION_REQ=0x01000000, exact 8-byte wire header. */
  const uint8_t request[8]={0,0,0,1,8,0,0,0};uint8_t reply[64];uint32_t len;unsigned n;int rc;
  if(!version)return WT_BAD;*version=0;
  for(n=0;n<2000;n++){rc=wt_send(i,c,request,8);if(rc!=WT_WAIT)break;WAIT(1000);}if(n==2000)return WT_TIMEOUT;if(rc)return rc;
  for(n=0;n<2000;n++){
    rc=wt_receive(i,c,reply,sizeof(reply),&len);
    if(rc==WT_WAIT){WAIT(1000);continue;}if(rc)return rc;
    if(len<8||le(reply+4)!=len)return WT_BAD;
    if(le(reply)!=0x01000001u)continue; /* no configuration replies generated */
    if(len!=12)return WT_BAD;
    *version=le(reply+8);return WT_OK;
  }return WT_TIMEOUT;
}
/* Board rails: factual values from rev04 DTS, RPM wire keys from Samsung's
 * regulator and clock headers. Caller holds the established shared XO and
 * RPM session. This trial deliberately retains votes until cold shutdown. */
#define LDO 0x616f646cu
#define SMPS 0x61706d73u
#define SWEN 0x6e657773u
#define UV 0x00007675u
#define MA 0x0000616du
#define VLVL 0x6c766c76u
/* Samsung's Pronto power driver uses the pronto_phy_base DT resource
 * for these offsets. The WLAN data path has a separate MMIO resource. */
#define PRONTO_PHY_BASE 0x0a21b000u
#define PMU (PRONTO_PHY_BASE + 0x1004u)
#define SPARE (PRONTO_PHY_BASE + 0x1088u)
#define IRIS (PRONTO_PHY_BASE + 0x1134u)
#define BIT(n) (1u<<(n))
#define PR(a) p->read(p->ctx,(a))
#define PW(a,v) p->write(p->ctx,(a),(v))
#define MARK(a,b) p->mark(p->ctx,(a),(b))
static int level(const struct wt_power *p,uint32_t typ,uint32_t id,uint32_t v){const uint32_t k[2]={SWEN,VLVL},a[2]={1,v};return p->vote(p->ctx,typ,id,k,a,2);}
static int rail(const struct wt_power *p,uint32_t id,uint32_t uv,uint32_t ma){const uint32_t k[3]={SWEN,UV,MA},a[3]={1,uv,ma};return p->vote(p->ctx,LDO,id,k,a,3);}
static int clear_wait(const struct wt_power *p,uint32_t mask){unsigned j;for(j=0;j<1000;j++){if(!(PR(PMU)&mask))return WT_OK;p->delay(p->ctx,10);}return WT_TIMEOUT;}
static int iris_reset(const struct wt_power *p,uint32_t reg){PW(PMU,reg|BIT(7));if(clear_wait(p,BIT(8)))return WT_TIMEOUT;PW(PMU,reg&~BIT(7));return WT_OK;}
static int valid_iris(uint32_t reg){switch(reg>>16){case 0x0200:case 0x0300:case 0x0400:case 0x5111:case 0x5112:case 0x9101:case 0x9110:return 1;default:return 0;}}
int wt_power_on(const struct wt_power *p,struct wt_power_state *s){
  unsigned j;uint32_t reg,iris=0,mode;int rc;
  if(!p||!s||!p->read||!p->write||!p->vote||!p->shared_l5||!p->delay||!p->mark)return WT_BAD;
  s->pins_changed=0;s->iris_id=0;s->xo_mhz_x10=0;
  MARK(10,3);if((rc=level(p,LDO,3,384)))return rc;
  MARK(11,2);if((rc=level(p,SMPS,2,384)))return rc; /* stock 256..384, use top of range */
  MARK(12,5);if((rc=p->shared_l5(p->ctx)))return rc;
  MARK(13,7);if((rc=rail(p,7,1800000,28)))return rc; /* IRIS 10mA + PIL proxy 18mA */
  MARK(14,19);if((rc=rail(p,19,1300000,100)))return rc;
  MARK(15,9);if((rc=rail(p,9,3300000,515)))return rc;
  MARK(16,0);for(j=0;j<5;j++){
    uint32_t a=0x01000000u+(76+j)*0x1000u;s->saved_pins[j]=PR(a);
    PW(a,(s->saved_pins[j]&~0x1ffu)|0x87u);s->pins_changed=j+1;
    if((PR(a)&0x1ffu)!=0x87u)return WT_BAD;
  }
  MARK(17,0);PW(SPARE,PR(SPARE)|BIT(25));PW(PMU,0);reg=BIT(5)|BIT(4);PW(PMU,reg);
  /* Verify that the PMU decodes writes before interpreting the IRIS ID.
     The status bits alone also read clear if the register window is gated. */
  if ((PR(PMU)&(BIT(5)|BIT(4)))!=reg) return WT_BAD;
  if((rc=iris_reset(p,reg)))return rc;
  PW(IRIS,(PR(IRIS)&0xffffu)|4u);
  for(j=0;j<5;j++){
    PW(PMU,reg|BIT(9));if((rc=clear_wait(p,BIT(10))))return rc;iris=PR(IRIS);PW(PMU,reg);
    if(valid_iris(iris))break;if((rc=iris_reset(p,reg)))return rc;
  }
  s->iris_id=iris;MARK(18,iris);
  /* Match the stock fallback for an invalid ID on a board without a
     fixed 48 MHz XO. The PMU must have passed the readback check above. */
  mode=j==5?1:iris>>30;if(mode>2)return WT_UNSUPPORTED;
  if(j==5)MARK(36,192);
  s->xo_mhz_x10=mode==0?480:192;if(mode==0)reg|=6u;
  PW(PMU,reg);if((rc=iris_reset(p,reg)))return rc;
  PW(PMU,reg|BIT(3));if((rc=clear_wait(p,BIT(6))))return rc;
  PW(PMU,reg&~(BIT(5)|BIT(3)));
  if(mode!=0){const uint32_t key=SWEN,val=1;MARK(19,5);if((rc=p->vote(p->ctx,0x616b6c63u,5,&key,&val,1)))return rc;}
  p->delay(p->ctx,20000);MARK(20,s->xo_mhz_x10);return WT_OK;
}
void wt_restore_pins(const struct wt_power *p,struct wt_power_state *s){while(s->pins_changed){unsigned j=--s->pins_changed;PW(0x01000000u+(76+j)*0x1000u,s->saved_pins[j]);}}
