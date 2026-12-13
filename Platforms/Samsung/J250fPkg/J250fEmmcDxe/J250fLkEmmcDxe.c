/** @file
  Safe, read-only Project Mu/EDK II Block I/O frontend for a Qualcomm LK
  MMC backend. Uses the integrated controller backend and RPM power provider.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Uefi.h>
#include <Uefi/UefiGpt.h>
#include "Core/j250f_storage_view.h"
#include <Guid/EventGroup.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/FrameBufferSerialPortLib.h>
#include <Protocol/GraphicsOutput.h>
#include <J250fGopSupportLib.h>
extern VOID EFIAPI J250fGopDiagRecord(
  EFI_STATUS PreStatus, EFI_STATUS PublishStatus,
  EFI_STATUS PostStatus, BOOLEAN Attempted);

#include "J250fLkPlatform.h"
extern EFI_STATUS EFIAPI J250fLogBoardWrite(EFI_LBA Lba, CONST VOID *Buffer);
extern EFI_STATUS EFIAPI J250fGptBoardWrite(EFI_LBA Lba, CONST VOID *Buffer);
#include "J250fPowerProtocol.h"
#include <Library/IoLib.h>
#include "J250fUsbGadget.h"
#include "J250fAdbShell.h"
#include "J250fCpu1Mon.h"
extern EFI_STATUS EFIAPI J250fUsbDiagCommand(UINT16,UINT16,UINT16,VOID*,UINTN*);
extern VOID EFIAPI J250fWpInit(EFI_HANDLE Parent);
extern EFI_STATUS EFIAPI J250fWpPrepareBds(VOID);
extern EFI_STATUS EFIAPI J250fLogPrepareOnly(VOID);
extern EFI_STATUS EFIAPI J250fIsoMount(VOID);
extern EFI_STATUS EFIAPI J250fExt4PrepareWin81Boot(VOID);
extern EFI_STATUS EFIAPI J250fHandoffTraceInstall(VOID);
extern VOID EFIAPI J250fHandoffTraceStop(VOID);
#include <J250fRamLog.h>
#include <J250fRuntimeBreadcrumb.h>
#include "J250fWindowsBugCheck.h"
extern VOID EFIAPI J250fPyUsbInit(EFI_HANDLE ImageHandle, UINT32 Flags);
extern VOID EFIAPI J250fPyUsbSetFlags(UINT32 Flags);
extern VOID EFIAPI J250fPyUsbTick(VOID);
extern VOID EFIAPI J250fPyUsbRecordTimer(VOID);
extern VOID EFIAPI J250fPyUsbRecordPoll(EFI_STATUS PollStatus);
extern VOID EFIAPI J250fPyUsbProcessJob(VOID);
extern EFI_STATUS EFIAPI J250fPyUsbIn(UINT16, UINT16, UINT16, VOID*, UINTN*);
extern EFI_STATUS EFIAPI J250fPyUsbOut(UINT16, UINT16, UINT16, CONST VOID*, UINTN);

STATIC EFI_EVENT mUsbEbsEvent = NULL;

STATIC VOID EFIAPI PyUsbPollDirect(VOID) {
  /* CPU1MON owns 0x078DB000 from DXE entry; CPU0 must not touch USB. */
  return;
}

STATIC VOID EFIAPI UsbExitBootServicesCallback(IN EFI_EVENT Event, IN VOID *Context) {
  (VOID)Event;
  (VOID)Context;
  J250fRamLogExitState(J250F_EXIT_USB_ENTERED);
  J250fRamLogExitState(J250F_EXIT_USB_STOPPED);
  J250fHandoffTraceStop();
}

typedef struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} J250F_LK_PATH;

typedef struct {
  EFI_HANDLE Handle;
  EFI_BLOCK_IO_PROTOCOL Io;
  EFI_BLOCK_IO_MEDIA Media;
  J250F_LK_PATH Path;
  J250F_LK_DISK Lk;
  BOOLEAN Busy;
} J250F_LK_PRIVATE;
static J250F_LK_PRIVATE mDisk;
static struct j250f_storage_view mWindowsView;
static BOOLEAN mPublished;

#define J250F_LK_SECTOR_BYTES 512
static CONST EFI_GUID mDiskPathGuid = {
  0x98074a7c, 0x2be4, 0x47dc, {0xb7,0xa2,0x17,0x75,0xac,0xfb,0x10,0x91}
};

static BOOLEAN Enter (VOID) {
  EFI_TPL Previous = gBS->RaiseTPL (TPL_NOTIFY);
  BOOLEAN Ok = !mDisk.Busy;
  if (Ok) mDisk.Busy = TRUE;
  gBS->RestoreTPL (Previous);
  return Ok;
}
static VOID Leave (VOID) {
  EFI_TPL Previous = gBS->RaiseTPL (TPL_NOTIFY);
  mDisk.Busy = FALSE;
  gBS->RestoreTPL (Previous);
}

/* Private logger uses the same serialization as physical reads, including
   reads retained after public BlockIo removal. No write protocol is exposed. */
EFI_STATUS EFIAPI J250fLogBackendWrite(EFI_LBA Lba, CONST VOID *Buffer) {
  EFI_STATUS Status;
  if (!mPublished) return EFI_NO_MEDIA;
  if (Lba >= mDisk.Lk.NumberOfBlocks || !Buffer) return EFI_INVALID_PARAMETER;
  if (!Enter()) return EFI_NOT_READY;
  Status = J250fLogBoardWrite(Lba, Buffer);
  Leave();
  return Status;
}

static EFI_STATUS EFIAPI LkReset (
  IN EFI_BLOCK_IO_PROTOCOL *This, IN BOOLEAN ExtendedVerification
) {
  (VOID)ExtendedVerification;
  if (This != &mDisk.Io) return EFI_INVALID_PARAMETER;
  // A destructive controller reset requires a platform-specific recovery path.
  // Extended verification performs an actual read of LBA 0 instead of a
  // misleading unconditional-success reset. No eMMC writes are attempted.
  if (!mDisk.Media.MediaPresent) return EFI_NO_MEDIA;
  if (ExtendedVerification) {
    UINT8 Sector[J250F_LK_SECTOR_BYTES];
    EFI_STATUS Status;
    if (!Enter()) return EFI_NOT_READY;
    Status=mDisk.Lk.ReadBlocks(mDisk.Lk.Device,0,1,Sector);
    Leave();
    return Status;
  }
  return EFI_SUCCESS;
}
static int ReadWindowsBacking(void *Context, uint64_t Lba, uint32_t Count, void *Buffer) {
  J250F_LK_DISK *Disk = Context;
  return !EFI_ERROR(Disk->ReadBlocks(Disk->Device, Lba, Count, Buffer));
}

static EFI_STATUS EFIAPI LkRead (
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, OUT VOID *Buffer
) {
  EFI_STATUS Status;
  UINTN Count;
  if (This != &mDisk.Io) return EFI_INVALID_PARAMETER;
  if (MediaId != mDisk.Media.MediaId) return EFI_MEDIA_CHANGED;
  if (!mDisk.Media.MediaPresent) return EFI_NO_MEDIA;
  if (BufferSize == 0) return EFI_SUCCESS;
  if (Buffer == NULL) return EFI_INVALID_PARAMETER;
  if ((BufferSize % mDisk.Media.BlockSize) != 0) return EFI_BAD_BUFFER_SIZE;
  if (mDisk.Media.IoAlign > 1 &&
      (((UINTN)Buffer & (mDisk.Media.IoAlign - 1)) != 0))
    return EFI_INVALID_PARAMETER;
  Count = BufferSize / mDisk.Media.BlockSize;
  if (Count == 0 || Lba > mDisk.Media.LastBlock ||
      (EFI_LBA)(Count - 1) > mDisk.Media.LastBlock - Lba)
    return EFI_INVALID_PARAMETER;
  if (!Enter ()) return EFI_NOT_READY;
  if (mWindowsView.sectors) {
    enum j250f_view_status Result = j250f_view_read(
      &mWindowsView, ReadWindowsBacking, &mDisk.Lk,
      Lba * J250F_VIEW_SECTOR_SIZE, BufferSize, Buffer);
    Status = Result == J250F_VIEW_OK ? EFI_SUCCESS :
             Result == J250F_VIEW_IO_ERROR ? EFI_DEVICE_ERROR : EFI_INVALID_PARAMETER;
  } else {
    Status = mDisk.Lk.ReadBlocks (mDisk.Lk.Device, Lba, Count, Buffer);
  }
  Leave ();
  return Status;
}
static EFI_STATUS EFIAPI LkWrite (
  IN EFI_BLOCK_IO_PROTOCOL *This, IN UINT32 MediaId, IN EFI_LBA Lba,
  IN UINTN BufferSize, IN VOID *Buffer
) {
  (VOID)Lba; (VOID)BufferSize; (VOID)Buffer;
  if (This != &mDisk.Io) return EFI_INVALID_PARAMETER;
  if (MediaId != mDisk.Media.MediaId) return EFI_MEDIA_CHANGED;
  return mDisk.Media.MediaPresent ? EFI_WRITE_PROTECTED : EFI_NO_MEDIA;
}
static EFI_STATUS EFIAPI LkFlush (IN EFI_BLOCK_IO_PROTOCOL *This) {
  if (This != &mDisk.Io) return EFI_INVALID_PARAMETER;
  return mDisk.Media.MediaPresent ? EFI_SUCCESS : EFI_NO_MEDIA;
}

#define J250F_GPT_ENTRIES 128
#define J250F_GPT_BLOCKS (J250F_GPT_ENTRIES * sizeof(EFI_PARTITION_ENTRY) / J250F_LK_SECTOR_BYTES)
#define J250F_GPT_TARGET_BLOCK (45 * sizeof(EFI_PARTITION_ENTRY) / J250F_LK_SECTOR_BYTES)

typedef struct {
  UINT8 HeaderBlock[J250F_LK_SECTOR_BYTES];
  EFI_PARTITION_ENTRY Entries[J250F_GPT_ENTRIES];
  BOOLEAN Changed;
} J250F_WINDOWS_GPT;

STATIC EFI_STATUS
J250fPrepareWindowsGpt(J250F_WINDOWS_GPT *Table, EFI_LBA HeaderLba, EFI_LBA OtherLba) {
  STATIC CONST struct {
    UINTN Slot;
    CONST CHAR16 *Name;
    EFI_GUID SamsungType;
    EFI_GUID WindowsType;
  } Targets[] = {
    {45, L"cache", {0x5594c694, 0xc871, 0x4b5f, {0x90,0xb1,0x69,0x0a,0x6f,0x68,0xe0,0xf7}},
                   {0xc12a7328, 0xf81f, 0x11d2, {0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b}}},
    {47, L"userdata", {0x1b81e7e6, 0xf50d, 0x419b, {0xa7,0x39,0x2a,0xee,0xf8,0xda,0x33,0x35}},
                      {0xebd0a0a2, 0xb9e5, 0x4433, {0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7}}}
  };
  EFI_PARTITION_TABLE_HEADER *Header = (VOID *)Table->HeaderBlock;
  UINT32 Expected, Crc;
  UINTN Index;
  EFI_STATUS Status;

  Status = mDisk.Lk.ReadBlocks(mDisk.Lk.Device, HeaderLba, 1, Header);
  if (EFI_ERROR(Status)) return Status;
  if (Header->Header.Signature != EFI_PTAB_HEADER_ID ||
      Header->Header.HeaderSize < sizeof(*Header) ||
      Header->Header.HeaderSize > sizeof(Table->HeaderBlock) ||
      Header->MyLBA != HeaderLba || Header->AlternateLBA != OtherLba ||
      Header->NumberOfPartitionEntries != J250F_GPT_ENTRIES ||
      Header->SizeOfPartitionEntry != sizeof(EFI_PARTITION_ENTRY) ||
      Header->FirstUsableLBA > Header->LastUsableLBA ||
      Header->FirstUsableLBA < 2 + J250F_GPT_BLOCKS ||
      Header->LastUsableLBA >= mDisk.Media.LastBlock - J250F_GPT_BLOCKS ||
      Header->PartitionEntryLBA != (HeaderLba == 1 ? 2 : HeaderLba - J250F_GPT_BLOCKS))
    return EFI_VOLUME_CORRUPTED;

  Expected = Header->Header.CRC32;
  Header->Header.CRC32 = 0;
  Status = gBS->CalculateCrc32(Header, Header->Header.HeaderSize, &Crc);
  Header->Header.CRC32 = Expected;
  if (EFI_ERROR(Status)) return Status;
  if (Crc != Expected) return EFI_CRC_ERROR;

  Status = mDisk.Lk.ReadBlocks(mDisk.Lk.Device, Header->PartitionEntryLBA,
                               J250F_GPT_BLOCKS, Table->Entries);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->CalculateCrc32(Table->Entries, sizeof(Table->Entries), &Crc);
  if (EFI_ERROR(Status)) return Status;
  if (Crc != Header->PartitionEntryArrayCRC32) return EFI_CRC_ERROR;

  Table->Changed = FALSE;
  for (Index = 0; Index < ARRAY_SIZE(Targets); Index++) {
    EFI_PARTITION_ENTRY *Entry = &Table->Entries[Targets[Index].Slot];
    if (CompareMem(Entry->PartitionName, Targets[Index].Name,
                   StrSize(Targets[Index].Name)) != 0 ||
        Entry->StartingLBA < Header->FirstUsableLBA ||
        Entry->EndingLBA > Header->LastUsableLBA ||
        Entry->StartingLBA > Entry->EndingLBA)
      return EFI_VOLUME_CORRUPTED;
    if (CompareMem(&Entry->PartitionTypeGUID, &Targets[Index].WindowsType, sizeof(EFI_GUID)) == 0)
      continue;
    if (CompareMem(&Entry->PartitionTypeGUID, &Targets[Index].SamsungType, sizeof(EFI_GUID)) != 0)
      return EFI_UNSUPPORTED;
    CopyMem(&Entry->PartitionTypeGUID, &Targets[Index].WindowsType, sizeof(EFI_GUID));
    Table->Changed = TRUE;
  }
  if (!Table->Changed) return EFI_SUCCESS;

  Status = gBS->CalculateCrc32(Table->Entries, sizeof(Table->Entries), &Crc);
  if (EFI_ERROR(Status)) return Status;
  Header->PartitionEntryArrayCRC32 = Crc;
  Header->Header.CRC32 = 0;
  Status = gBS->CalculateCrc32(Header, Header->Header.HeaderSize, &Crc);
  if (EFI_ERROR(Status)) return Status;
  Header->Header.CRC32 = Crc;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
J250fWriteWindowsGpt(CONST J250F_WINDOWS_GPT *Table) {
  CONST EFI_PARTITION_TABLE_HEADER *Header = (CONST VOID *)Table->HeaderBlock;
  CONST UINT8 *Sector = (CONST UINT8 *)Table->Entries + J250F_GPT_TARGET_BLOCK * J250F_LK_SECTOR_BYTES;
  EFI_STATUS Status;

  if (!Table->Changed) return EFI_SUCCESS;
  Status = J250fGptBoardWrite(Header->PartitionEntryLBA + J250F_GPT_TARGET_BLOCK, Sector);
  if (EFI_ERROR(Status)) return Status;
  return J250fGptBoardWrite(Header->MyLBA, Table->HeaderBlock);
}

STATIC EFI_STATUS
J250fPatchWindowsGpt(VOID) {
  J250F_WINDOWS_GPT *Tables;
  EFI_PARTITION_TABLE_HEADER *Primary, *Backup;
  EFI_LBA LastLba = mDisk.Media.LastBlock;
  EFI_STATUS Status;

  if (LastLba <= 2 * J250F_GPT_BLOCKS + 2) return EFI_UNSUPPORTED;
  Status = gBS->AllocatePool(EfiBootServicesData, 2 * sizeof(*Tables), (VOID **)&Tables);
  if (EFI_ERROR(Status)) return Status;
  Status = J250fPrepareWindowsGpt(&Tables[0], 1, LastLba);
  if (EFI_ERROR(Status)) goto Done;
  Status = J250fPrepareWindowsGpt(&Tables[1], LastLba, 1);
  if (EFI_ERROR(Status)) goto Done;

  Primary = (VOID *)Tables[0].HeaderBlock;
  Backup = (VOID *)Tables[1].HeaderBlock;
  if (Primary->FirstUsableLBA != Backup->FirstUsableLBA ||
      Primary->LastUsableLBA != Backup->LastUsableLBA ||
      CompareMem(&Primary->DiskGUID, &Backup->DiskGUID, sizeof(EFI_GUID)) != 0 ||
      CompareMem(Tables[0].Entries, Tables[1].Entries, sizeof(Tables[0].Entries)) != 0) {
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }
  Status = J250fWriteWindowsGpt(&Tables[1]);
  if (!EFI_ERROR(Status)) Status = J250fWriteWindowsGpt(&Tables[0]);

Done:
  gBS->FreePool(Tables);
  return Status;
}

STATIC EFI_STATUS
InstallDisk(VOID) {
  EFI_STATUS Status;
  if (mPublished) return EFI_SUCCESS;
  ZeroMem(&mDisk,sizeof(mDisk));
  Status=J250fLkBoardOpen(&mDisk.Lk);
  if (EFI_ERROR(Status)) {
    DEBUG((DEBUG_ERROR,"J250F eMMC: not published: %r\n",Status));
    return Status;
  }
  if (mDisk.Lk.Device==NULL || mDisk.Lk.ReadBlocks==NULL ||
      mDisk.Lk.NumberOfBlocks==0 || mDisk.Lk.BlockSize!=512 ||
      mDisk.Lk.IoAlignment==0 ||
      (mDisk.Lk.IoAlignment & (mDisk.Lk.IoAlignment-1))!=0)
    return EFI_DEVICE_ERROR;
  mDisk.Media.MediaId=1;
  mDisk.Media.MediaPresent=TRUE;
  mDisk.Media.RemovableMedia=FALSE;
  mDisk.Media.LogicalPartition=FALSE;
  mDisk.Media.ReadOnly=TRUE;
  mDisk.Media.WriteCaching=FALSE;
  mDisk.Media.BlockSize=mDisk.Lk.BlockSize;
  mDisk.Media.IoAlign=mDisk.Lk.IoAlignment;
  mDisk.Media.LastBlock=mDisk.Lk.NumberOfBlocks-1;
  if (mDisk.Lk.NumberOfBlocks == J250F_VIEW_PHYSICAL_SECTORS && mDisk.Lk.IoAlignment == 1) {
    UINT8 *Copies;
    UINTN Blocks = J250F_VIEW_BACKUP_SECTORS;
    UINTN Bytes = Blocks * J250F_VIEW_SECTOR_SIZE;
    Status = gBS->AllocatePool(EfiBootServicesData, 2 * Bytes, (VOID **)&Copies);
    if (!EFI_ERROR(Status)) {
      if (!EFI_ERROR(mDisk.Lk.ReadBlocks(mDisk.Lk.Device, 1, Blocks, Copies)) &&
          !EFI_ERROR(mDisk.Lk.ReadBlocks(mDisk.Lk.Device,
                     mDisk.Lk.NumberOfBlocks - Blocks, Blocks, Copies + Bytes)) &&
          j250f_view_init(&mWindowsView, mDisk.Lk.NumberOfBlocks, Copies,
            Copies + J250F_VIEW_SECTOR_SIZE, Copies + 2 * Bytes - J250F_VIEW_SECTOR_SIZE,
            Copies + Bytes) == J250F_VIEW_OK) {
        if (j250f_view_select_os(&mWindowsView, Copies + J250F_VIEW_SECTOR_SIZE,
                                 ReadWindowsBacking, &mDisk.Lk) != J250F_VIEW_OK) {
          gBS->FreePool(Copies);
          return EFI_VOLUME_CORRUPTED;
        }
        mDisk.Media.LastBlock = mWindowsView.sectors - 1;
      }
      gBS->FreePool(Copies);
    }
  }
  mDisk.Media.LogicalBlocksPerPhysicalBlock=1;
  mDisk.Media.OptimalTransferLengthGranularity=1;
  mDisk.Io.Revision=EFI_BLOCK_IO_PROTOCOL_REVISION3;
  mDisk.Io.Media=&mDisk.Media;
  mDisk.Io.Reset=LkReset;
  mDisk.Io.ReadBlocks=LkRead;
  mDisk.Io.WriteBlocks=LkWrite;
  mDisk.Io.FlushBlocks=LkFlush;
  mDisk.Path.Vendor.Header.Type=HARDWARE_DEVICE_PATH;
  mDisk.Path.Vendor.Header.SubType=HW_VENDOR_DP;
  mDisk.Path.Vendor.Header.Length[0]=sizeof(VENDOR_DEVICE_PATH);
  mDisk.Path.Vendor.Header.Length[1]=0;
  CopyMem(&mDisk.Path.Vendor.Guid,&mDiskPathGuid,sizeof(EFI_GUID));
  mDisk.Path.End.Type=END_DEVICE_PATH_TYPE;
  mDisk.Path.End.SubType=END_ENTIRE_DEVICE_PATH_SUBTYPE;
  mDisk.Path.End.Length[0]=sizeof(EFI_DEVICE_PATH_PROTOCOL);
  mDisk.Path.End.Length[1]=0;
  Status=gBS->InstallMultipleProtocolInterfaces(
    &mDisk.Handle,
    &gEfiBlockIoProtocolGuid,&mDisk.Io,
    &gEfiDevicePathProtocolGuid,&mDisk.Path,NULL);
  if (!EFI_ERROR(Status)) {
    mPublished=TRUE;
    DEBUG((DEBUG_INFO,"J250F eMMC: UEFI BlockIo published: %Lu sectors\n",
      (UINT64)mDisk.Lk.NumberOfBlocks));
  }
  return Status;
}

EFI_STATUS EFIAPI J250fLkEmmcEntry(
  IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable
) {
  EFI_STATUS Status;
  CHAR8 Text[256];
  UINTN Len, Second;
  (VOID)SystemTable;
  J250fAdbShellInit(ImageHandle);
  J250fWpInit(ImageHandle);
  // DEPEX guarantees CPU/GOP/power readiness. No callback can outlive this
  // image if initialization returns an error and DXE unloads it.
  SerialPortInitialize();
  // DEBUG uses the framebuffer SerialPortLib, which exports FbConStartScreen.
  // RELEASE links BaseSerialPortLibNull, which does not export it.  Keep the
  // debug-only banner without introducing an undefined symbol in RELEASE.
#if defined(J250F_ADB_RAM_EXECUTION)
  FbConStartScreen();
#endif

  /* Recovery for firmware where the early GOP DXE was not dispatched or its
     protocol disappeared. ADB diagnostics proved zero GOP handles even while
     Block I/O was running. Install the same GOP implementation here, BEFORE
     entering the persistent USB session, so graphics can be tested in ADB.
     This is protocol-only; no eMMC media or partitions are written. */
  {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;
    EFI_STATUS GopStatus = gBS->LocateProtocol(
      &gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
    EFI_STATUS BeforeStatus = GopStatus;
    EFI_STATUS InstallStatus = EFI_NOT_READY;
    BOOLEAN FallbackAttempted = FALSE;
    if (EFI_ERROR(GopStatus) || Gop == NULL) {
      FallbackAttempted = TRUE;
      InstallStatus = J250fGopPublish(ImageHandle, SystemTable);
    } else {
      InstallStatus = EFI_ALREADY_STARTED;
    }
    Gop = NULL;
    GopStatus = gBS->LocateProtocol(
      &gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
    if (!EFI_ERROR(GopStatus) && Gop == NULL)
      GopStatus = EFI_NOT_FOUND;
    J250fGopDiagRecord(BeforeStatus, InstallStatus, GopStatus,
                       FallbackAttempted);
    Len = AsciiSPrint(Text, sizeof(Text),
      "J250F GOP: fallback=%u, before=%r install=%r after=%r, pointer=%p\r\n",
      (UINT32)FallbackAttempted, BeforeStatus, InstallStatus, GopStatus, Gop);
    SerialPortWrite((UINT8 *)Text, Len);
  }
  J250fRamLogInit();
  {
    volatile J250F_RUNTIME_BREADCRUMB *Record =
      (volatile J250F_RUNTIME_BREADCRUMB *)(UINTN)J250F_BREADCRUMB_BASE;
    if (Record->Magic == J250F_BREADCRUMB_MAGIC) {
      Len = AsciiSPrint(Text, sizeof(Text),
        "[RAMLOG] previous boot runtime: virtual-map=%u ResetSystem=%u\r\n",
        (UINT32)((Record->Flags & J250F_BREADCRUMB_VIRTUAL_MAP) != 0),
        (UINT32)((Record->Flags & J250F_BREADCRUMB_RESET) != 0));
      SerialPortWrite((UINT8 *)Text, Len);
      if (Record->VirtualMapStage >= J250fVirtualMapNotifyDrivers &&
          Record->VirtualMapStage <= J250fVirtualMapReturning) {
        Len = AsciiSPrint(Text, sizeof(Text),
          "[RAMLOG] previous boot virtual-map stage=%u image=0x%08x ResetSystem pointer converted=%u\r\n",
          Record->VirtualMapStage, Record->RuntimeImageBase,
          (UINT32)((Record->Flags & J250F_BREADCRUMB_RESET_PTR_CONVERTED) != 0));
        SerialPortWrite((UINT8 *)Text, Len);
      }
      if ((Record->Flags & J250F_BREADCRUMB_RESET) != 0) {
        Len = AsciiSPrint(Text, sizeof(Text),
          "[RAMLOG] ResetSystem type=%u status=0x%Lx size=%Lu runtime=%u\r\n",
          Record->ResetType, Record->ResetStatus, Record->ResetDataSize, Record->AtRuntime);
        SerialPortWrite((UINT8 *)Text, Len);
      }
      if ((Record->Flags & J250F_BREADCRUMB_CPU_EXCEPTION) != 0) {
        Len = AsciiSPrint(Text, sizeof(Text),
          "[RAMLOG] previous boot ARM exception type=%u PC=%08x LR=%08x CPSR=%08x DFSR=%08x DFAR=%08x IFSR=%08x IFAR=%08x\r\n",
          Record->ExceptionType, Record->ExceptionPc, Record->ExceptionLr,
          Record->ExceptionCpsr, Record->ExceptionDfsr, Record->ExceptionDfar,
          Record->ExceptionIfsr, Record->ExceptionIfar);
        SerialPortWrite((UINT8 *)Text, Len);
      }
      if ((Record->Flags & J250F_BREADCRUMB_WINDOWS_KERNEL) != 0) {
        UINT32 Base = Record->WindowsKernelBase;
        if (J250fWindowsKernelAddress(Base) && J250fWindowsKernelMatches((VOID *)(UINTN)Base)) {
          CONST UINT32 *BugCheck = (CONST VOID *)(UINTN)(Base + J250F_WIN81_BUGCHECK_RVA);
          Len = AsciiSPrint(Text, sizeof(Text),
            "[WINDOWS BUGCHECK] previous boot code=0x%08x parameters=%08x,%08x,%08x,%08x\r\n",
            BugCheck[0], BugCheck[1], BugCheck[2], BugCheck[3], BugCheck[4]);
          SerialPortWrite((UINT8 *)Text, Len);
          Len = AsciiSPrint(Text, sizeof(Text),
            "[WINDOWS KERNEL] after reboot loader=%08x cpus=%u ticks=%08x range=%08x process=%08x\r\n",
            J250F_WIN81_KERNEL_WORD(Base, J250F_WIN81_KE_LOADER_BLOCK_RVA),
            (UINT32)*(CONST volatile UINT8 *)(UINTN)(Base + J250F_WIN81_KE_NUMBER_PROCESSORS_RVA),
            J250F_WIN81_KERNEL_WORD(Base, J250F_WIN81_KE_TICK_COUNT_RVA),
            J250F_WIN81_KERNEL_WORD(Base, J250F_WIN81_MM_SYSTEM_RANGE_RVA),
            J250F_WIN81_KERNEL_WORD(Base, J250F_WIN81_PS_INITIAL_PROCESS_RVA));
        } else {
          Len = AsciiSPrint(Text, sizeof(Text),
            "[WINDOWS BUGCHECK] kernel at %08x did not survive reboot\r\n", Base);
        }
        SerialPortWrite((UINT8 *)Text, Len);
      }
    }
    Record->Flags = 0;
    Record->VirtualMapStage = J250fVirtualMapNotStarted;
    Record->RuntimeImageBase = 0;
    Record->Magic = J250F_BREADCRUMB_MAGIC;
    MemoryFence();
  }
  {
    UINT32 PreviousExitState = J250fRamLogPreviousExitState();
    if (PreviousExitState != 0) {
      Len = AsciiSPrint(Text, sizeof(Text),
        "[RAMLOG] previous boot ExitBootServices stage=%u\r\n", PreviousExitState);
      SerialPortWrite((UINT8 *)Text, Len);
    }
  }
  J250fRamLogMarker(0, TRUE);
  Len=AsciiSPrint(Text,sizeof(Text),"[RAMLOG] DXE entry reached\r\n");
  J250fRamLogWrite(Text,Len);
  J250fCpu1MonLogPrevious();
  J250fCpu1MonStart();
  Len=AsciiSPrint(Text,sizeof(Text),"J250F: initializing eMMC (one-bit, 400kHz)...\r\n");
  SerialPortWrite((UINT8*)Text,Len);
  {
    J250fPyUsbInit(ImageHandle, 0);
    (VOID)gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY,
                             UsbExitBootServicesCallback, NULL,
                             &gEfiEventExitBootServicesGuid, &mUsbEbsEvent);
    Len=AsciiSPrint(Text,sizeof(Text),"J250F PyUSB: owned by CPU1MON\r\n");
    SerialPortWrite((UINT8*)Text,Len);
    J250fRamLogWrite(Text,Len);
    Len=AsciiSPrint(Text,sizeof(Text),"USB GCC CORE=%08x AHB=%08x USBMODE=%08x\r\n",
      MmioRead32(0x01841004u),MmioRead32(0x01841008u),MmioRead32(0x078DB1A8u));
    SerialPortWrite((UINT8*)Text,Len);
  }
  Status=InstallDisk();
  if (!EFI_ERROR(Status) && mPublished) {
    EFI_STATUS GptStatus = mWindowsView.sectors ? EFI_SUCCESS : J250fPatchWindowsGpt();
    Len = AsciiSPrint(Text, sizeof(Text),
      "[GPT] %a: %r\r\n", mWindowsView.sectors ? "synthetic Windows disk" : "physical disk", GptStatus);
    SerialPortWrite((UINT8 *)Text, Len);
    J250fRamLogWrite(Text, Len);
  }
  /* DiskIo, GPT PartitionDxe and ext4 are DXE APRIORI drivers. This entry
     runs a persistent USB session, so DXE would not dispatch more drivers until
     firmware exit. Connect the read-only physical disk recursively first. */
  if (!EFI_ERROR(Status) && mPublished) {
    EFI_STATUS Connect = gBS->ConnectController(mDisk.Handle, NULL, NULL, TRUE);
    EFI_STATUS IsoStatus = J250fIsoMount();
    Len = AsciiSPrint(Text, sizeof(Text),
      "Read-only partition/filesystem connection: %r, ISO mount: %r\r\n",
      Connect, IsoStatus);
    SerialPortWrite((UINT8 *)Text, Len);
    J250fRamLogWrite(Text, Len);
    J250fRamLogMarker(1, !EFI_ERROR(IsoStatus));
  }
  /* Boot directly from extracted /sdcard/win81rt_recovery on userdata ext4.
     Return EFI_SUCCESS when found so DeviceBootManagerAfterConsole signals
     EndOfDxe, installs Security2 exact-hash trust, and launches bootarm.efi. */
  if (!EFI_ERROR(Status) && mPublished) {
    EFI_STATUS BootStatus = J250fExt4PrepareWin81Boot();
    Len=AsciiSPrint(Text,sizeof(Text),
      "Win8.1 RT Recovery BDS preparation: %r\r\n",BootStatus);
    SerialPortWrite((UINT8*)Text,Len);
    J250fRamLogWrite(Text,Len);
    J250fRamLogMarker(2, !EFI_ERROR(BootStatus));
    if (!EFI_ERROR(BootStatus)) {
      EFI_STATUS TraceStatus = J250fHandoffTraceInstall();
      Len=AsciiSPrint(Text,sizeof(Text),"[RAMLOG] handoff trace install: %r\r\n",TraceStatus);
      J250fRamLogWrite(Text,Len);
      J250fPyUsbSetFlags(0x3U);
      return EFI_SUCCESS;
    }
    J250fPyUsbSetFlags(0x1U);
  }
  Len=AsciiSPrint(Text,sizeof(Text),
    "eMMC disk initialization: %r\r\nBlock IO published: %a\r\n"
    "PyUSB super-access session stays active.\r\n",Status,mPublished?"YES (read-only)":"NO");
  SerialPortWrite((UINT8*)Text,Len);
  while(!J250fAdbShellExitRequested()) {
    PyUsbPollDirect();
    J250fPyUsbProcessJob();
    gBS->Stall(1000);
  }
  (VOID)Second;
  J250fAdbShellFinish();
  return EFI_SUCCESS;
}
