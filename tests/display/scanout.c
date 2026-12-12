/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <Protocol/J250fDisplayHandoff.h>
#define J250DisplayFirmwareDrawingAllowed() 1
#include "../../Platforms/Samsung/J250fPkg/J250fGopDxe/J250fMdp32.c"
static uint32_t regs[0x100000/4];
static unsigned writes;
static uintptr_t fail_address;
uint32_t MmioRead32(uintptr_t a) { assert(a>=J250F_MDP_BASE && a<J250F_MDP_BASE+sizeof(regs) && !(a&3)); return regs[(a-J250F_MDP_BASE)/4]; }
void MmioWrite32(uintptr_t a,uint32_t v) { ++writes; if (a==fail_address) return; assert(a>=J250F_MDP_BASE && a<J250F_MDP_BASE+sizeof(regs) && !(a&3)); regs[(a-J250F_MDP_BASE)/4]=v; }
void MemoryFence(void) {}
void WriteBackDataCacheRange(void *a,uintptr_t n) { assert((uintptr_t)a==0xA8500000 && n==540*960*4); }
static void set(uint32_t offset,uint32_t value) { regs[offset/4]=value; }
static void setup(unsigned direct)
{
 memset(regs,0,sizeof(regs)); writes=0;fail_address=0;
 set(0x15000+J250F_SRC_SIZE,960U<<16|540U);
 set(0x15000+J250F_SRC_IMG_SIZE,960U<<16|540U);
 set(0x15000+J250F_OUT_SIZE,960U<<16|540U);
 set(0x15000+J250F_SRC_ADDR,direct?J250F_SHADOW_BASE:J250F_PANEL_BASE);
 set(0x15000+J250F_SRC_YSTRIDE,direct?2160:1620);
 set(0x15000+J250F_SRC_FORMAT,direct?J250F_MDP_BGRX_FORMAT:0x2243F);
 set(0x15000+J250F_SRC_UNPACK,direct?J250F_MDP_BGRX_UNPACK:J250F_MDP_BGR_UNPACK);
 set(0x2000,1U<<9);
}
int main(void)
{
 J250_DISPLAY_HANDOFF h;
 setup(0); memset(&h,0,sizeof(h));
 assert(J250fDescribeWindowsScanout(&h)==EFI_SUCCESS);
 assert(h.Width==540 && h.Height==960 && h.Pitch==1620 && h.PixelFormat==1);
 assert(h.FramebufferAddress==J250F_PANEL_BASE && h.FramebufferBytes==1555200);
 assert(h.PipeOffset==0x15000 && h.CtlOffset==0x2000 && writes==0);
 assert(J250fStartWindowsScanout()==EFI_SUCCESS);
 memset(&h,0,sizeof(h));assert(J250fDescribeWindowsScanout(&h)==EFI_SUCCESS);
 assert(h.PixelFormat==2 && h.Pitch==2160 && h.FramebufferBytes==2073600);
 assert(h.FramebufferAddress==J250F_SHADOW_BASE && (h.Flags&J250_DISPLAY_FLAG_DIRECT32));
 assert(MmioRead32(J250F_MDP_BASE+0x2000+J250F_CTL_FLUSH)==(1U<<3));
 setup(0);set(0x2000+J250F_CTL_TOP,BIT17);
 assert(J250fDescribeWindowsScanout(&h)==EFI_NOT_FOUND);
 assert(J250fStartWindowsScanout()==EFI_NOT_FOUND && writes==0);
 setup(0);set(0x2200,1U<<9);
 assert(J250fDescribeWindowsScanout(&h)==EFI_UNSUPPORTED);
 assert(J250fStartWindowsScanout()==EFI_UNSUPPORTED && writes==0);
 setup(0);memcpy(regs+0x17000/4,regs+0x15000/4,0x40);
 assert(J250fDescribeWindowsScanout(&h)==EFI_UNSUPPORTED);
 assert(J250fStartWindowsScanout()==EFI_UNSUPPORTED && writes==0);
 const unsigned offsets[]={J250F_SRC_ADDR,J250F_SRC_YSTRIDE,J250F_SRC_FORMAT,J250F_SRC_UNPACK,J250F_SRC_SIZE,J250F_SRC_OP_MODE};
 for (unsigned i=0;i<sizeof(offsets)/sizeof(offsets[0]);++i) {
   setup(0);set(0x15000+offsets[i],0x12345679);
   assert(J250fDescribeWindowsScanout(&h)==EFI_NOT_FOUND);
   assert(J250fStartWindowsScanout()==EFI_NOT_FOUND && writes==0);
 }
 const unsigned geometry[]={J250F_SRC_IMG_SIZE,J250F_SRC_XY,J250F_OUT_SIZE,J250F_OUT_XY};
 for (unsigned i=0;i<sizeof(geometry)/sizeof(geometry[0]);++i) {
   setup(0);set(0x15000+geometry[i],1);
   assert(J250fDescribeWindowsScanout(&h)==EFI_NOT_FOUND);
   assert(J250fStartWindowsScanout()==EFI_NOT_FOUND && writes==0);
 }
 const unsigned ops[]={0,13,14,22,23};
 for (unsigned i=0;i<sizeof(ops)/sizeof(ops[0]);++i) {
   setup(0);set(0x15000+J250F_SRC_OP_MODE,1U<<ops[i]);
   assert(J250fDescribeWindowsScanout(&h)==EFI_NOT_FOUND);
   assert(J250fStartWindowsScanout()==EFI_NOT_FOUND && writes==0);
 }
 for (unsigned i=0;i<4;++i) {
   setup(0);fail_address=J250F_MDP_BASE+0x15000+offsets[i];
   assert(J250fStartWindowsScanout()==EFI_DEVICE_ERROR);
   assert(MmioRead32(J250F_MDP_BASE+0x15000+J250F_SRC_ADDR)==J250F_PANEL_BASE);
   assert(MmioRead32(J250F_MDP_BASE+0x15000+J250F_SRC_YSTRIDE)==1620);
   assert(MmioRead32(J250F_MDP_BASE+0x15000+J250F_SRC_FORMAT)==0x2243F);
   assert(MmioRead32(J250F_MDP_BASE+0x15000+J250F_SRC_UNPACK)==J250F_MDP_BGR_UNPACK);
 }
 setup(1); assert(J250fStartWindowsScanout()==EFI_NOT_FOUND && writes==0);
 assert(J250fDescribeWindowsScanout(NULL)==EFI_INVALID_PARAMETER);
 puts("PASS scanout: actual source discovery,24/32bpp, no discovery writes, unsupported/ambiguous layouts, failed transition rollback");
 return 0;
}
