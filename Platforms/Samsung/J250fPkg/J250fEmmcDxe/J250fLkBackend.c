/** @file
  J250F SDCC1 firmware backend for LK-style MMC/SDHCI BlockIo bridge.

  Uses the self-contained polled SDHCI controller audited against Qualcomm LK
  and the supplied Samsung Linux kernel, NOT an imported copy of LK. This file
  replaces the previous EFI_UNSUPPORTED backend with working transfer calls.
  The PM8917 provider remains mandatory: absent real regulator control or a
  verified pre-powered board adapter no eMMC can be safely published.
  SPDX-License-Identifier: GPL-2.0-only
**/
#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/SerialPortLib.h>
#include <Library/PrintLib.h>
#include <Library/FrameBufferSerialPortLib.h>
#include <J250fRamLog.h>
#include "J250fLkPlatform.h"
#include "J250fEmmcDebug.h"
#include "j250f_emmc.h"
#include "j250f_board.h"
#include "J250fPowerProtocol.h"

STATIC j250f_emmc mHost;
STATIC UINT32 mProbeCount;
STATIC j250f_board mBoard;
STATIC J250F_EMMC_POWER_PROTOCOL *mPower;

#if defined(J250F_ADB_RAM_EXECUTION)
STATIC UINT32 mExtCsdTrace[3][16];
STATIC UINT32 mExtCsdTracePhases;

STATIC VOID CaptureExtCsd(unsigned Phase)
{
  UINT32 *Sample = mExtCsdTrace[Phase];
  Sample[0] = MmioRead16(J250F_HC_PHYS + 0x0C);
  Sample[1] = MmioRead32(J250F_HC_PHYS + 0x0C);
  Sample[2] = MmioRead32(J250F_HC_PHYS + 0x04);
  Sample[3] = MmioRead32(J250F_HC_PHYS + 0x08);
  Sample[4] = MmioRead32(J250F_HC_PHYS + 0x24);
  Sample[5] = MmioRead32(J250F_HC_PHYS + 0x28);
  Sample[6] = MmioRead32(J250F_HC_PHYS + 0x2C);
  Sample[7] = MmioRead32(J250F_HC_PHYS + 0x30);
  Sample[8] = MmioRead16(J250F_HC_PHYS + 0x3E);
  Sample[9] = MmioRead32(J250F_HC_PHYS + 0x40);
  Sample[10] = MmioRead32(J250F_HC_PHYS + 0x100);
  Sample[11] = MmioRead32(J250F_HC_PHYS + 0x10C);
  Sample[12] = MmioRead32(J250F_HC_PHYS + 0x11C);
  Sample[13] = MmioRead32(J250F_CORE_PHYS + 0x78);
  Sample[14] = MmioRead32(J250F_GCC_PHYS + 0x42008);
  Sample[15] = MmioRead32(J250F_HC_PHYS + 0x10);
  mExtCsdTracePhases |= 1U << Phase;
}

STATIC VOID LogExtCsd(int Result)
{
  STATIC CONST CHAR8 *CONST Phases[] = {"before", "submitted", "complete"};
  CHAR8 Text[320];
  for (UINTN Phase = 0; Phase < ARRAY_SIZE(Phases); ++Phase) {
    if (!(mExtCsdTracePhases & (1U << Phase))) continue;
    CONST UINT32 *S = mExtCsdTrace[Phase];
    UINTN Len = AsciiSPrint(Text, sizeof(Text),
      "[UEFI CMD8 %a] result=%d xfer16=%04x cmd32=%08x block=%08x arg=%08x "
      "present=%08x host=%08x clock=%08x irq=%08x hc2=%04x caps=%08x "
      "dll=%08x vendor=%08x vendor_caps=%08x core=%08x gcc=%08x rsp=%08x\r\n",
      Phases[Phase], Result, S[0], S[1], S[2], S[3], S[4], S[5], S[6], S[7],
      S[8], S[9], S[10], S[11], S[12], S[13], S[14], S[15]);
    J250fRamLogWrite(Text, Len);
    SerialPortWrite((UINT8 *)Text, Len);
  }
}
#endif

BOOLEAN EFIAPI J250fLkRuntimePowerReady (VOID) {
  /* The RPM provider voted both rails at their active load and fixed
     voltages. Keep those votes alive across EBS rather than share SMD. */
  return mPower != NULL && mHost.card_ready && mHost.rails_on &&
         mHost.pins_active;
}

STATIC uint32_t RegRead32 (void *Ctx, uint32_t Phys) {
  (VOID)Ctx;
  return MmioRead32((UINTN)Phys);
}
STATIC void RegWrite32 (void *Ctx, uint32_t Phys, uint32_t V) {
  (VOID)Ctx;
  MmioWrite32((UINTN)Phys,V);
}
STATIC UINTN HostAddress(j250f_region Region, uint32_t Offset) {
  return (UINTN)(Region==J250F_REGION_HC ? J250F_HC_PHYS : J250F_CORE_PHYS) + Offset;
}
STATIC uint8_t R8(void *Ctx,j250f_region Region,uint32_t Offset) {
  (VOID)Ctx;return MmioRead8(HostAddress(Region,Offset));
}
STATIC uint16_t R16(void *Ctx,j250f_region Region,uint32_t Offset) {
  (VOID)Ctx;return MmioRead16(HostAddress(Region,Offset));
}
STATIC uint32_t R32(void *Ctx,j250f_region Region,uint32_t Offset) {
  (VOID)Ctx;return MmioRead32(HostAddress(Region,Offset));
}
STATIC void W8(void *Ctx,j250f_region Region,uint32_t Offset,uint8_t V) {
  (VOID)Ctx;MmioWrite8(HostAddress(Region,Offset),V);
}
STATIC void W16(void *Ctx,j250f_region Region,uint32_t Offset,uint16_t V) {
  (VOID)Ctx;MmioWrite16(HostAddress(Region,Offset),V);
}
STATIC void W32(void *Ctx,j250f_region Region,uint32_t Offset,uint32_t V) {
  (VOID)Ctx;MmioWrite32(HostAddress(Region,Offset),V);
}
STATIC void Barrier(void *Ctx) { (VOID)Ctx; MemoryFence(); }
STATIC void Delay(void *Ctx,uint32_t Us) { (VOID)Ctx; MicroSecondDelay(Us); }
STATIC int Rails(void *Ctx,int On,uint32_t Vdd,uint32_t Vio) {
  (VOID)Ctx;
#ifdef J250F_ALLOW_LK_POWER_HANDOFF
  if (mPower==NULL) {
    // EXPERIMENTAL: LK/ABL has already powered the always-on eMMC rails.
    // Never attempt to turn off rails that firmware has not taken ownership of.
    // Confirm this invariant on the target before enabling the build flag.
    (VOID)Vdd;(VOID)Vio;
    return On ? 0 : -1;
  }
#endif
  if (mPower==NULL || mPower->SetRails==NULL) return -1;
  return EFI_ERROR(mPower->SetRails(mPower,On!=0,Vdd,Vio))?-1:0;
}
STATIC int GpllReady(void *Ctx) {
  (VOID)Ctx;
#ifdef J250F_ALLOW_LK_POWER_HANDOFF
  if (mPower==NULL) {
    // At least verify hardware reports GPLL0 active; still not a PMIC check.
    return (MmioRead32((UINTN)J250F_GCC_PHYS+0x21000u) & (1u<<30)) ? 0 : -1;
  }
#endif
  if (mPower==NULL || mPower->Gpll0Ready==NULL) return -1;
  return EFI_ERROR(mPower->Gpll0Ready(mPower))?-1:0;
}
STATIC int Clk(void *Ctx,uint32_t Hz) {
  (VOID)Ctx;return j250f_gcc_sdcc1_clock(&mBoard,Hz);
}
STATIC int Pins(void *Ctx,int Active) {
  (VOID)Ctx;return j250f_tlmm_sdcc1_pins(&mBoard,Active);
}
STATIC const j250f_ops mOps={ R8,R16,R32,W8,W16,W32,Barrier,Delay,Clk,Rails,Pins };

EFI_STATUS EFIAPI J250fLogBoardWrite(EFI_LBA Lba, CONST VOID *Buffer) {
  int Result;
  /* CACHE_CTRL must be zero: readback is not proof of power-loss durability
     with the eMMC volatile cache enabled. Do not change card configuration. */
  if (!Buffer || Lba > MAX_UINT32 || !mHost.card_ready ||
      mHost.ext_csd[33] != 0)
    return EFI_UNSUPPORTED;
  Result = j250f_log_write_sector(&mHost, (UINT32)Lba, Buffer);
  return Result == J250F_OK ? EFI_SUCCESS :
         Result == J250F_E_TIMEOUT ? EFI_TIMEOUT : EFI_DEVICE_ERROR;
}

EFI_STATUS EFIAPI J250fGptBoardWrite(EFI_LBA Lba, CONST VOID *Buffer) {
  UINT32 Speed = mHost.frequency_hz;
  EFI_STATUS Status;
  int Result;
  CHAR8 Text[160];
  UINTN Len;

  if (!mHost.card_ready || (mHost.io.read32(mHost.context, J250F_REGION_HC, 0x24) & 3u))
    return EFI_NOT_READY;
  Result = j250f_set_frequency(&mHost, J250F_IDENT_CLOCK_HZ);
  if (Result == J250F_OK) {
    Status = J250fLogBoardWrite(Lba, Buffer);
  } else {
    Status = EFI_DEVICE_ERROR;
  }
  Len = AsciiSPrint(Text, sizeof(Text),
    "[GPT] write LBA %Lu: %r (clock rc=%d CMD%u IRQ=%08x R1=%08x)\r\n",
    (UINT64)Lba, Status, Result, (UINT32)mHost.last_command,
    mHost.last_interrupt, mHost.last_r1);
  J250fRamLogWrite(Text, Len);
  Result = j250f_set_frequency(&mHost, Speed);
  if (Result != J250F_OK) {
    mHost.card_ready = 0;
    if (!EFI_ERROR(Status)) Status = EFI_DEVICE_ERROR;
  }
  return Status;
}

STATIC EFI_STATUS EFIAPI ReadMmc (VOID *Device, EFI_LBA Lba,
                                  UINTN Count, VOID *Buffer) {
  UINT8 *Dst=(UINT8*)Buffer;
  if (Device!=&mHost || !mHost.card_ready) return EFI_NOT_READY;
  if ((UINT64)Lba > UINT32_MAX || Count>UINT32_MAX) return EFI_INVALID_PARAMETER;
  if (Lba > mHost.capacity_sectors || Count>(UINTN)(mHost.capacity_sectors-(UINT32)Lba))
    return EFI_INVALID_PARAMETER;
  while (Count) {
    UINT32 Chunk=(Count>128u)?128u:(UINT32)Count;
    BOOLEAN MultiRead=mHost.multi_read!=0;
    int Result=j250f_read_blocks(&mHost,(UINT32)Lba,Chunk,Dst);
    if (MultiRead && !mHost.multi_read) {
      CHAR8 Text[96];
      UINTN Len=AsciiSPrint(Text,sizeof(Text),
        "J250F eMMC: CMD18 disabled at LBA %Lu, read status %d\r\n",(UINT64)Lba,Result);
      J250fRamLogWrite(Text,Len);
    }
    if (Result!=J250F_OK && mHost.card_ready && mHost.frequency_hz==J250F_XO_CLOCK_HZ) {
      DEBUG((DEBUG_WARN,"J250F eMMC: retrying read at 400 kHz after transfer error %d\n",Result));
      mHost.multi_read=0;
      Result=j250f_set_frequency(&mHost,J250F_IDENT_CLOCK_HZ);
      if (Result==J250F_OK) {
        Result=j250f_read_blocks(&mHost,(UINT32)Lba,Chunk,Dst);
      } else {
        mHost.card_ready=0;
      }
    }
    if (Result!=J250F_OK) {
      DEBUG((DEBUG_ERROR,"J250F eMMC: read LBA=%Lu count=%u status=%d IRQ=0x%x R1=0x%x\n",
             (UINT64)Lba,Chunk,Result,mHost.last_interrupt,mHost.last_r1));
      return Result==J250F_E_TIMEOUT?EFI_TIMEOUT:EFI_DEVICE_ERROR;
    }
    Count-=Chunk;Lba+=Chunk;Dst+=(UINTN)Chunk*J250F_BLOCK_SIZE;
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI J250fLkBoardOpen(OUT J250F_LK_DISK *Disk) {
  EFI_STATUS Status;
  UINT8 Sector0[J250F_BLOCK_SIZE];
  BOOLEAN WideBus;
  int Result;
  if (Disk==NULL) return EFI_INVALID_PARAMETER;
  ZeroMem(Disk,sizeof(*Disk));
  Status=gBS->LocateProtocol(&gJ250fEmmcPowerProtocolGuid,NULL,(VOID**)&mPower);
  if (EFI_ERROR(Status)) {
#ifndef J250F_ALLOW_LK_POWER_HANDOFF
    DEBUG((DEBUG_ERROR,"J250F eMMC: PM8917 power provider missing (%r)\n",Status));
    return Status;
#else
    DEBUG((DEBUG_WARN,"J250F eMMC: EXPERIMENTAL LK pre-powered rails mode; no PMIC verification\n"));
    mPower=NULL;
#endif
  }
  if (mPower!=NULL) {
    if (mPower->SetRails==NULL || mPower->Gpll0Ready==NULL) return EFI_UNSUPPORTED;
    Status=mPower->SetRails(mPower,TRUE,J250F_VDD_UV,J250F_VQMMC_UV);
    if (EFI_ERROR(Status)) return Status;
  }
  // The opt-in LK handoff mode only works if original boot firmware kept
  // eMMC VDD=2.9V/VQMMC=1.8V powered; the subsequent card response proves it.
  ZeroMem(&mBoard,sizeof(mBoard));
  mBoard.reg_read32=RegRead32;
  mBoard.reg_write32=RegWrite32;
  mBoard.barrier=Barrier;
  mBoard.delay_us=Delay;
  mBoard.gpll0_power_ready=GpllReady;
  Result=j250f_tlmm_sdcc1_pins(&mBoard,1);
  if (Result) {DEBUG((DEBUG_ERROR,"J250F eMMC: SDC1 TLMM init failed\n"));return EFI_DEVICE_ERROR;}
  Result=j250f_init_host(&mHost,&mOps,NULL);
  {
    CHAR8 Text[128];
    UINTN Len=AsciiSPrint(Text,sizeof(Text),
      "HOST_SETUP HC2=%04x GCCCFG=%08x TLMM=%08x\r\n",
      (UINT32)MmioRead16((UINTN)J250F_HC_PHYS+0x3Eu),
      MmioRead32((UINTN)J250F_GCC_PHYS+0x42008u),
      MmioRead32((UINTN)J250F_TLMM_PHYS+0x10A000u));
    SerialPortWrite((UINT8*)Text,Len);
  }
  if (Result==J250F_OK) {
    J250fEmmcDebugAttach(&mHost);
#if defined(J250F_ADB_RAM_EXECUTION)
    mExtCsdTracePhases=0;
    mHost.diagnostic_ext_csd=CaptureExtCsd;
#endif
    Result=j250f_init_card(&mHost);
#if defined(J250F_ADB_RAM_EXECUTION)
    mHost.diagnostic_ext_csd=NULL;
    LogExtCsd(Result);
#endif
  }
  if (Result!=J250F_OK) {
    CHAR8 Text[384];
    UINTN Len;
    Len=AsciiSPrint(Text,sizeof(Text),
      "Card init result=%d CMD=%u IRQ=%08x R1=%08x\r\nSTATE_BEFORE_RESET=%08x\r\nVENDOR=%08x DLL=%08x CLK=%04x\r\n",
      Result,(UINT32)mHost.last_command,mHost.last_interrupt,mHost.last_r1,mHost.last_present,
      mHost.last_vendor,mHost.last_dll,(UINT32)mHost.last_clock);
    SerialPortWrite((UINT8*)Text,Len);
    DEBUG((DEBUG_ERROR,"J250F eMMC: CMD init failed=%d IRQ=0x%x R1=0x%x\n",
      Result,mHost.last_interrupt,mHost.last_r1));
    return Result==J250F_E_TIMEOUT?EFI_TIMEOUT:EFI_DEVICE_ERROR;
  }
  j250f_allow_writes(&mHost,0);
  if (!mHost.capacity_sectors) return EFI_DEVICE_ERROR;
  {
    CHAR8 Text[256];
    UINTN Len=AsciiSPrint(Text,sizeof(Text),
      "eMMC IDENTIFIED: %u sectors (%u MiB)\r\nCID=%08x %08x %08x %08x\r\nReading sector 0...\r\n",
      mHost.capacity_sectors,mHost.capacity_sectors/2048,
      mHost.cid[0],mHost.cid[1],mHost.cid[2],mHost.cid[3]);
    SerialPortWrite((UINT8*)Text,Len);
  }
  // Prove a physical read before exposing a UEFI disk/partition map.
  Status=ReadMmc(&mHost,0,1,Sector0);
  if (EFI_ERROR(Status)) {
    DEBUG((DEBUG_ERROR,"J250F eMMC: LBA0 read failed: %r\n",Status));
    return Status;
  }
  DEBUG((DEBUG_INFO,"J250F eMMC: identified %u x 512; sector0=%02x %02x GPT/MBR signature=%02x%02x\n",
    mHost.capacity_sectors, Sector0[0],Sector0[1],Sector0[511],Sector0[510]));
  Result=j250f_enable_xo_transfer_clock(&mHost);
  if (Result!=J250F_OK) {
    DEBUG((DEBUG_ERROR,"J250F eMMC: transfer clock verification failed: %d\n",Result));
    return Result==J250F_E_TIMEOUT?EFI_TIMEOUT:EFI_DEVICE_ERROR;
  }
  WideBus=(MmioRead8((UINTN)J250F_HC_PHYS+0x28u)&0x20u)!=0;
  if (WideBus && mHost.frequency_hz==J250F_XO_CLOCK_HZ) {
    Result=j250f_enable_multi_read(&mHost);
    if (Result!=J250F_OK)
      return Result==J250F_E_TIMEOUT?EFI_TIMEOUT:EFI_DEVICE_ERROR;
  }
  {
    CHAR8 Text[96];
    UINTN Len=AsciiSPrint(Text,sizeof(Text),
      "J250F eMMC: %u-bit %u Hz, %a reads\r\n",
      WideBus?8u:1u,mHost.frequency_hz,mHost.multi_read?"CMD18":"CMD17");
    SerialPortWrite((UINT8*)Text,Len);
    J250fRamLogWrite(Text,Len);
  }
  Disk->Device=&mHost;
  Disk->NumberOfBlocks=mHost.capacity_sectors;
  Disk->BlockSize=J250F_BLOCK_SIZE;
  Disk->IoAlignment=1; // polled programmed-I/O, no DMA alignment restriction
  Disk->ReadBlocks=ReadMmc;
  return EFI_SUCCESS;
}

/* Experimental USB diagnostics: no MMC writes or arbitrary MMIO. */
EFI_STATUS EFIAPI J250fUsbDiagCommand(UINT16 Request,UINT16 Value,
  UINT16 Index,VOID *Output,UINTN *Length){
  UINT32 *V=(UINT32*)Output;
  UINT32 Hz=0;
  int Result=J250F_E_NOT_READY;

  (VOID)Index;
  if(Output==NULL||Length==NULL)return EFI_INVALID_PARAMETER;
  if(Request==0x70){
    STATIC CONST UINT8 Hello[12]={'J','2','5','0','F','/','U','S','B','/','1',0};
    if(*Length<sizeof(Hello))return EFI_BUFFER_TOO_SMALL;
    CopyMem(Output,Hello,sizeof(Hello));*Length=sizeof(Hello);return EFI_SUCCESS;
  }
  if(Request!=0x71&&Request!=0x72)return EFI_UNSUPPORTED;
  if(*Length<64)return EFI_BUFFER_TOO_SMALL;
  if(Request==0x72){
    if(Value==1)Hz=400000u;
    else return EFI_INVALID_PARAMETER;
    if (EFI_ERROR(J250fEmmcSetClock(Hz))) return EFI_NOT_READY;
    Result=(int)J250F_E_IO;
    { EFI_STATUS S=J250fEmmcTry(FALSE);
      if(S==EFI_ACCESS_DENIED)return S;
      Result=!EFI_ERROR(S)?J250F_OK:(S==EFI_TIMEOUT?J250F_E_TIMEOUT:J250F_E_IO);
    }
  }
  V[0]=0x4742444au;
  V[1]=1u;
  V[2]=(Request==0x72)?(UINT32)Result:0u;
  V[3]=mHost.host_ready;
  V[4]=mHost.card_ready;
  V[5]=mHost.frequency_hz;
  V[6]=mHost.last_command;
  V[7]=mHost.last_interrupt;
  V[8]=mHost.last_r1;
  V[9]=mHost.last_present;
  V[10]=mHost.last_vendor;
  V[11]=mHost.last_dll;
  V[12]=mHost.last_clock;
  V[13]=MmioRead32((UINTN)J250F_HC_PHYS+0x30u);
  V[14]=MmioRead32((UINTN)J250F_HC_PHYS+0x24u);
  V[15]=MmioRead32((UINTN)J250F_HC_PHYS+0x10cu);
  *Length=64;
  return EFI_SUCCESS;
}

EFI_STATUS J250fEmmcGetCid(UINT32 *Cid){
  if(!mHost.cid_valid)return EFI_NOT_READY;
  CopyMem(Cid,mHost.cid,sizeof(mHost.cid));return EFI_SUCCESS;
}
UINT32 J250fEmmcAttempts(VOID){return mProbeCount;}
EFI_STATUS J250fEmmcSetClock(UINT32 Hz){
  if(Hz!=144000u&&Hz!=400000u)return EFI_INVALID_PARAMETER;
  if(!mHost.host_ready||mHost.card_ready||
     (MmioRead32(J250F_HC_PHYS+0x24u)&3u))return EFI_NOT_READY;
  return j250f_set_frequency(&mHost,Hz)==J250F_OK?EFI_SUCCESS:EFI_DEVICE_ERROR;
}
EFI_STATUS J250fEmmcTry(BOOLEAN IdentifyOnly){
  int R;
  if(!mHost.host_ready||mHost.card_ready||mProbeCount>=32u)return EFI_ACCESS_DENIED;
  mProbeCount++;
  j250f_allow_writes(&mHost,0);
  R=IdentifyOnly?j250f_identify_card(&mHost):j250f_init_card(&mHost);
  j250f_allow_writes(&mHost,0);
  return R==J250F_OK?EFI_SUCCESS:(R==J250F_E_TIMEOUT?EFI_TIMEOUT:EFI_DEVICE_ERROR);
}
