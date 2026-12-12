/** @file
  Stage-1 CPU1 PSCI heartbeat monitor for MSM8917 (J250F).
  Runs in Upper RAM Reserved (0xD8000000) while CPU0 runs UEFI/Windows.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "J250fCpu1Mon.h"
#include "J250fCpu1MonPayload.h"
#include <Protocol/J250fDisplayHandoff.h>
#include "J250fSdccTrace.h"

#include <J250fRamLog.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>

STATIC_ASSERT(sizeof(mCpu1Payload) <= J250F_CPU1_CODE_SIZE,
              "CPU1 payload exceeds its reserved code window");
STATIC_ASSERT(J250F_SDCC_TRACE_BASE >= J250F_CPU1_CRASH_BASE + sizeof(J250F_CPU1_CRASH_RECORD),
              "SDCC trace overlaps CPU1 crash record");
STATIC_ASSERT(J250F_SDCC_TRACE_BASE + J250F_SDCC_TRACE_SIZE <= J250F_CPU1_LOG_BASE,
              "SDCC trace overlaps CPU1 event log");
STATIC_ASSERT(J250F_CPU1_CODE_BASE + J250F_CPU1_CODE_SIZE <= J250F_SDCC_COMMAND_BASE,
              "SDCC command trace overlaps CPU1 payload");
STATIC_ASSERT(J250F_CPU1_CODE_BASE + J250F_CPU1_CODE_SIZE <= J250_DISPLAY_HANDOFF_ADDRESS,
              "Display ownership page overlaps CPU1 payload");
STATIC_ASSERT(J250_DISPLAY_HANDOFF_ADDRESS + J250_DISPLAY_HANDOFF_BYTES <= J250F_SDCC_COMMAND_BASE,
              "Display ownership page overlaps SDCC command trace");

#define PSCI_VERSION_SMC32       0x84000000U
#define PSCI_CPU_ON_SMC32        0x84000003U
#define PSCI_AFFINITY_INFO_SMC32 0x84000004U
#define J250F_CPU1_MPIDR         0x00000101U

STATIC
VOID
LogLine (
  IN CONST CHAR8  *Text,
  IN UINTN        Length
  )
{
  J250fRamLogWrite (Text, Length);
  SerialPortWrite ((UINT8 *)Text, Length);
}

VOID
EFIAPI
J250fCpu1MonLogPrevious (
  VOID
  )
{
  volatile J250F_CPU1_MAILBOX       *Mbox;
  volatile J250F_CPU1_CRASH_RECORD  *Crash;
  volatile J250F_CPU1_LOG           *Log;
  CHAR8                             Text[256];
  UINTN                             Len;
  UINT32                            Index;
  UINT32                            Count;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] prev magic=0x%08x ver=%u state=%u mpidr=0x%08x cpsr=0x%08x sctlr=0x%08x hb=%u cntpct=0x%08x%08x usb=%u rst=%u setup=%u wdt_en=0x%x wdt_sts=0x%x\r\n",
          Mbox->Magic,
          Mbox->Version,
          Mbox->State,
          Mbox->Mpidr,
          Mbox->Cpsr,
          Mbox->Sctlr,
          Mbox->Heartbeat,
          Mbox->CntpctHi,
          Mbox->CntpctLo,
          Mbox->UsbState,
          Mbox->UsbResets,
          Mbox->UsbSetups,
          Mbox->WdtEn,
          Mbox->WdtSts
          );
  LogLine (Text, Len);

  Crash = (volatile J250F_CPU1_CRASH_RECORD *)(UINTN)J250F_CPU1_CRASH_BASE;
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_CRASH_BASE, sizeof (J250F_CPU1_CRASH_RECORD));
  if (Crash->Magic == J250F_CPU1_CRASH_MAGIC) {
    Len = AsciiSPrint (
            Text,
            sizeof (Text),
            "[CPU1MON] prev_crash code=0x%08x args=%08x,%08x,%08x,%08x pc=%08x lr=%08x sp=%08x cpsr=%08x dfsr=%08x dfar=%08x ifsr=%08x ifar=%08x\r\n",
            Crash->BugCheckCode,
            Crash->BugCheckArgs[0],
            Crash->BugCheckArgs[1],
            Crash->BugCheckArgs[2],
            Crash->BugCheckArgs[3],
            Crash->Pc,
            Crash->Lr,
            Crash->Sp,
            Crash->Cpsr,
            Crash->Dfsr,
            Crash->Dfar,
            Crash->Ifsr,
            Crash->Ifar
            );
    LogLine (Text, Len);
  }

  Log = (volatile J250F_CPU1_LOG *)(UINTN)J250F_CPU1_LOG_BASE;
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_LOG_BASE, sizeof (J250F_CPU1_LOG));
  if (Log->Magic == J250F_CPU1_LOG_MAGIC) {
    Count = Log->Count;
    if (Count > J250F_CPU1_LOG_MAX) {
      Count = J250F_CPU1_LOG_MAX;
    }
    Len = AsciiSPrint (
            Text,
            sizeof (Text),
            "[CPU1LOG] count=%u dropped=%u\r\n",
            Count,
            Log->Dropped
            );
    LogLine (Text, Len);
    for (Index = 0; Index < Count; Index++) {
      UINT32 Tag = Log->Entries[Index].Tag;
      Len = AsciiSPrint (
              Text,
              sizeof (Text),
              "[CPU1LOG] #%u t=0x%08x %c%c%c%c a0=%08x a1=%08x a2=%08x a3=%08x\r\n",
              Index,
              Log->Entries[Index].CntpctLo,
              (CHAR8)(Tag & 0xFFU),
              (CHAR8)((Tag >> 8) & 0xFFU),
              (CHAR8)((Tag >> 16) & 0xFFU),
              (CHAR8)((Tag >> 24) & 0xFFU),
              Log->Entries[Index].Arg0,
              Log->Entries[Index].Arg1,
              Log->Entries[Index].Arg2,
              Log->Entries[Index].Arg3
              );
      LogLine (Text, Len);
    }
  }
}

VOID
EFIAPI
J250fCpu1MonStart (
  VOID
  )
{
  ARM_SMC_ARGS                 Smc;
  UINT32                       PsciVer;
  INT32                        AffState;
  INT32                        CpuOnRet;
  UINT32                       Hb0;
  UINT32                       Hb1;
  volatile J250F_CPU1_MAILBOX  *Mbox;
  CHAR8                        Text[256];
  UINTN                        Len;

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = PSCI_VERSION_SMC32;
  ArmCallSmc (&Smc);
  PsciVer = (UINT32)Smc.Arg0;

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = PSCI_AFFINITY_INFO_SMC32;
  Smc.Arg1 = J250F_CPU1_MPIDR;
  Smc.Arg2 = 0;
  ArmCallSmc (&Smc);
  AffState = (INT32)Smc.Arg0;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;

  CopyMem ((VOID *)(UINTN)J250F_CPU1_CODE_BASE, mCpu1Payload, sizeof (mCpu1Payload));
  ZeroMem ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  ZeroMem ((VOID *)(UINTN)J250F_CPU1_CRASH_BASE, sizeof (J250F_CPU1_CRASH_RECORD));
  ZeroMem ((VOID *)(UINTN)J250F_SDCC_TRACE_BASE, J250F_SDCC_TRACE_SIZE);
  ZeroMem ((VOID *)(UINTN)J250F_SDCC_COMMAND_BASE, J250F_SDCC_COMMAND_HEADER);
  *(volatile UINT32 *)(UINTN)J250F_SDCC_POWER_ARM = 0;
  ZeroMem ((VOID *)(UINTN)J250F_CPU1_LOG_BASE, sizeof (J250F_CPU1_LOG));
#if defined(J250F_USB_HOST) && J250F_USB_HOST
  Mbox->UsbHandoff = 0U;
#else
  Mbox->UsbHandoff = 1U;
#endif
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_CODE_BASE, sizeof (mCpu1Payload));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_CRASH_BASE, sizeof (J250F_CPU1_CRASH_RECORD));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_SDCC_TRACE_BASE, J250F_SDCC_TRACE_SIZE);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_SDCC_COMMAND_BASE, J250F_SDCC_COMMAND_HEADER);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_SDCC_POWER_ARM, sizeof (UINT32));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_LOG_BASE, sizeof (J250F_CPU1_LOG));

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = PSCI_CPU_ON_SMC32;
  Smc.Arg1 = J250F_CPU1_MPIDR;
  Smc.Arg2 = J250F_CPU1_CODE_BASE;
  Smc.Arg3 = J250F_CPU1_MAILBOX_BASE;
  ArmCallSmc (&Smc);
  CpuOnRet = (INT32)Smc.Arg0;

  MicroSecondDelay (20000);
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  Hb0 = Mbox->Heartbeat;

  MicroSecondDelay (20000);
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  Hb1 = Mbox->Heartbeat;

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] start psci=0x%08x aff=%d cpu_on=%d magic=0x%08x hb0=%u hb1=%u delta=%u usb=%u rst=%u setup=%u mpidr=0x%08x cpsr=0x%08x sctlr=0x%08x\r\n",
          PsciVer,
          AffState,
          CpuOnRet,
          Mbox->Magic,
          Hb0,
          Hb1,
          Hb1 - Hb0,
          Mbox->UsbState,
          Mbox->UsbResets,
          Mbox->UsbSetups,
          Mbox->Mpidr,
          Mbox->Cpsr,
          Mbox->Sctlr
          );
  LogLine (Text, Len);
}

VOID EFIAPI J250fCpu1MonArmSdccTrace (IN BOOLEAN ServicePower)
{
  *(volatile UINT32 *)(UINTN)J250F_SDCC_POWER_ARM = ServicePower ? 1U : 2U;
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_SDCC_POWER_ARM, sizeof (UINT32));
}

VOID
EFIAPI
J250fCpu1MonSnapshot (
  IN CONST CHAR8  *Tag
  )
{
  volatile J250F_CPU1_MAILBOX  *Mbox;
  CHAR8                        Text[160];
  UINTN                        Len;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] %a magic=0x%08x hb=%u cntpct=0x%08x%08x\r\n",
          Tag != NULL ? Tag : "snap",
          Mbox->Magic,
          Mbox->Heartbeat,
          Mbox->CntpctHi,
          Mbox->CntpctLo
          );
  LogLine (Text, Len);
}

VOID
EFIAPI
J250fCpu1MonSignalUsbHandoff (
  VOID
  )
{
  volatile J250F_CPU1_MAILBOX  *Mbox;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
#if defined(J250F_USB_HOST) && J250F_USB_HOST
  Mbox->UsbHandoff = 0U;
#else
  Mbox->UsbHandoff = 1U;
#endif
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
}

VOID
EFIAPI
J250fCpu1MonSetKernelBase (
  IN UINT32  KernelBase
  )
{
  volatile J250F_CPU1_MAILBOX  *Mbox;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
  Mbox->KernelBase = KernelBase;
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
}

VOID
EFIAPI
J250fCpu1MonPatchBugCheck (
  IN UINT32  KernelBase
  )
{
#if !defined(J250F_LEGACY_BUGCHECK_TRAP) || !J250F_LEGACY_BUGCHECK_TRAP
  /* Normal Windows bugchecks must reach the miniport SystemDisplay DDIs.
     Preserve the old capture stub below for explicitly selected debug builds. */
  (VOID)KernelBase;
#else
  /* Thumb-2 stub at KeBugCheckEx (RVA 0x181B98): saves BugCheck + fault regs to KiBugCheckData (RVA 0x1DF780) and halts. */
  STATIC CONST UINT8  mBugCheckStub[] = {
    0x73, 0xB6, 0x00, 0x9C, 0x4D, 0xF6, 0xD8, 0x3C, 0xC0, 0xF2, 0x05, 0x0C,
    0xFC, 0x44, 0xCC, 0xF8, 0x00, 0x00, 0xCC, 0xF8, 0x04, 0x10, 0xCC, 0xF8,
    0x08, 0x20, 0xCC, 0xF8, 0x0C, 0x30, 0xCC, 0xF8, 0x10, 0x40, 0xCC, 0xF8,
    0x14, 0xE0, 0xCC, 0xF8, 0x18, 0xD0, 0xEF, 0xF3, 0x00, 0x85, 0xCC, 0xF8,
    0x1C, 0x50, 0x15, 0xEE, 0x10, 0x5F, 0xCC, 0xF8, 0x20, 0x50, 0x16, 0xEE,
    0x10, 0x5F, 0xCC, 0xF8, 0x24, 0x50, 0x15, 0xEE, 0x30, 0x5F, 0xCC, 0xF8,
    0x28, 0x50, 0x16, 0xEE, 0x50, 0x5F, 0xCC, 0xF8, 0x2C, 0x50,
    0x07, 0xEE, 0x18, 0x1F, 0xBF, 0xF3, 0x6F, 0x8F, 0x17, 0xEE, 0x14, 0x5F,
    0xCC, 0xF8, 0x30, 0x50, 0x15, 0xF0, 0x01, 0x0F, 0x08, 0xD1, 0x21, 0xF0,
    0x3F, 0x05, 0x04, 0x26, 0x07, 0xEE, 0x3A, 0x5F, 0x05, 0xF1, 0x40, 0x05,
    0x01, 0x3E, 0xF9, 0xD1, 0x6D, 0x46, 0x07, 0xEE, 0x18, 0x5F, 0xBF, 0xF3,
    0x6F, 0x8F, 0x17, 0xEE, 0x14, 0x5F, 0xCC, 0xF8, 0x34, 0x50, 0x15, 0xF0,
    0x01, 0x0F, 0x09, 0xD1, 0x6D, 0x46, 0x25, 0xF0, 0x3F, 0x05, 0x10, 0x26,
    0x07, 0xEE, 0x3A, 0x5F, 0x05, 0xF1, 0x40, 0x05, 0x01, 0x3E, 0xF9, 0xD1,
    0x0C, 0xF1, 0x30, 0x05, 0x07, 0xEE, 0x3A, 0x5F, 0x07, 0xEE,
    0x3A, 0xCF, 0x0C, 0xF1, 0x20, 0x05, 0x07, 0xEE, 0x3A, 0x5F, 0xBF, 0xF3,
    0x4F, 0x8F, 0xFE, 0xE7
  };
  VOID                *Target;
  CHAR8               Text[96];
  UINTN               Len;

  if (KernelBase == 0U) {
    return;
  }

  Target = (VOID *)(UINTN)(KernelBase + 0x00181B98U);
  CopyMem (Target, mBugCheckStub, sizeof (mBugCheckStub));
  WriteBackInvalidateDataCacheRange (Target, sizeof (mBugCheckStub));
  InvalidateInstructionCacheRange (Target, sizeof (mBugCheckStub));

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] patched KeBugCheckEx at 0x%08x\r\n",
          (UINT32)(UINTN)Target
          );
  LogLine (Text, Len);
#endif
}
