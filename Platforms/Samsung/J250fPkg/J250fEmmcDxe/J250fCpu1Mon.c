/** @file
  Stage-1 CPU1 PSCI heartbeat monitor for MSM8917 (J250F).
  Runs in Upper RAM Reserved (0xD8000000) while CPU0 runs UEFI/Windows.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "J250fCpu1Mon.h"
#include <J250fRamLog.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/TimerLib.h>

#define PSCI_VERSION_SMC32       0x84000000U
#define PSCI_CPU_ON_SMC32        0x84000003U
#define PSCI_AFFINITY_INFO_SMC32 0x84000004U
#define J250F_CPU1_MPIDR         0x00000101U

/*
  Position-independent ARM32 payload (assembled and verified with clang/llvm-objdump).
  Entered from PSCI CPU_ON with r0 = J250F_CPU1_MAILBOX_BASE, MMU off.
*/
STATIC CONST UINT32 mCpu1Payload[] = {
  0xF10C01C0U, /* cpsid aif */
  0xE280DA03U, /* add   sp, r0, #0x3000 */
  0xE3051531U, /* movw  r1, #0x5531 */
  0xE3441350U, /* movt  r1, #0x4350 */
  0xE5801000U, /* str   r1, [r0, #0x00] (Magic) */
  0xE3A01001U, /* mov   r1, #1 */
  0xE5801004U, /* str   r1, [r0, #0x04] (Version) */
  0xE5801008U, /* str   r1, [r0, #0x08] (State) */
  0xEE101FB0U, /* mrc   p15, #0, r1, c0, c0, #5 (MPIDR) */
  0xE580100CU, /* str   r1, [r0, #0x0C] */
  0xE10F1000U, /* mrs   r1, cpsr */
  0xE5801010U, /* str   r1, [r0, #0x10] */
  0xEE111F10U, /* mrc   p15, #0, r1, c1, c0, #0 (SCTLR) */
  0xE5801014U, /* str   r1, [r0, #0x14] */
  0xE3A02000U, /* mov   r2, #0 */
  /* loop: */
  0xE2822001U, /* add   r2, r2, #1 */
  0xE5802018U, /* str   r2, [r0, #0x18] (Heartbeat) */
  0xEC543F0EU, /* mrrc  p15, #0, r3, r4, c14 (CNTPCT) */
  0xE580301CU, /* str   r3, [r0, #0x1C] (CntpctLo) */
  0xE5804020U, /* str   r4, [r0, #0x20] (CntpctHi) */
  0xF57FF04FU, /* dsb   sy */
  0xE3A05801U, /* mov   r5, #0x10000 */
  /* delay: */
  0xE2555001U, /* subs  r5, r5, #1 */
  0x1AFFFFFDU, /* bne   delay */
  0xEAFFFFF5U  /* b     loop */
};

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
  CHAR8                             Text[256];
  UINTN                             Len;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] prev magic=0x%08x ver=%u state=%u mpidr=0x%08x cpsr=0x%08x sctlr=0x%08x hb=%u cntpct=0x%08x%08x\r\n",
          Mbox->Magic,
          Mbox->Version,
          Mbox->State,
          Mbox->Mpidr,
          Mbox->Cpsr,
          Mbox->Sctlr,
          Mbox->Heartbeat,
          Mbox->CntpctHi,
          Mbox->CntpctLo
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

  CopyMem ((VOID *)(UINTN)J250F_CPU1_CODE_BASE, mCpu1Payload, sizeof (mCpu1Payload));
  ZeroMem ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  ZeroMem ((VOID *)(UINTN)J250F_CPU1_CRASH_BASE, sizeof (J250F_CPU1_CRASH_RECORD));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_CODE_BASE, sizeof (mCpu1Payload));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_CRASH_BASE, sizeof (J250F_CPU1_CRASH_RECORD));

  ZeroMem (&Smc, sizeof (Smc));
  Smc.Arg0 = PSCI_CPU_ON_SMC32;
  Smc.Arg1 = J250F_CPU1_MPIDR;
  Smc.Arg2 = J250F_CPU1_CODE_BASE;
  Smc.Arg3 = J250F_CPU1_MAILBOX_BASE;
  ArmCallSmc (&Smc);
  CpuOnRet = (INT32)Smc.Arg0;

  Mbox = (volatile J250F_CPU1_MAILBOX *)(UINTN)J250F_CPU1_MAILBOX_BASE;
  MicroSecondDelay (20000);
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  Hb0 = Mbox->Heartbeat;

  MicroSecondDelay (20000);
  InvalidateDataCacheRange ((VOID *)(UINTN)J250F_CPU1_MAILBOX_BASE, sizeof (J250F_CPU1_MAILBOX));
  Hb1 = Mbox->Heartbeat;

  Len = AsciiSPrint (
          Text,
          sizeof (Text),
          "[CPU1MON] start psci=0x%08x aff=%d cpu_on=%d magic=0x%08x hb0=%u hb1=%u delta=%u mpidr=0x%08x cpsr=0x%08x sctlr=0x%08x\r\n",
          PsciVer,
          AffState,
          CpuOnRet,
          Mbox->Magic,
          Hb0,
          Hb1,
          Hb1 - Hb0,
          Mbox->Mpidr,
          Mbox->Cpsr,
          Mbox->Sctlr
          );
  LogLine (Text, Len);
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
