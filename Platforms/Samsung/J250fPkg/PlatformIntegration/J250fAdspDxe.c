/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <J250fRamLog.h>
#include <Library/PrintLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include "J250fPowerProtocol.h"

#define ADSP_BASE              0x8C200000U
#define ADSP_SIZE              0x01800000U
#define ADSP_PAS_ID            1U
#define SCM_CALL_AVAILABLE     0x82000601U
#define SCM_PAS_INIT_IMAGE     0x02000201U
#define SCM_PAS_MEM_SETUP      0x02000202U
#define SCM_PAS_AUTH_RESET     0x02000205U
#define SCM_PAS_SHUTDOWN       0x02000206U
#define ADSP_DIAGNOSTICS       0xD8007100U
#define GCC_CRYPTO_CFG         0x01816008U
#define GCC_CRYPTO_CBCR        0x0181601CU
#define GCC_CRYPTO_AXI_CBCR    0x01816020U
#define GCC_CRYPTO_AHB_CBCR    0x01816024U
#define GCC_APCS_CLOCK_VOTE   0x01845004U
#define GCC_CRYPTO_VOTES       (BIT0 | BIT1 | BIT2)
#define GCC_CRYPTO_80MHZ_CFG   0x109U

// Only suppress a retry when the immediately preceding boot ended inside
// PAS_INIT_IMAGE. The skipped boot never writes this marker, so the next
// normal reboot can try audio again. No persistent storage is touched.
STATIC CONST CHAR8 mInitPending[] = "[ADSP] PAS init pending\r\n";

STATIC BOOLEAN
InitInterrupted (VOID)
{
  CONST volatile UINT32 *Current = (VOID *)(UINTN)J250F_RAMLOG_BASE;
  CONST volatile UINT32 *Previous = (VOID *)(UINTN)(J250F_RAMLOG_BASE + J250F_RAMLOG_HALF);
  UINT32 Head = Previous[1];
  UINTN Length = sizeof (mInitPending) - 1;
  if (Current[0] != J250F_RAMLOG_MAGIC || Previous[0] != J250F_RAMLOG_MAGIC ||
      Previous[2] + 1U != Current[2] || Head < Length ||
      Head > J250F_RAMLOG_HALF - SIZE_4KB - J250F_RAMLOG_HDR)
    return FALSE;
  CONST volatile CHAR8 *Tail = (CONST volatile CHAR8 *)Previous + J250F_RAMLOG_HDR + Head - Length;
  for (UINTN I = 0; I < Length; ++I)
    if (Tail[I] != mInitPending[I]) return FALSE;
  return TRUE;
}

typedef struct {
  UINT32 Magic;
  UINT32 MetadataSize;
  UINT32 ImageSize;
  UINT32 Entry;
} ADSP_IMAGE_HEADER;

STATIC VOID
SetStage (UINT32 Stage)
{
  volatile UINT32 *Diagnostic = (VOID *)(UINTN)ADSP_DIAGNOSTICS;
  CHAR8 Line[48];
  UINTN N = AsciiSPrint (Line, sizeof (Line), "[ADSP] stage=%u\r\n", Stage);
  J250fRamLogWrite (Line, N);
  Diagnostic[1] = Stage;
  WriteBackDataCacheRange ((VOID *)(UINTN)ADSP_DIAGNOSTICS, 5 * sizeof (UINT32));
}

STATIC EFI_STATUS
EnableCryptoClocks (VOID)
{
  UINTN Attempt;
  // The working bootloader already configures the 80 MHz parent used by PIL.
  if ((MmioRead32 (GCC_CRYPTO_CFG) & 0x371FU) != GCC_CRYPTO_80MHZ_CFG) {
    return EFI_UNSUPPORTED;
  }
  MmioOr32 (GCC_APCS_CLOCK_VOTE, GCC_CRYPTO_VOTES);
  for (Attempt = 0; Attempt < 1000; ++Attempt) {
    if (((MmioRead32 (GCC_CRYPTO_CBCR) | MmioRead32 (GCC_CRYPTO_AXI_CBCR) |
          MmioRead32 (GCC_CRYPTO_AHB_CBCR)) & BIT31) == 0) {
      return EFI_SUCCESS;
    }
    MicroSecondDelay (5);
  }
  return EFI_TIMEOUT;
}

STATIC UINT32
ScmCall (UINT32 Function, UINT32 Info, UINT32 A, UINT32 B, UINT32 C, UINT32 *Result)
{
  ARM_SMC_ARGS Args = {0};
  UINTN Attempt;
  Args.Arg0 = Function;
  Args.Arg1 = Info;
  Args.Arg2 = A;
  Args.Arg3 = B;
  Args.Arg4 = C;
  for (Attempt = 0; Attempt < 64; ++Attempt) {
    ArmCallSmc (&Args);
    if (Args.Arg0 != 1) {
      break;
    }
  }
  *Result = (UINT32)Args.Arg1;
  return (UINT32)Args.Arg0;
}

STATIC EFI_STATUS
ReadExact (EFI_FILE_PROTOCOL *File, VOID *Buffer, UINTN Size)
{
  UINTN ReadSize = Size;
  EFI_STATUS Status = File->Read (File, &ReadSize, Buffer);
  return EFI_ERROR (Status) ? Status : (ReadSize == Size ? EFI_SUCCESS : EFI_END_OF_FILE);
}

STATIC EFI_STATUS
LoadAdsp (EFI_FILE_PROTOCOL *File)
{
  ADSP_IMAGE_HEADER Header;
  EFI_PHYSICAL_ADDRESS Metadata = 0xFFFFFFFFU;
  EFI_STATUS Status;
  UINTN Pages;
  UINT32 Result, ReturnCode, SavedVotes;
  volatile UINT32 *Diagnostic = (VOID *)(UINTN)ADSP_DIAGNOSTICS;

  Diagnostic[0] = SIGNATURE_32 ('A', 'D', 'S', 'P');
  SetStage (2);
  Diagnostic[2] = Diagnostic[3] = 0;
  Status = ReadExact (File, &Header, sizeof (Header));
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Header.Magic != SIGNATURE_32 ('J', 'A', 'D', '1') ||
      Header.MetadataSize < 52 || Header.MetadataSize > 0x10000 ||
      Header.ImageSize != ADSP_SIZE || Header.Entry != ADSP_BASE) {
    return EFI_COMPROMISED_DATA;
  }
  SetStage (3);
  ReturnCode = ScmCall (SCM_CALL_AVAILABLE, 1, SCM_PAS_INIT_IMAGE, 0, 0, &Result);
  Diagnostic[2] = ReturnCode;
  Diagnostic[3] = Result;
  if (ReturnCode != 0 || Result == 0) {
    return EFI_UNSUPPORTED;
  }
  Pages = EFI_SIZE_TO_PAGES (Header.MetadataSize);
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, Pages, &Metadata);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  SavedVotes = MmioRead32 (GCC_APCS_CLOCK_VOTE);
  SetStage (9);
  Status = EnableCryptoClocks ();
  if (EFI_ERROR (Status)) {
    goto Done;
  }
  SetStage (10);
  ZeroMem ((VOID *)(UINTN)Metadata, EFI_PAGES_TO_SIZE (Pages));
  Status = ReadExact (File, (VOID *)(UINTN)Metadata, Header.MetadataSize);
  if (EFI_ERROR (Status)) {
    goto Done;
  }
  J250F_EMMC_POWER_PROTOCOL *Power;
  Status = gBS->LocateProtocol (&gJ250fEmmcPowerProtocolGuid, NULL, (VOID **)&Power);
  if (!EFI_ERROR (Status)) {
    SetStage (11);
    Status = Power->EnableAudioRail (Power);
  }
  Diagnostic[5] = (UINT32)Status;
  WriteBackDataCacheRange ((VOID *)(UINTN)&Diagnostic[5], sizeof (UINT32));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "J250F Cajon analog supply vote failed: %r\n", Status));
  }
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Metadata, EFI_PAGES_TO_SIZE (Pages));
  // Warm reboots can leave an inherited DSP session. As for WCNSS, require
  // a successful PAS shutdown before initializing a new image or writing RAM.
  SetStage (13);
  ReturnCode = ScmCall (SCM_CALL_AVAILABLE, 1, SCM_PAS_SHUTDOWN, 0, 0, &Result);
  if (ReturnCode != 0 || Result != 1) {
    Status = EFI_UNSUPPORTED;
    goto Done;
  }
  SetStage (14);
  ReturnCode = ScmCall (SCM_PAS_SHUTDOWN, 1, ADSP_PAS_ID, 0, 0, &Result);
  Diagnostic[2] = ReturnCode;
  Diagnostic[3] = Result;
  if (ReturnCode != 0 || Result != 0) {
    SetStage (15);
    Status = EFI_DEVICE_ERROR;
    goto Done;
  }
  SetStage (4);
  J250fRamLogWrite (mInitPending, sizeof (mInitPending) - 1);
  MemoryFence ();
  ReturnCode = ScmCall (SCM_PAS_INIT_IMAGE, 0x82, ADSP_PAS_ID, (UINT32)Metadata, 0, &Result);
  CHAR8 Line[80];
  UINTN N = AsciiSPrint (Line, sizeof (Line), "[ADSP] init returned %08x/%08x\r\n", ReturnCode, Result);
  J250fRamLogWrite (Line, N);
  Diagnostic[2] = ReturnCode;
  Diagnostic[3] = Result;
  if (ReturnCode != 0 || Result != 0) {
    Status = EFI_DEVICE_ERROR;
    goto Done;
  }
  SetStage (5);
  ReturnCode = ScmCall (SCM_PAS_MEM_SETUP, 3, ADSP_PAS_ID, ADSP_BASE, ADSP_SIZE, &Result);
  Diagnostic[2] = ReturnCode;
  Diagnostic[3] = Result;
  if (ReturnCode != 0 || Result != 0) {
    Status = EFI_DEVICE_ERROR;
    goto Done;
  }
  SetStage (6);
  Status = ReadExact (File, (VOID *)(UINTN)ADSP_BASE, ADSP_SIZE);
  if (EFI_ERROR (Status)) {
    goto Done;
  }
  SetStage (12);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)ADSP_BASE, ADSP_SIZE);
  SetStage (7);
  ReturnCode = ScmCall (SCM_PAS_AUTH_RESET, 1, ADSP_PAS_ID, 0, 0, &Result);
  Diagnostic[2] = ReturnCode;
  Diagnostic[3] = Result;
  Status = (ReturnCode == 0 && Result == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
  if (!EFI_ERROR (Status)) {
    SetStage (8);
  }

Done:
  MmioAnd32 (GCC_APCS_CLOCK_VOTE, ~(GCC_CRYPTO_VOTES & ~SavedVotes));
  gBS->FreePages (Metadata, Pages);
  return Status;
}

STATIC VOID EFIAPI
StartAdsp (EFI_EVENT Event, VOID *Context)
{
  EFI_HANDLE *Handles;
  UINTN Count, Index;
  EFI_STATUS Status;
  volatile UINT32 *Diagnostic = (VOID *)(UINTN)ADSP_DIAGNOSTICS;

  gBS->CloseEvent (Event);
  if (InitInterrupted ()) {
    Diagnostic[4] = (UINT32)EFI_ABORTED;
    SetStage (16);
    J250fRamLogWrite ("[ADSP] previous init interrupted; skipped\r\n",
                      sizeof ("[ADSP] previous init interrupted; skipped\r\n") - 1);
    return;
  }
  SetStage (1);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)ADSP_DIAGNOSTICS, 5 * sizeof (UINT32));
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }
  for (Index = 0; Index < Count; ++Index) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
    EFI_FILE_PROTOCOL *Root, *File;
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status) || EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    Status = Root->Open (Root, &File, L"\\J250F-ADSP.bin", EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      Status = LoadAdsp (File);
      File->Close (File);
      Root->Close (Root);
      Diagnostic[4] = (UINT32)Status;
      WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)ADSP_DIAGNOSTICS, 5 * sizeof (UINT32));
      DEBUG ((DEBUG_WARN, "J250F ADSP signed firmware: %r\n", Status));
      break;
    }
    Root->Close (Root);
  }
  gBS->FreePool (Handles);
}

EFI_STATUS EFIAPI
J250fAdspEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_EVENT Event;
  volatile UINT32 *Diagnostic = (VOID *)(UINTN)ADSP_DIAGNOSTICS;
  Diagnostic[0] = SIGNATURE_32 ('A', 'D', 'S', 'P');
  Diagnostic[1] = Diagnostic[2] = Diagnostic[3] = Diagnostic[4] = 0;
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)ADSP_DIAGNOSTICS, 5 * sizeof (UINT32));
  // The direct Windows boot path signals EndOfDxe before loading bootarm.efi.
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, StartAdsp, NULL,
                            &gEfiEndOfDxeEventGroupGuid, &Event);
}
