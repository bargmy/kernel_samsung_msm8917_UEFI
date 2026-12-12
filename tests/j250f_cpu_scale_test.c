/* Host simulation using J250F boot register snapshots. */
#include <assert.h>
#include <stdio.h>
#define DVFS_TEST
#include "../Platforms/Samsung/J250fPkg/J250fEmmcDxe/Cpu1Scale.c"
static uint32_t cfg=BOOT, mode, l=54, obs, heat, noise;
static int unlocked, stuck, low, invalid, wrong;
static struct cpu_freq state;
void delay_us(uint32_t us){(void)us;}
uint32_t rd(uint32_t a){
  static const unsigned sensor[]={424,398,458,461,455,462,498,514,464,453};
  if(a>=TSENS && a<TSENS+40)
    return invalid?0:0x4000+sensor[(a-TSENS)/4]+heat+noise;
  switch(a){
    case FUSE+0x1d8:return 0x4962ce5d;
    case FUSE+0x1dc:return 0xa130f559;
    case FUSE+0x210:return 0x78000613;
    case FUSE+0x214:return 0x1059871a;
    case FUSE+0x230:return 0xb400030c;
    case FUSE+0x12c:return wrong?0:0xc0685d21;
    case FUSE+0x218:return 0xdca9286b;
    case FUSE+0x21c:return 0x248ea663;
    case FUSE+0x22c:return 0x120;
    case FUSE+0x238:return 0xa00000;
    case 0x01942120:case 0x01942124:case PLL+8:return 0;
    case PLL+12:return 1;
    case PLL+16:return 9;
    case PLL+20:return 0x7805c765;
    case PLL+28:return (mode&4)&&!unlocked?LOCK:0;
    case CMD:return stuck && cfg==FAST?3:2;
    case CFG:return cfg;
    case PLL:return mode;
    case PLL+4:return l;
    case 0x0200f894:return 0x12000;
    case S5_OBS+8:return 1;
    case S5_OBS+24:return obs==0x2004?0x91c:low?0:0xe5e500;
    default:assert(0);return 0;
  }
}
void wr(uint32_t a,uint32_t v){
  switch(a){
    case CFG:assert(v==BOOT || (v==FAST && mode==7));cfg=v;break;
    case CMD:assert(v==3);break;
    case PLL:assert(cfg==BOOT);mode=v;break;
    case PLL+4:assert(cfg==BOOT && !mode);l=v;break;
    case S5_OBS+4:assert(!v);break;
    case S5_OBS:obs=(v>>4)&65535;assert((v&0xfff0000f)==0x08000003);break;
    default:assert(0);
  }
}
static void run(int n){
  while(n--){noise^=1;cpu1_scale(&state,1920000);}
}
static void reset(unsigned fault){
  assert(state.fault==fault && !state.owned && mode==0 && cfg==BOOT && l==54);
  state=(struct cpu_freq){0};
}
int main(void){
  run(80);assert(state.step==4 && l==73);
  for(heat=1;heat<60 && state.step==4;heat++)run(1);
  assert(state.step==1 && l==50);
  heat=65;run(1);assert(!state.step && state.cooldown);
  heat=0;run(80);assert(state.step==4);
  low=1;run(1);reset(BAD_VOLTAGE);low=0;
  wrong=1;run(20);reset(BAD_PROFILE);wrong=0;
  run(40);invalid=1;run(1);reset(BAD_SENSOR);invalid=0;
  run(20);cpu1_scale(&state,9600001);reset(LATE);
  unlocked=1;run(20);reset(NO_LOCK);unlocked=0;
  stuck=1;run(20);assert(mode==7 && state.owned);stuck=0;run(1);reset(NO_SWITCH);
  run(20);for(int i=0;i<20;i++)cpu1_scale(&state,1920000);
  reset(BAD_SENSOR);
  mode=7;run(20);assert(mode==7 && !state.owned && state.fault==BAD_CLOCK);
  puts("J250F cluster clock tests passed");
}
