/* Real service wrappers, fake firmware tables: no device I/O or reset. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
STATIC UINT32 MockRam[0x100000 / sizeof(UINT32)];
STATIC UINT64 MockBreadcrumb[16];
#define J250F_RAMLOG_BASE ((UINTN)MockRam)
#define J250F_BREADCRUMB_BASE ((UINTN)MockBreadcrumb)
#include "../Platforms/Samsung/J250fPkg/J250fEmmcDxe/J250fHandoffTrace.c"
#define CHECK(X) do { if(!(X)) { fprintf(stderr,"FAIL %d %s\n",__LINE__,#X); exit(1); } } while(0)
STATIC EFI_BOOT_SERVICES Bs;
STATIC EFI_RUNTIME_SERVICES Rt;
STATIC EFI_SYSTEM_TABLE System;
EFI_BOOT_SERVICES *gBS=&Bs;
EFI_RUNTIME_SERVICES *gRT=&Rt;
EFI_SYSTEM_TABLE *gST=&System;
EFI_GUID gEfiLoadedImageProtocolGuid;
EFI_GUID gEfiDevicePathProtocolGuid;
EFI_GUID gJ250fDisplaySyncProtocolGuid;
VOID EFIAPI J250fPyUsbRecordEbsAttempt(VOID) {}
INTN EFIAPI CompareMem(CONST VOID *Left, CONST VOID *Right, UINTN Size) {
  return memcmp(Left, Right, Size);
}
VOID EFIAPI MemoryFence(VOID) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
STATIC BOOLEAN PanelSuppressed;
BOOLEAN EFIAPI J250fLogSuppressPanel(BOOLEAN Suppress) {
  BOOLEAN Previous = PanelSuppressed;
  PanelSuppressed = Suppress;
  return Previous;
}
BOOLEAN EFIAPI CompareGuid(CONST GUID *First, CONST GUID *Second) {
  return memcmp(First, Second, sizeof(*First)) == 0;
}
STATIC EFI_LOADED_IMAGE_PROTOCOL Info;
STATIC EFI_TPL CurrentTpl;
STATIC UINTN Loads,Starts,Exits,Resets,Messages,CrcCalls,FailCrc;
STATIC UINTN ReadTraceResets, DisplayStarts;
STATIC BOOLEAN Ready,Recurse,StartExits;
STATIC BOOLEAN InReset;
STATIC EFI_STATUS LoadResult,StartResult,ExitResult;
STATIC EFI_HANDLE Handle=(EFI_HANDLE)(UINTN)0x1234;
STATIC CHAR8 LastMessage[256];

VOID EFIAPI J250fIsoResetReadTrace(VOID) { ++ReadTraceResets; }
STATIC VOID EFIAPI BeginDisplay(VOID) {
  CHECK(PanelSuppressed);
  ++DisplayStarts;
}
STATIC J250F_DISPLAY_SYNC_PROTOCOL Display = { NULL, BeginDisplay, NULL };

UINTN EFIAPI AsciiSPrint(CHAR8 *Out,UINTN Size,CONST CHAR8 *Format,...) {
  UINTN N=strlen(Format); if(N>=Size) N=Size-1; memcpy(Out,Format,N); Out[N]=0; return N;
}
UINTN EFIAPI SerialPortWrite(UINT8 *Text,UINTN Size) {
  ++Messages; CHECK(Size<sizeof(LastMessage)); memcpy(LastMessage,Text,Size); LastMessage[Size]=0;
  if(Recurse) { EFI_HANDLE Image=NULL; Recurse=FALSE; gBS->LoadImage(FALSE,NULL,NULL,NULL,0,&Image); }
  return Size;
}
STATIC EFI_STATUS EFIAPI Locate(EFI_GUID *Guid,VOID *Registration,VOID **Out) {
  CHECK(!InReset); (VOID)Registration;
  if (Guid==&gJ250fDisplaySyncProtocolGuid) {
    *Out=&Display;
    return EFI_SUCCESS;
  }
  if (!Ready || memcmp(Guid, &mReadyGuid, sizeof(*Guid)) != 0) return EFI_NOT_FOUND;
  *Out=&Ready;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI GetInfo(EFI_HANDLE Image,EFI_GUID *Guid,VOID **Out) {
  (VOID)Image;(VOID)Guid; *Out=&Info; return EFI_SUCCESS;
}
STATIC EFI_TPL EFIAPI Raise(EFI_TPL New) { EFI_TPL Old=CurrentTpl; CurrentTpl=New; return Old; }
STATIC VOID EFIAPI Restore(EFI_TPL Old) { CurrentTpl=Old; }
STATIC EFI_STATUS EFIAPI Calculate(VOID *Data,UINTN Size,UINT32 *Out) {
  ++CrcCalls; CHECK(Size==((EFI_TABLE_HEADER *)Data)->HeaderSize); CHECK(*Out==0);
  if(CrcCalls==FailCrc) return EFI_DEVICE_ERROR; *Out=0x778899; return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI OriginalLoad(BOOLEAN Policy,EFI_HANDLE Parent,EFI_DEVICE_PATH_PROTOCOL *Path,
                                     VOID *Source,UINTN Bytes,EFI_HANDLE *Image) {
  (VOID)Policy;(VOID)Parent;(VOID)Path;(VOID)Source;(VOID)Bytes; ++Loads;
  if(Image) *Image=Handle; return LoadResult;
}
STATIC EFI_STATUS EFIAPI OriginalExit(EFI_HANDLE Image,UINTN Key) {
  (VOID)Image;(VOID)Key; ++Exits;
  if(!EFI_ERROR(ExitResult)) J250fHandoffTraceStop();
  return ExitResult;
}
STATIC EFI_STATUS EFIAPI OriginalOpen(EFI_HANDLE Device, EFI_GUID *Protocol, VOID **Interface,
                                      EFI_HANDLE Agent, EFI_HANDLE Controller, UINT32 Attributes) {
  (VOID)Agent; (VOID)Controller; (VOID)Attributes;
  CHECK(Device==Handle && Protocol==&gEfiDevicePathProtocolGuid);
  *Interface=&Info;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI OriginalLocatePath(EFI_GUID *Protocol, EFI_DEVICE_PATH_PROTOCOL **Path,
                                           EFI_HANDLE *Device) {
  (VOID)Path;
  CHECK(Protocol==&gEfiDevicePathProtocolGuid);
  *Device=Handle;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI OriginalStart(EFI_HANDLE Image,UINTN *Bytes,CHAR16 **Data) {
  (VOID)Bytes;(VOID)Data; ++Starts;
  if(StartExits) return gBS->ExitBootServices(Image,42);
  CHECK(PanelSuppressed==Ready);
  return StartResult;
}
STATIC VOID EFIAPI OriginalReset(EFI_RESET_TYPE Type,EFI_STATUS Status,UINTN Bytes,VOID *Data) {
  CHECK(Type==EfiResetWarm && Status==EFI_ABORTED && Bytes==32 && Data==(VOID *)(UINTN)0xdead0000);
  ++Resets;
}
STATIC VOID Fixture(VOID) {
  PanelSuppressed = FALSE;
  memset(MockRam,0,sizeof(MockRam));
  J250fRamLogInit();
  memset(&Bs,0,sizeof(Bs)); memset(&Rt,0,sizeof(Rt)); memset(&Info,0,sizeof(Info));
  Bs.Hdr.HeaderSize=sizeof(Bs); Rt.Hdr.HeaderSize=sizeof(Rt); Bs.Hdr.CRC32=123; Rt.Hdr.CRC32=456;
  Bs.LoadImage=OriginalLoad; Bs.StartImage=OriginalStart; Bs.ExitBootServices=OriginalExit;
  Bs.LocateProtocol=Locate; Bs.HandleProtocol=GetInfo; Bs.RaiseTPL=Raise; Bs.RestoreTPL=Restore;
  Bs.OpenProtocol=OriginalOpen; Bs.LocateDevicePath=OriginalLocatePath;
  Bs.CalculateCrc32=Calculate; Rt.ResetSystem=OriginalReset;
  Info.ImageBase=(VOID *)(UINTN)0x10000000; Info.ImageSize=0xbe000;
  mInstalled=mLogging=FALSE; CurrentTpl=TPL_APPLICATION;
  Loads=Starts=Exits=Resets=Messages=CrcCalls=FailCrc=0;
  ReadTraceResets=DisplayStarts=0;
  Ready=TRUE; Recurse=StartExits=FALSE; LoadResult=StartResult=EFI_ACCESS_DENIED; ExitResult=EFI_INVALID_PARAMETER;
  InReset=FALSE;
}
int main(void) {
  EFI_HANDLE Image=NULL; UINTN Bytes=0; CHAR16 *Data=NULL; UINTN Before;
  Fixture(); CHECK(J250fHandoffTraceInstall()==EFI_SUCCESS); CHECK(CrcCalls==2 && CurrentTpl==TPL_APPLICATION);
  CHECK(J250fHandoffTraceInstall()==EFI_ALREADY_STARTED);
  CHECK(gBS->LoadImage(TRUE,NULL,NULL,NULL,0,&Image)==EFI_ACCESS_DENIED && Loads==1 && Messages==2);
  CHECK(gBS->StartImage(Handle,&Bytes,&Data)==EFI_ACCESS_DENIED && Starts==1 && ReadTraceResets==1);
  CHECK(DisplayStarts==1 && !PanelSuppressed);
  CHECK(strstr(LastMessage,"StartImage RETURN")!=NULL);
  mMemMapCalls=1;
  { VOID *Marker=NULL;
    CHECK(gBS->LocateProtocol(&mReadyGuid,NULL,&Marker)==EFI_SUCCESS);
    CHECK(Marker==&Ready && mPyUsbPoll==NULL);
  }
  mMemMapCalls=7;
  { VOID *Interface=NULL; EFI_HANDLE Device=NULL;
    CHECK(gBS->OpenProtocol(Handle,&gEfiDevicePathProtocolGuid,&Interface,NULL,NULL,EFI_OPEN_PROTOCOL_GET_PROTOCOL)==EFI_SUCCESS);
    CHECK(Interface==&Info && ReadTraceResets==2);
    CHECK(gBS->LocateDevicePath(&gEfiDevicePathProtocolGuid,NULL,&Device)==EFI_SUCCESS && Device==Handle);
    CHECK(strstr(LastMessage,"LocateDevicePath #%u RETURN")!=NULL);
  }
  InReset=TRUE; gRT->ResetSystem(EfiResetWarm,EFI_ABORTED,32,(VOID *)(UINTN)0xdead0000); InReset=FALSE; CHECK(Resets==1);
  CHECK(strstr(LastMessage,"ResetSystem REQUEST")!=NULL);
  Ready=FALSE; Before=Messages; gBS->StartImage(Handle,&Bytes,&Data); CHECK(Messages==Before && Starts==2);
  Ready=TRUE; Recurse=TRUE; gBS->LoadImage(TRUE,NULL,NULL,NULL,0,&Image); CHECK(Loads==3 && !Recurse);
  CHECK(gBS->ExitBootServices(Handle,42)==EFI_INVALID_PARAMETER && mInstalled);
  CHECK(MockRam[3]==J250F_EXIT_FAILED);
  CHECK(strstr(LastMessage,"ExitBootServices RETURN")!=NULL);
  StartExits=TRUE; ExitResult=EFI_SUCCESS; CHECK(gBS->StartImage(Handle,&Bytes,&Data)==EFI_SUCCESS);
  CHECK(!mInstalled && gBS->LoadImage==OriginalLoad && gBS->StartImage==OriginalStart &&
        gBS->ExitBootServices==OriginalExit && gRT->ResetSystem==OriginalReset &&
        gBS->LocateDevicePath==OriginalLocatePath);
  CHECK(strstr(LastMessage,"ExitBootServices ENTER")!=NULL);
  CHECK(MockRam[3]==J250F_EXIT_RETURNED);
  J250fRamLogInit();
  CHECK(J250fRamLogPreviousExitState()==J250F_EXIT_RETURNED);
  Fixture(); FailCrc=2; CHECK(J250fHandoffTraceInstall()==EFI_DEVICE_ERROR);
  CHECK(!mInstalled && Bs.Hdr.CRC32==123 && Rt.Hdr.CRC32==456 && Bs.LoadImage==OriginalLoad && Rt.ResetSystem==OriginalReset);
  puts("handoff hooks: forwarding, CRC rollback, recursion, reset and EBS restoration: PASS");
  return 0;
}
