/** @file
  Stage-1 CPU1 diagnostic monitor definitions for MSM8917 (J250F).
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef J250F_CPU1_MON_H_
#define J250F_CPU1_MON_H_

#include <Uefi.h>

#define J250F_CPU1_CODE_BASE    0xD8000000U
#define J250F_CPU1_MAILBOX_BASE 0xD8001000U
#define J250F_CPU1_CRASH_BASE   (J250F_CPU1_MAILBOX_BASE + 0x100U)
#define J250F_CPU1_LOG_BASE     0xD8002000U
#define J250F_CPU1_MAGIC        0x43505531U /* "CPU1" */
#define J250F_CPU1_CRASH_MAGIC  0x43525348U /* "CRSH" */
#define J250F_CPU1_LOG_MAGIC    0x43314C47U /* "C1LG" */
#define J250F_CPU1_LOG_MAX      120U

typedef struct {
  UINT32 Magic;      /* 0x00 */
  UINT32 Version;    /* 0x04 */
  UINT32 State;      /* 0x08 */
  UINT32 Mpidr;      /* 0x0C */
  UINT32 Cpsr;       /* 0x10 */
  UINT32 Sctlr;      /* 0x14 */
  UINT32 Heartbeat;  /* 0x18 */
  UINT32 CntpctLo;   /* 0x1C */
  UINT32 CntpctHi;   /* 0x20 */
  UINT32 UsbHandoff; /* 0x24 */
  UINT32 UsbState;   /* 0x28 */
  UINT32 UsbResets;  /* 0x2C */
  UINT32 UsbSetups;  /* 0x30 */
  UINT32 WdtEn;      /* 0x34 */
  UINT32 WdtSts;     /* 0x38 */
  UINT32 KernelBase; /* 0x3C */
} J250F_CPU1_MAILBOX;

typedef struct {
  UINT32 Magic;           /* 0x00 */
  UINT32 BugCheckCode;    /* 0x04 */
  UINT32 BugCheckArgs[4]; /* 0x08..0x14 */
  UINT32 Pc;              /* 0x18 */
  UINT32 Lr;              /* 0x1C */
  UINT32 Sp;              /* 0x20 */
  UINT32 Cpsr;            /* 0x24 */
  UINT32 Dfsr;            /* 0x28 */
  UINT32 Dfar;            /* 0x2C */
  UINT32 Ifsr;            /* 0x30 */
  UINT32 Ifar;            /* 0x34 */
} J250F_CPU1_CRASH_RECORD;

typedef struct {
  UINT32 CntpctLo;
  UINT32 Tag;
  UINT32 Arg0;
  UINT32 Arg1;
  UINT32 Arg2;
  UINT32 Arg3;
} J250F_CPU1_LOG_ENTRY;

typedef struct {
  UINT32               Magic;
  UINT32               Count;
  UINT32               Dropped;
  UINT32               Reserved;
  J250F_CPU1_LOG_ENTRY Entries[J250F_CPU1_LOG_MAX];
} J250F_CPU1_LOG;

STATIC_ASSERT (sizeof (J250F_CPU1_MAILBOX) == 64, "J250F_CPU1_MAILBOX size mismatch");
STATIC_ASSERT (sizeof (J250F_CPU1_CRASH_RECORD) == 56, "J250F_CPU1_CRASH_RECORD size mismatch");
STATIC_ASSERT (sizeof (J250F_CPU1_LOG) <= 0x1000, "J250F_CPU1_LOG exceeds 4 KiB");

VOID
EFIAPI
J250fCpu1MonLogPrevious (
  VOID
  );

VOID
EFIAPI
J250fCpu1MonStart (
  VOID
  );

VOID
EFIAPI
J250fCpu1MonSnapshot (
  IN CONST CHAR8  *Tag
  );

VOID
EFIAPI
J250fCpu1MonSignalUsbHandoff (
  VOID
  );

VOID
EFIAPI
J250fCpu1MonSetKernelBase (
  IN UINT32  KernelBase
  );

VOID
EFIAPI
J250fCpu1MonPatchBugCheck (
  IN UINT32  KernelBase
  );

#endif
