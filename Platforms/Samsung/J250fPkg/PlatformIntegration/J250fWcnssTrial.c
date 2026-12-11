/* SPDX-License-Identifier: GPL-2.0-only */
/* Build-221 opt-in experiment. No ACPI device, DMA, NV, or radio operation.
 * Uses the same live RPM session as J250fPowerDxe, never opens a second one.
 */
#include <Uefi.h>
#if defined(J250F_WCNSS_TRIAL) && J250F_WCNSS_TRIAL
#include <Guid/EventGroup.h>
#include <Library/ArmSmcLib.h>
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
#define REPORT_ADDR 0xD9000000U
#define REPORT_WORDS 128U
#define TRIAL_MAGIC 0x33574E4AU /* JNW3 */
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
extern EFI_STATUS J250fRpmGetSmem(UINTN *Base,UINT32 *Size);
extern EFI_STATUS J250fWcnssTrialSharedL5(VOID);
STATIC volatile UINT32 *mReport;
STATIC VOID FlushReport(VOID){WriteBackInvalidateDataCacheRange((VOID *)(UINTN)REPORT_ADDR,REPORT_WORDS*sizeof(UINT32));}
STATIC VOID Mark(VOID *Unused,uint32_t Stage,uint32_t Value){
  UINT32 N;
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
STATIC EFI_STATUS ReadImage(VOID **Data,UINTN *Size){
  EFI_HANDLE *Handles=NULL;UINTN Count=0,J;EFI_STATUS S;*Data=NULL;*Size=0;
  S=gBS->LocateHandleBuffer(ByProtocol,&gEfiSimpleFileSystemProtocolGuid,NULL,&Count,&Handles);
  if(EFI_ERROR(S))return S;S=EFI_NOT_FOUND;
  for(J=0;J<Count;J++){
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;EFI_FILE_PROTOCOL *Root,*File;VOID *P;UINTN N;
    if(EFI_ERROR(gBS->HandleProtocol(Handles[J],&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs)))continue;
    if(EFI_ERROR(Fs->OpenVolume(Fs,&Root)))continue;
    S=Root->Open(Root,&File,L"\\J250F-WCNSS-TRIAL.bin",EFI_FILE_MODE_READ,0);Root->Close(Root);
    if(EFI_ERROR(S)){S=EFI_NOT_FOUND;continue;}
    P=AllocatePool(MAX_IMAGE+1U);if(!P){File->Close(File);S=EFI_OUT_OF_RESOURCES;break;}
    N=MAX_IMAGE+1U;S=File->Read(File,&N,P);File->Close(File);
    if(EFI_ERROR(S)||N>MAX_IMAGE){FreePool(P);if(!EFI_ERROR(S))S=EFI_BAD_BUFFER_SIZE;break;}
    *Data=P;*Size=N;S=EFI_SUCCESS;break;
  }FreePool(Handles);return S;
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
  struct wt_power_state Ps={0};struct wt_chan Chan={0};
  EFI_PHYSICAL_ADDRESS Metadata=0xffffffffU;UINTN Pages=0,Base=0,Size=0,J;
  VOID *Data=NULL;UINT32 Saved=0,Version=0,Secure=0;EFI_STATUS S;int Rc=0;BOOLEAN Clocks=FALSE,NeedStop=FALSE,StopOk=TRUE;
  (VOID)Unused;gBS->CloseEvent(Event);
  if(!Reserved(REPORT_ADDR,REPORT_WORDS*4U)){DEBUG((DEBUG_ERROR,"[WCNSS/0.03] report not reserved; untouched\n"));return;}
  mReport=(VOID *)(UINTN)REPORT_ADDR;ZeroMem((VOID *)mReport,REPORT_WORDS*4U);mReport[0]=TRIAL_MAGIC;mReport[1]=3;Mark(NULL,1,0);
  S=ReadImage(&Data,&Size);if(EFI_ERROR(S)){Mark(NULL,2,(UINT32)S);return;}
  Mark(NULL,3,(UINT32)Size);
  Rc=wcnss_parse_package(Data,Size,&Image);if(Rc){Mark(NULL,4,(UINT32)Rc);goto Done;}
  if(!Reserved(WCNSS_FW_BASE,WCNSS_FW_SIZE)){Mark(NULL,5,0xffffffffU);goto Done;}
  Mark(NULL,5,Image.plan.size);
  S=J250fRpmGetSmem(&Base,&Io.size);if(EFI_ERROR(S)||Base>MAX_UINT32){Mark(NULL,6,(UINT32)S);goto Done;}
  Io.base=(UINT32)Base;Mark(NULL,6,Io.base);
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
  Rc=wt_open(&Io,&Chan);Mark(NULL,29,(UINT32)Rc);if(Rc)goto Done;
  Rc=wt_version(&Io,&Chan,&Version);if(Rc){Mark(NULL,30,(UINT32)Rc);goto Done;}
  mReport[7]=Version;Mark(NULL,30,Version);
  /* Do not continue into a new Windows session with this experimental peer
   * running. Leave all RF calibration and the data plane untouched. */
Done:
  if(Chan.owned){Rc=wt_close(&Io,&Chan);Mark(NULL,31,(UINT32)Rc);}
  if(NeedStop){StopOk=CallOk(PAS_STOP,1,WCNSS_PAS_ID,0,0);Secure=mReport[6];Mark(NULL,32,StopOk?0:Secure?Secure:0xffffffffU);}
  if(StopOk){wt_restore_pins(&Power,&Ps);if(Pages)gBS->FreePages(Metadata,Pages);if(Clocks)MmioAnd32(CLOCK_VOTE,~(CRYPTO_MASK&~Saved));}
  if(Data)FreePool(Data);
  if(!StopOk){Mark(NULL,34,0xffffffffU);/* Never hand a partially started radio to Windows. */
    gRT->ResetSystem(EfiResetShutdown,EFI_DEVICE_ERROR,0,NULL);CpuDeadLoop();}
  Mark(NULL,33,mReport[7]?1:0);
  /* New RPM votes are intentionally retained until cold power-off, because
   * the inherited APPS votes cannot safely be reconstructed. */
}
EFI_STATUS J250fWcnssTrialRegister(VOID){EFI_EVENT Event;return gBS->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,RunTrial,NULL,&gEfiEndOfDxeEventGroupGuid,&Event);}
#endif
