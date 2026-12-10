/* Integration regressions for the one-bit 400kHz, read-only build.
 * Includes original simulator; its old main is not this build's test oracle. */
#define main original_test_main
#include "test_core.c"
#undef main
static uint32_t card_timeout(void *c,j250f_region r,uint32_t a) {
 emu *e=c;
 if(r==J250F_REGION_HC && a==0x30 && e->cmd_count[0])return 0;
 return read32(c,r,a);
}
static uint32_t cmd2_crc_error(void *c,j250f_region r,uint32_t a) {
 emu *e=c;
 if(r==J250F_REGION_HC && a==0x30 && e->cmd_count[2])return 0x00028000;
 return read32(c,r,a);
}
static uint32_t corrupt_xo_data(void *c,j250f_region r,uint32_t a) {
 emu *e=c;
 uint32_t value=read32(c,r,a);
 if (r==J250F_REGION_HC && a==0x20 && e->op==17 && e->frequency==J250F_XO_CLOCK_HZ)
  value^=1;
 return value;
}

static void reject_pad_write(void *c,j250f_region r,uint32_t a,uint32_t v)
{
 if(r==J250F_REGION_HC && a==0x10c) v&=~0x10000u;
 write32(c,r,a,v);
}

static void test_transfer_clock(void) {
 emu e;
 j250f_emmc h;
 j250f_ops o=ops;
 setup(&e);e.ext_csd[179]=0x48;
 e.suppress_command=6;
 ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK && j250f_init_card(&h)==J250F_OK);
 ASSERT(j250f_enable_xo_transfer_clock(&h)==J250F_OK);
 ASSERT(h.frequency_hz==J250F_XO_CLOCK_HZ && e.frequency==J250F_XO_CLOCK_HZ);
 ASSERT(!h.bus_8bit && e.ext_csd[183]==0 && e.cmd_count[24]==0);
 ASSERT(j250f_set_frequency(&h,J250F_IDENT_CLOCK_HZ)==J250F_OK);
 h.io.read32=corrupt_xo_data;
 ASSERT(j250f_enable_xo_transfer_clock(&h)==J250F_OK);
 ASSERT(h.card_ready && h.frequency_hz==J250F_IDENT_CLOCK_HZ && e.frequency==J250F_IDENT_CLOCK_HZ);
}

static void test_multi_read(void)
{
 emu e;
 j250f_emmc h;
 uint8_t data[3*512];

 setup(&e);e.ext_csd[179]=0x48;
 ASSERT(j250f_init_host(&h,&ops,&e)==J250F_OK && j250f_init_card(&h)==J250F_OK);
 ASSERT(j250f_set_frequency(&h,J250F_XO_CLOCK_HZ)==J250F_OK);

 e.corrupt_multi=1;
 ASSERT(j250f_enable_multi_read(&h)==J250F_OK && !h.multi_read);
 e.corrupt_multi=0;
 ASSERT(j250f_enable_multi_read(&h)==J250F_OK && h.multi_read);
 ASSERT(j250f_read_blocks(&h,7,3,data)==J250F_OK);
 ASSERT(memcmp(data,e.sectors[7],sizeof(data))==0);
 ASSERT(e.cmd_count[18]==3 && e.cmd_count[23]==3 && e.cmd_count[17]==4);

 e.fail_multi_after_first=1;
 ASSERT(j250f_read_blocks(&h,11,3,data)==J250F_OK && !h.multi_read);
 ASSERT(memcmp(data,e.sectors[11],sizeof(data))==0);
 ASSERT(e.cmd_count[12]==1 && e.cmd_count[13]==1 && e.cmd_count[17]==7);

 h.multi_read=1;
 e.card_stuck=1;
 ASSERT(j250f_read_blocks(&h,15,3,data)==J250F_E_IO && !h.card_ready);
 ASSERT(e.cmd_count[12]==2 && e.cmd_count[17]==7 && !e.cmd_count[24]);
}
/* Require a fresh gated HC2 write before every command. This models the
 * observed ordering dependency, not a claim about undocumented silicon. */
static unsigned legacy_latched,legacy_writes;
static int reject_legacy;
static void timing_write(void *c,j250f_region r,uint32_t a,uint16_t v) {
 emu *e=c;
 if(r==J250F_REGION_HC && a==0x3e){
  ASSERT(!(read16(c,r,0x2c)&4));
  ASSERT(!(raw32(e->hc+0x24)&3));
  ASSERT((v&~7u)==0x120u);
  legacy_latched=1;legacy_writes++;
  if(reject_legacy){write16(c,r,a,(uint16_t)(v|1));return;}
 }
 if(r==J250F_REGION_HC && a==0x0e){
  ASSERT(legacy_latched && (read16(c,r,0x2c)&4));
  legacy_latched=0;
 }
 write16(c,r,a,v);
}
int main(void) {
 emu e;j250f_emmc h;uint8_t data[512];j250f_ops o=ops;
 setup(&e);e.ext_csd[179]=0x48;e.hc[0x3e]=3;wr32(e.hc+0x100,0x00070000);
 ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 ASSERT((raw32(e.hc+0x100)&0x60000000u)==0x60000000u && (e.hc[0x3e]&7)==0);
 ASSERT((raw32(e.hc+0x100)&0x70000)==0x70000);
 ASSERT(j250f_init_card(&h)==J250F_OK);
 ASSERT(h.card_ready && !h.bus_8bit && h.frequency_hz==400000);
 ASSERT(e.cmd_count[6]==0 && e.cmd_count[24]==0 && e.cmd_count[2]==1);
 ASSERT(h.capacity_sectors==32);
 ASSERT(j250f_read_blocks(&h,7,1,data)==J250F_OK);
 for(unsigned i=0;i<512;i++)ASSERT(data[i]==(uint8_t)(7^i));
 ASSERT(j250f_read_blocks(&h,31,2,data)==J250F_E_RANGE);
 j250f_allow_writes(&h,1);
 ASSERT(j250f_write_blocks(&h,0,1,data)==J250F_E_READ_ONLY && e.cmd_count[24]==0);
 setup(&e);ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 ASSERT(j250f_init_card(&h)==J250F_E_UNSUPPORTED && e.cmd_count[6]==0 && !h.card_ready);
 setup(&e);e.ext_csd[179]=0x48;o.read32=card_timeout;
 ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 ASSERT(j250f_init_card(&h)==J250F_E_TIMEOUT && !h.card_ready && e.cmd_count[0]==1);
 ASSERT(e.cmd_count[1]==0 && e.cmd_count[2]==0);
 setup(&e);e.ext_csd[179]=0x48;o=ops;o.read32=cmd2_crc_error;
 ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 ASSERT(j250f_init_card(&h)==J250F_E_IO && !h.card_ready);
 ASSERT(h.last_command==2 && h.last_interrupt==0x28000);
 ASSERT(!h.cid_valid && h.trace_sequence>=3);
 {j250f_trace *t=&h.trace[(h.trace_sequence-1)%J250F_TRACE_DEPTH];
  ASSERT(t->command==2 && t->interrupt==0x28000 && t->flags==0x209);
  ASSERT((int32_t)t->result==J250F_E_IO && t->frequency_hz==400000);
 }
 setup(&e);o=ops;ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 ASSERT(j250f_set_frequency(&h,144000)==J250F_OK);
 ASSERT(j250f_identify_card(&h)==J250F_OK && h.cid_valid && !h.card_ready);
 ASSERT(e.cmd_count[2]==1 && e.cmd_count[3]==0 && e.cmd_count[8]==0);
 for(unsigned i=0;i<8;i++)ASSERT(j250f_identify_card(&h)==J250F_OK);
 ASSERT(h.trace_sequence>J250F_TRACE_DEPTH);
 ASSERT(h.trace[(h.trace_sequence-1)%J250F_TRACE_DEPTH].sequence==h.trace_sequence);
 setup(&e);o=ops;ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 wr32(e.hc+0x10c,0x0a1c);e.core[0xdc]=2;
 ASSERT(j250f_service_power(&h)==J250F_OK);
 ASSERT((raw32(e.hc+0x10c)&0x18000)==0x18000);
 ASSERT((raw32(e.hc+0x10c)&~0x18000u)==0x0a1c);
 ASSERT(e.last_pwr_ack==1); // BUS_ON-only, no separate IO event
 wr32(e.hc+0x10c,0x0a1c);e.core[0xdc]=2;e.fail_rails=1;
 ASSERT(j250f_service_power(&h)==J250F_E_POWER);
 ASSERT(raw32(e.hc+0x10c)==0x0a1c && e.last_pwr_ack==2);
 e.fail_rails=0;e.fail_pins=1;e.core[0xdc]=2;
 ASSERT(j250f_service_power(&h)==J250F_E_POWER);
 ASSERT(raw32(e.hc+0x10c)==0x0a1c && e.last_pwr_ack==2);
 e.fail_pins=0;e.core[0xdc]=1;ASSERT(j250f_service_power(&h)==J250F_OK);
 ASSERT(!h.rails_on && raw32(e.hc+0x10c)==0x0a1c);
 e.core[0xdc]=0x13;
 ASSERT(j250f_service_power(&h)==J250F_E_POWER);
 ASSERT(!h.rails_on && !h.pins_active && e.last_pwr_ack==2 && e.core[0xdc]==0x10);
 h.io.write32=reject_pad_write;
 e.core[0xdc]=0x0a;
 ASSERT(j250f_service_power(&h)==J250F_E_POWER && e.last_pwr_ack==0x0a);
 h.io.write32=write32;
 e.core[0xdc]=0x08;
 ASSERT(j250f_service_power(&h)==J250F_OK && e.last_pwr_ack==0x04);
 setup(&e);e.ext_csd[179]=0x48;o=ops;
 ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 write16(&e,J250F_REGION_HC,0x3e,0x120);
 h.io.write16=timing_write;legacy_latched=legacy_writes=0;
 ASSERT(j250f_init_card(&h)==J250F_OK && h.card_ready);
 ASSERT(legacy_writes==h.trace_sequence && legacy_writes>=8);
 ASSERT(read16(&e,J250F_REGION_HC,0x3e)==0x120);
 /* Initialized reads must not gate/rewrite timing during the data path. */
 h.io.write16=write16;
 ASSERT(j250f_read_blocks(&h,0,1,data)==J250F_OK);
 setup(&e);o=ops;ASSERT(j250f_init_host(&h,&o,&e)==J250F_OK);
 write16(&e,J250F_REGION_HC,0x3e,0x120);
 h.io.write16=timing_write;reject_legacy=1;
 {uint16_t clock=read16(&e,J250F_REGION_HC,0x2c);
  ASSERT(j250f_identify_card(&h)==J250F_E_IO && e.cmd_count[0]==0);
  ASSERT(read16(&e,J250F_REGION_HC,0x2c)==clock);
 }
 reject_legacy=0;
 test_transfer_clock();
 test_multi_read();
 test_board();
 puts("PASS: counted CMD18 reads, integrity qualification and bounded CMD17 fallback");
 puts("PASS: verified XO transfer clock and fallback on data mismatch");
 puts("PASS: explicit gated legacy timing before every init command; unrelated HC2 bits preserved, failed latch aborts and restores clock");
 puts("PASS: BUS_ON-only selects 1.8V pads; regulator/pin failures and BUS_OFF do not falsely select pads");
 puts("PASS: Samsung low-speed DLL reset/power-down and feedback mode; genuine CMD2 CRC errors remain fatal");
 puts("PASS: 400kHz/one-bit recognition/read path, no CMD6 or write path, partition rejection, CMD0 timeout abort");
 return 0;
}
