/* SPDX-License-Identifier: GPL-2.0-only */
/* Build-221 opt-in experiment. No ACPI device, DMA, NV, or radio operation.
 * Uses the same live RPM session as J250fPowerDxe, never opens a second one.
 */
#include <Uefi.h>
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
#include <Guid/EventGroup.h>
#include <J250fRamLog.h>
#include <Library/PrintLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseCryptLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include "RpmSmd.h"
#include "wcnss_image.h"
#include "WcnssTrialCore.h"
#include "../J250fEmmcDxe/J250fDvfs.h"
#define REPORT_ADDR 0xD9000000U
#define REPORT_WORDS 128U
#define TRIAL_MAGIC 0x33574E4AU /* JNW3 */
#define LIVE_STAGE 56U
#define LIVE_VALUE 0x4556494CU /* LIVE */
#define LIVE_SMEM_BASE 0x86300000U
#define LIVE_SMEM_SIZE 0x00100000U
/* Experimental handoff is doubly opt-in: trial image plus exact marker. */
STATIC CONST CHAR8 mLiveMarker[] = "J250F-LIVE-VERSION-ONLY-V1";
#define MAX_IMAGE (20U+WCNSS_MAX_METADATA+WCNSS_FW_SIZE)
#define PAS_QUERY 0x82000601U
#define PAS_INIT  0x02000201U
#define PAS_MEM   0x02000202U
#define PAS_START 0x02000205U
#define PAS_STOP  0x02000206U
#define CRYPTO_CFG 0x01816008U
#define CRYPTO_CBCR 0x0181601CU
#define CRYPTO_AXI 0x01816020U
#define CRYPTO_AHB 0x01816024U
#define CLOCK_VOTE 0x01845004U
#define CRYPTO_MASK 7U
#define STOCK_NV_SIZE 29816U
#define NV_FRAGMENT_SIZE 3072U
#define NV_REQUEST 0x01000002U
#define NV_RESPONSE 0x01000003U
#define CBC_COMPLETE 0x0100000cU
#define NV_WAIT_FOR_CBC 2U
#define STOCK_MAC_CFG_SIZE 2108U
#define LIVE_MAC_OFFSET 1024U
#define MAC_START_RSP_SIZE 144U
/* SM-J250F stock J250FXWU2ATL1 system firmware, without repackaging. */
STATIC CONST UINT8 mStockNvSha256[32] = {
  0x97,0x37,0xfe,0x2c,0x3f,0x47,0xff,0x42,
  0x0d,0xee,0x6e,0xb6,0x75,0xd4,0xf2,0xd7,
  0xf5,0xd0,0xa1,0xc4,0xa5,0xe8,0x32,0x1d,
  0x56,0x0e,0x0d,0xb5,0x3f,0x73,0xb5,0xca
};
/* J250FXWU2ATL1 startup TLVs, with a locally administered test MAC. */
STATIC CONST UINT8 mStockMacCfgSha256[32] = {
  0x40,0x84,0x5d,0xa8,0xff,0xf5,0x6a,0xe4,
  0xfb,0x83,0xf6,0x5b,0xe6,0xfa,0x54,0x88,
  0xfb,0x2f,0xb3,0x13,0xe6,0x9a,0xdd,0x5e,
  0x0b,0x2f,0x44,0x2a,0x6f,0xd8,0xc0,0xf8
};
extern EFI_STATUS J250fRpmGetSmem(UINTN *Base,UINT32 *Size);
extern EFI_STATUS J250fWcnssTrialSharedL5(VOID);
STATIC volatile UINT32 *mReport;
STATIC VOID FlushReport(VOID){WriteBackInvalidateDataCacheRange((VOID *)(UINTN)REPORT_ADDR,REPORT_WORDS*sizeof(UINT32));}
STATIC VOID Mark(VOID *Unused,uint32_t Stage,uint32_t Value){
  UINT32 N;
  CHAR8 Line[64];
  UINTN Length=AsciiSPrint(Line,sizeof(Line),"[WCNSS] stage=%u value=%08x\r\n",Stage,Value);
  J250fRamLogWrite(Line,Length);
  (VOID)Unused;
  if(mReport){N=mReport[2];if(N<(REPORT_WORDS-8)/2){mReport[8+N*2]=Stage;mReport[9+N*2]=Value;mReport[2]=N+1;}mReport[3]=Stage;mReport[4]=Value;FlushReport();}
  DEBUG((DEBUG_WARN,"[WCNSS/0.03] stage=%u value=0x%08x\n",Stage,Value));
}
STATIC BOOLEAN Reserved(UINT64 Base,UINT64 Bytes){
  EFI_MEMORY_DESCRIPTOR *Map,*D;UINTN Size=0,Key,Desc,Off,Cap;UINT32 Ver;EFI_STATUS S;BOOLEAN Found=FALSE;
  S=gBS->GetMemoryMap(&Size,NULL,&Key,&Desc,&Ver);
  if(S!=EFI_BUFFER_TOO_SMALL||Desc<sizeof(EFI_MEMORY_DESCRIPTOR)||Size>0x40000U)return FALSE;
  Cap=Size+Desc*16;Map=AllocatePool(Cap);if(!Map)return FALSE;
  Size=Cap;S=gBS->GetMemoryMap(&Size,Map,&Key,&Desc,&Ver);
  if(!EFI_ERROR(S)&&Desc>=sizeof(EFI_MEMORY_DESCRIPTOR))for(Off=0;Off+Desc<=Size;Off+=Desc){
    UINT64 End;D=(EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map+Off);
    if(D->Type!=EfiReservedMemoryType||D->NumberOfPages>(MAX_UINT64>>12))continue;
    End=D->PhysicalStart+(D->NumberOfPages<<12);
    if(End>=D->PhysicalStart&&Base>=D->PhysicalStart&&Base<=End&&Bytes<=End-Base){Found=TRUE;break;}
  }
  FreePool(Map);return Found;
}
STATIC UINT32 Read32(VOID *C,uint32_t A){(VOID)C;return MmioRead32(A);}
STATIC UINT8 Read8(VOID *C,uint32_t A){(VOID)C;return MmioRead8(A);}
STATIC VOID Write32(VOID *C,uint32_t A,uint32_t V){(VOID)C;MmioWrite32(A,V);}
STATIC VOID Write8(VOID *C,uint32_t A,uint8_t V){(VOID)C;MmioWrite8(A,V);}
STATIC VOID Fence(VOID *C){(VOID)C;MemoryFence();}
STATIC VOID Delay(VOID *C,uint32_t Us){(VOID)C;MicroSecondDelay(Us);}
STATIC int Vote(VOID *C,uint32_t Type,uint32_t Id,CONST uint32_t *K,CONST uint32_t *V,size_t N){(VOID)C;EFI_STATUS S=J250fRpmVote(Type,Id,K,V,N);return EFI_ERROR(S)?(int)S:0;}
STATIC int SharedL5(VOID *C){(VOID)C;return (int)J250fWcnssTrialSharedL5();}
STATIC UINT32 Scm(UINT32 Fn,UINT32 Info,UINT32 A,UINT32 B,UINT32 C,UINT32 *Secure){
  ARM_SMC_ARGS Args={0};UINTN N;
  Args.Arg0=Fn;Args.Arg1=Info;Args.Arg2=A;Args.Arg3=B;Args.Arg4=C;
  /* Match the owner's tested ADSP SCM ABI. Preserve the continuation registers. */
  for(N=0;N<64;N++){ArmCallSmc(&Args);if(Args.Arg0!=1)break;}
  *Secure=(UINT32)Args.Arg1;
  if(mReport){mReport[5]=(UINT32)Args.Arg0;mReport[6]=*Secure;FlushReport();}
  Mark(NULL,40,Fn);Mark(NULL,41,(UINT32)Args.Arg0);Mark(NULL,42,*Secure);
  return (UINT32)Args.Arg0;
}
STATIC BOOLEAN CallOk(UINT32 Fn,UINT32 Info,UINT32 A,UINT32 B,UINT32 C){UINT32 Secure;return Scm(Fn,Info,A,B,C,&Secure)==0&&Secure==0;}
STATIC BOOLEAN Available(UINT32 Fn){UINT32 Secure;return Scm(PAS_QUERY,1,Fn,0,0,&Secure)==0&&Secure==1;}
STATIC EFI_STATUS ReadFile(CONST CHAR16 *Name,UINTN Limit,VOID **Data,UINTN *Size){
  EFI_HANDLE *Handles=NULL;UINTN Count=0,J;EFI_STATUS S;*Data=NULL;*Size=0;
  S=gBS->LocateHandleBuffer(ByProtocol,&gEfiSimpleFileSystemProtocolGuid,NULL,&Count,&Handles);
  if(EFI_ERROR(S))return S;S=EFI_NOT_FOUND;
  for(J=0;J<Count;J++){
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;EFI_FILE_PROTOCOL *Root,*File;VOID *P;UINTN N;
    if(EFI_ERROR(gBS->HandleProtocol(Handles[J],&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs)))continue;
    if(EFI_ERROR(Fs->OpenVolume(Fs,&Root)))continue;
    S=Root->Open(Root,&File,(CHAR16 *)Name,EFI_FILE_MODE_READ,0);Root->Close(Root);
    if(EFI_ERROR(S)){S=EFI_NOT_FOUND;continue;}
    P=AllocatePool(Limit+1U);if(!P){File->Close(File);S=EFI_OUT_OF_RESOURCES;break;}
    N=Limit+1U;S=File->Read(File,&N,P);File->Close(File);
    if(EFI_ERROR(S)||N>Limit){FreePool(P);if(!EFI_ERROR(S))S=EFI_BAD_BUFFER_SIZE;break;}
    *Data=P;*Size=N;S=EFI_SUCCESS;break;
  }FreePool(Handles);return S;
}

/* The live WCNSS handoff already holds PM8917 L7 at 1.8 V and S2 at
 * TURBO. A missing marker leaves the boot clock unchanged. */
STATIC VOID ArmClockTrial(VOID) {
  STATIC CONST CHAR8 Token[] = "J250F-CPU-THERMAL-V1";
  VOID *Data = NULL;
  UINTN Size = 0;
  if (!Reserved(J250F_FREQ_REPORT,4096U)) return;
  if (EFI_ERROR(ReadFile(L"\\J250F-CPU.bin",sizeof(Token)-1,&Data,&Size))) return;
  if (Size == sizeof(Token)-1 && CompareMem(Data,Token,Size)==0) {
    ZeroMem((VOID *)(UINTN)J250F_FREQ_REPORT,64);
    *(volatile UINT32 *)(UINTN)J250F_FREQ_REPORT = J250F_FREQ_ENABLE;
    WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_FREQ_REPORT,64);
  }
  FreePool(Data);
}

STATIC int WaitForWlanControl(CONST struct wt_io *Io,struct wt_chan *Wlan){
  int Rc;
  for (UINTN Attempt = 0; Attempt < 5000; ++Attempt) {
    Rc = wt_find(Io,"WLAN_CTRL",Wlan);
    if (Rc == WT_OK) {
      Mark(NULL,47,Wlan->local);
      return WT_OK;
    }
    if (Rc != WT_WAIT && Rc != WT_MISSING) return Rc;
    MicroSecondDelay(1000);
  }
  return WT_TIMEOUT;
}

STATIC int SendStockNv(CONST struct wt_io *Io,struct wt_chan *Chan,
                       CONST UINT8 *Nv,UINT8 *Packet,struct wt_chan *Wlan){
  UINT32 Length,Header[4],Bytes,Offset = 4;
  UINT32 Fragment = 0;
  BOOLEAN Acknowledged = FALSE,CbcDone = FALSE;
  int Rc;
  while (Offset < STOCK_NV_SIZE) {
    Bytes = MIN(NV_FRAGMENT_SIZE,STOCK_NV_SIZE - Offset);
    Header[0] = NV_REQUEST;
    Header[1] = sizeof(Header) + Bytes;
    Header[2] = Fragment;
    if (Offset + Bytes == STOCK_NV_SIZE) Header[2] |= BIT16;
    Header[3] = Bytes;
    CopyMem(Packet,Header,sizeof(Header));
    CopyMem(Packet + sizeof(Header),Nv + Offset,Bytes);
    for (UINTN Attempt = 0; ; ++Attempt) {
      Rc = wt_send(Io,Chan,Packet,Header[1]);
      if (Rc == WT_OK) break;
      if (Rc != WT_WAIT) return Rc;
      if (Attempt == 1999) return WT_TIMEOUT;
      MicroSecondDelay(1000);
    }
    Offset += Bytes;
    ++Fragment;
  }
  Mark(NULL,45,Fragment);
  for (UINTN Attempt = 0; Attempt < 8000; ++Attempt) {
    Rc = wt_receive(Io,Chan,Packet,NV_FRAGMENT_SIZE + sizeof(Header),&Length);
    if (Rc == WT_WAIT) {
      MicroSecondDelay(1000);
      continue;
    }
    if (Rc != WT_OK) return Rc;
    if (Length < 8 || ReadUnaligned32((CONST UINT32 *)(Packet + 4)) != Length) return WT_BAD;
    switch (ReadUnaligned32((CONST UINT32 *)Packet)) {
      case NV_RESPONSE:
        if (Length != 9) return WT_BAD;
        Mark(NULL,46,Packet[8]);
        if (Packet[8] != 1 && Packet[8] != NV_WAIT_FOR_CBC) return WT_UNSUPPORTED;
        Acknowledged = TRUE;
        if (Packet[8] == 1) CbcDone = TRUE;
        break;
      case CBC_COMPLETE:
        if (Length != 8) return WT_BAD;
        Mark(NULL,49,0);
        CbcDone = TRUE;
        break;
      default:
        break;
    }
    if (Acknowledged && CbcDone) return WaitForWlanControl(Io,Wlan);
  }
  return WT_TIMEOUT;
}
STATIC int ExchangeMac(CONST struct wt_io *Io,struct wt_chan *Wlan,
                       UINT8 *Packet,UINT32 RequestSize,UINT32 Type,UINT32 ResponseSize){
  UINT32 Length;
  int Rc;
  for (UINTN Attempt = 0; Attempt < 4000; ++Attempt) {
    Rc = wt_send(Io,Wlan,Packet,RequestSize);
    if (Rc == WT_OK) break;
    if (Rc != WT_WAIT) return Rc;
    if (Attempt == 3999) return WT_TIMEOUT;
    MicroSecondDelay(1000);
  }
  for (UINTN Attempt = 0; Attempt < 4000; ++Attempt) {
    Rc = wt_receive(Io,Wlan,Packet,NV_FRAGMENT_SIZE+16U,&Length);
    if (Rc == WT_WAIT) {
      MicroSecondDelay(1000);
      continue;
    }
    if (Rc != WT_OK) return Rc;
    if (Length < 8 || ReadUnaligned32((CONST UINT32 *)(Packet+4)) != Length) return WT_BAD;
    if (ReadUnaligned16((CONST UINT16 *)Packet) != Type) continue;
    return Length == ResponseSize ? WT_OK : WT_BAD;
  }
  return WT_TIMEOUT;
}

STATIC int TestMacStart(CONST struct wt_io *Io,struct wt_chan *Wlan,
                        CONST UINT8 *Config,UINT8 *Packet){
  UINT32 Header[4] = {0,16+STOCK_MAC_CFG_SIZE,0,STOCK_MAC_CFG_SIZE};
  int Rc = wt_open(Io,Wlan);
  Mark(NULL,51,(UINT32)Rc);
  if (Rc != WT_OK) return Rc;
  CopyMem(Packet,Header,sizeof(Header));
  CopyMem(Packet+sizeof(Header),Config,STOCK_MAC_CFG_SIZE);
  Rc = ExchangeMac(Io,Wlan,Packet,Header[1],1,MAC_START_RSP_SIZE);
  if (Rc != WT_OK) return Rc;
  UINT16 Status = ReadUnaligned16((CONST UINT16 *)(Packet+8));
  Mark(NULL,52,Status);
  Mark(NULL,53,ReadUnaligned32((CONST UINT32 *)(Packet+12)));
  if (Status != 0) return WT_UNSUPPORTED;
  Header[0] = 2;
  Header[1] = 12;
  Header[2] = 0;
  CopyMem(Packet,Header,12);
  Rc = ExchangeMac(Io,Wlan,Packet,12,3,12);
  if (Rc != WT_OK) return Rc;
  Status = (UINT16)ReadUnaligned32((CONST UINT32 *)(Packet+8));
  Mark(NULL,54,ReadUnaligned32((CONST UINT32 *)(Packet+8)));
  return Status == 0 ? WT_OK : WT_UNSUPPORTED;
}
STATIC EFI_STATUS CryptoOn(UINT32 *Saved){UINTN J;
  if((MmioRead32(CRYPTO_CFG)&0x371fU)!=0x109U)return EFI_UNSUPPORTED;
  *Saved=MmioRead32(CLOCK_VOTE);MmioOr32(CLOCK_VOTE,CRYPTO_MASK);
  for(J=0;J<1000;J++){if(!((MmioRead32(CRYPTO_CBCR)|MmioRead32(CRYPTO_AXI)|MmioRead32(CRYPTO_AHB))&BIT31))return EFI_SUCCESS;MicroSecondDelay(5);}
  MmioAnd32(CLOCK_VOTE,~(CRYPTO_MASK&~*Saved));return EFI_TIMEOUT;
}
STATIC VOID EFIAPI RunTrial(EFI_EVENT Event,VOID *Unused){
  struct wcnss_image Image;
  struct wt_io Io={NULL,0,0,Read32,Read8,Write32,Write8,Fence,Delay};
  struct wt_power Power={NULL,Read32,Write32,Vote,SharedL5,Delay,Mark};
  struct wt_power_state Ps={0};struct wt_chan Chan={0},Wlan={0};
  EFI_PHYSICAL_ADDRESS Metadata=0xffffffffU;UINTN Pages=0,Base=0,Size=0,J;
  VOID *Data=NULL,*Nv=NULL,*MacCfg=NULL,*LiveMarker=NULL;UINT8 *Packet=NULL,Digest[32];UINTN NvSize=0,MacSize=0,LiveSize=0;
  UINT32 Saved=0,Version=0,Secure=0;EFI_STATUS S;int Rc=0;BOOLEAN Clocks=FALSE,NeedStop=FALSE,StopOk=TRUE,Live=FALSE;
  J250fRamLogWrite("[WCNSS] enter\r\n",sizeof("[WCNSS] enter\r\n")-1);
  (VOID)Unused;gBS->CloseEvent(Event);
  if(!Reserved(REPORT_ADDR,4096U)){DEBUG((DEBUG_ERROR,"[WCNSS/0.03] report not reserved; untouched\n"));return;}
  mReport=(VOID *)(UINTN)REPORT_ADDR;
  ZeroMem((VOID *)mReport,4096U);
  WriteBackInvalidateDataCacheRange((VOID *)mReport,4096U);
  mReport[0]=TRIAL_MAGIC;mReport[1]=3;Mark(NULL,1,0);
  S=ReadFile(L"\\J250F-WCNSS-TRIAL.bin",MAX_IMAGE,&Data,&Size);if(EFI_ERROR(S)){Mark(NULL,2,(UINT32)S);return;}
  Mark(NULL,3,(UINT32)Size);
  Rc=wcnss_parse_package(Data,Size,&Image);if(Rc){Mark(NULL,4,(UINT32)Rc);goto Done;}
  S=ReadFile(L"\\J250F-WCNSS-LIVE.bin",sizeof(mLiveMarker)-1U,&LiveMarker,&LiveSize);
  if(S!=EFI_NOT_FOUND){
    if(EFI_ERROR(S)||LiveSize!=sizeof(mLiveMarker)-1U||
       CompareMem(LiveMarker,mLiveMarker,LiveSize)!=0){Mark(NULL,57,0xffffffffU);goto Done;}
    Live=TRUE;Mark(NULL,57,1);
  }
  /* Calibrate the live peer using only the verified stock package. MAC
   * startup remains a separate trial. */
  {
    S=ReadFile(L"\\J250F-WCNSS-NV.bin",STOCK_NV_SIZE,&Nv,&NvSize);
    if(Live&&S==EFI_NOT_FOUND){Mark(NULL,44,0xfffffffdU);goto Done;}
    if(S!=EFI_NOT_FOUND){
      if(EFI_ERROR(S)||NvSize!=STOCK_NV_SIZE||!Sha256HashAll(Nv,NvSize,Digest)||
         CompareMem(Digest,mStockNvSha256,sizeof(Digest))!=0){Mark(NULL,44,0xffffffffU);goto Done;}
      Packet=AllocatePool(NV_FRAGMENT_SIZE+16U);
      if(!Packet){Mark(NULL,44,0xfffffffeU);goto Done;}
      Mark(NULL,44,(UINT32)NvSize);
      S=ReadFile(L"\\J250F-WCNSS-MAC.bin",STOCK_MAC_CFG_SIZE,&MacCfg,&MacSize);
      if(S!=EFI_NOT_FOUND){
        if(EFI_ERROR(S)||MacSize!=STOCK_MAC_CFG_SIZE||!Sha256HashAll(MacCfg,MacSize,Digest)||
           CompareMem(Digest,mStockMacCfgSha256,sizeof(Digest))!=0){Mark(NULL,50,0xffffffffU);goto Done;}
        Mark(NULL,50,(UINT32)MacSize);
      }
    }
  }
  if(!Reserved(WCNSS_FW_BASE,WCNSS_FW_SIZE)){Mark(NULL,5,0xffffffffU);goto Done;}
  Mark(NULL,5,Image.plan.size);
  S=J250fRpmGetSmem(&Base,&Io.size);if(EFI_ERROR(S)||Base>MAX_UINT32){Mark(NULL,6,(UINT32)S);goto Done;}
  Io.base=(UINT32)Base;Mark(NULL,6,Io.base);
  if(Live&&(Io.base!=LIVE_SMEM_BASE||Io.size!=LIVE_SMEM_SIZE)){Mark(NULL,57,0xfffffffeU);goto Done;}
  Rc=wt_find(&Io,"WCNSS_CTRL",&Chan);
  /* Never reclaim an inherited active APPS or peer session. */
  if(Rc==WT_OK&&(Read32(NULL,Io.base+Chan.local)||Read32(NULL,Io.base+Chan.remote))){Mark(NULL,7,(UINT32)WT_BUSY);goto Done;}
  if(Rc!=WT_OK&&Rc!=WT_MISSING){Mark(NULL,7,(UINT32)Rc);goto Done;}Mark(NULL,7,(UINT32)Rc);
  S=CryptoOn(&Saved);if(EFI_ERROR(S)){Mark(NULL,8,(UINT32)S);goto Done;}Clocks=TRUE;Mark(NULL,8,0);
  if(!Available(PAS_INIT)||!Available(PAS_MEM)||!Available(PAS_START)||!Available(PAS_STOP)){Mark(NULL,9,0xffffffffU);goto Done;}
  /* Establish a stopped WCNSS before writing the carveout or touching RF pins. */
  if(!CallOk(PAS_STOP,1,WCNSS_PAS_ID,0,0)){Mark(NULL,9,0xfffffffeU);goto Done;}Mark(NULL,9,0);
  Rc=wt_power_on(&Power,&Ps);if(Rc){Mark(NULL,21,(UINT32)Rc);goto Done;}
  Pages=EFI_SIZE_TO_PAGES(Image.metadata_size);S=gBS->AllocatePages(AllocateMaxAddress,EfiReservedMemoryType,Pages,&Metadata);
  if(EFI_ERROR(S)){Pages=0;Mark(NULL,22,(UINT32)S);goto Done;}
  ZeroMem((VOID *)(UINTN)Metadata,EFI_PAGES_TO_SIZE(Pages));CopyMem((VOID *)(UINTN)Metadata,Image.metadata,Image.metadata_size);
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)Metadata,EFI_PAGES_TO_SIZE(Pages));
  NeedStop=TRUE;Mark(NULL,23,0);
  if(!CallOk(PAS_INIT,0x82,WCNSS_PAS_ID,(UINT32)Metadata,0)){Mark(NULL,24,0xffffffffU);goto Done;}Mark(NULL,24,0);
  if(!CallOk(PAS_MEM,3,WCNSS_PAS_ID,Image.plan.base,Image.plan.size)){Mark(NULL,25,0xffffffffU);goto Done;}Mark(NULL,25,0);
  CopyMem((VOID *)(UINTN)Image.plan.base,Image.payload,Image.plan.size);
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)Image.plan.base,Image.plan.size);Mark(NULL,26,Image.plan.size);
  if(!CallOk(PAS_START,1,WCNSS_PAS_ID,0,0)){Mark(NULL,27,0xffffffffU);goto Done;}Mark(NULL,27,0);
  /* A fresh version response is stronger evidence than PAS return alone.
   * No SMP2P allocation is guessed; if the remote needs it, stage 28 times out. */
  for(J=0;J<5000;J++){Rc=wt_find(&Io,"WCNSS_CTRL",&Chan);if(Rc!=WT_MISSING&&Rc!=WT_WAIT)break;MicroSecondDelay(1000);}
  if(Rc!=WT_OK){Mark(NULL,28,(UINT32)Rc);goto Done;}Mark(NULL,28,Chan.local);
  if(Live){
    /* Finish the stock calibration while the peer is known responsive.
     * Only transfer an empty channel so Windows needs a fresh reply. */
    Rc=wt_open(&Io,&Chan);Mark(NULL,29,(UINT32)Rc);if(Rc)goto Done;
    Rc=wt_version(&Io,&Chan,&Version);Mark(NULL,30,Version);
    if(Rc||Version!=0x02010501U){Mark(NULL,57,0xfffffffdU);goto Done;}
    Rc=SendStockNv(&Io,&Chan,Nv,Packet,&Wlan);
    Mark(NULL,48,(UINT32)Rc);if(Rc)goto Done;
    if(Read32(NULL,Io.base+Chan.local+12)!=Read32(NULL,Io.base+Chan.local+16)||
       Read32(NULL,Io.base+Chan.remote+12)!=Read32(NULL,Io.base+Chan.remote+16)){
      Mark(NULL,57,0xfffffffcU);goto Done;
    }
    if(MacCfg){
      Rc=wt_open(&Io,&Wlan);Mark(NULL,51,(UINT32)Rc);if(Rc)goto Done;
      if(Read32(NULL,Io.base+Wlan.local+12)!=Read32(NULL,Io.base+Wlan.local+16)||
         Read32(NULL,Io.base+Wlan.remote+12)!=Read32(NULL,Io.base+Wlan.remote+16)){
        Mark(NULL,57,0xfffffffbU);goto Done;
      }
      UINT32 *Config=(VOID *)(UINTN)(REPORT_ADDR+LIVE_MAC_OFFSET);
      Config[0]=Wlan.local;
      Config[1]=(UINT32)MacSize;
      CopyMem(Config+2,MacCfg,MacSize);
      WriteBackInvalidateDataCacheRange(Config,8+MacSize);
      FreePool(MacCfg);
    }
    /* Keep PAS metadata reserved and existing power/clock votes intact.
     * This deliberately transfers only a version-query opportunity, not
     * a production power lifecycle. Cold power-off is required afterward.
     * Do not enable this on any other image or with another SMD owner. */
    FreePool(Data);FreePool(LiveMarker);FreePool(Packet);FreePool(Nv);
    mReport[7]=Chan.local;
    mReport[1]=MacSize?7:6;Mark(NULL,LIVE_STAGE,LIVE_VALUE);
    if(MacSize)ArmClockTrial();
    return;
  }
  Rc=wt_open(&Io,&Chan);Mark(NULL,29,(UINT32)Rc);if(Rc)goto Done;
  Rc=wt_version(&Io,&Chan,&Version);if(Rc){Mark(NULL,30,(UINT32)Rc);goto Done;}
  mReport[7]=Version;Mark(NULL,30,Version);
  if(Nv){
    Rc=Version==0x02010501U?SendStockNv(&Io,&Chan,Nv,Packet,&Wlan):WT_UNSUPPORTED;
    Mark(NULL,48,(UINT32)Rc);
    if(Rc==WT_OK&&MacCfg){Rc=TestMacStart(&Io,&Wlan,MacCfg,Packet);Mark(NULL,55,(UINT32)Rc);}
  }
  /* WAN and WLAN channels remain exclusively owned by the trial until
   * it closes them and stops the firmware. No scan or DMA is started. */
Done:
  if(Wlan.owned)wt_close(&Io,&Wlan);
  if(Chan.owned){Rc=wt_close(&Io,&Chan);Mark(NULL,31,(UINT32)Rc);}
  if(NeedStop){StopOk=CallOk(PAS_STOP,1,WCNSS_PAS_ID,0,0);Secure=mReport[6];Mark(NULL,32,StopOk?0:Secure?Secure:0xffffffffU);}
  if(StopOk){wt_restore_pins(&Power,&Ps);if(Pages)gBS->FreePages(Metadata,Pages);if(Clocks)MmioAnd32(CLOCK_VOTE,~(CRYPTO_MASK&~Saved));}
  if(Data)FreePool(Data);
  if(Packet)FreePool(Packet);
  if(Nv)FreePool(Nv);
  if(MacCfg)FreePool(MacCfg);
  if(LiveMarker)FreePool(LiveMarker);
  if(!StopOk){Mark(NULL,34,0xffffffffU);/* Never hand a partially started radio to Windows. */
    gRT->ResetSystem(EfiResetShutdown,EFI_DEVICE_ERROR,0,NULL);CpuDeadLoop();}
  Mark(NULL,33,mReport[7]?1:0);
  /* New RPM votes are intentionally retained until cold power-off, because
   * the inherited APPS votes cannot safely be reconstructed. */
}
EFI_STATUS J250fWcnssTrialRegister(VOID){EFI_EVENT Event;return gBS->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,RunTrial,NULL,&gEfiEndOfDxeEventGroupGuid,&Event);}
#endif
