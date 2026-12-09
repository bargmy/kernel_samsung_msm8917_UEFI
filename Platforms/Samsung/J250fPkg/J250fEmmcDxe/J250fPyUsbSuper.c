/** @file
  Always-active PyUSB super-access protocol for J250F UEFI.
  EP0 handlers stay non-blocking: CMD_EXEC (0x84) and EFI_STAGE_EXEC (0x88)
  queue jobs for J250fPyUsbProcessJob() at TPL_APPLICATION.
  SPDX-License-Identifier: GPL-2.0-only
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include "J250fAdbShell.h"

#define PYUSB_CMD_CAP   16384U
#define PYUSB_STAGE_MAX (4U * 1024U * 1024U)
#define PYUSB_PKT_MAX   512U

#define JOB_IDLE    0U
#define JOB_QUEUED  1U
#define JOB_RUNNING 2U
#define JOB_DONE    3U

#define JOB_NONE 0U
#define JOB_CMD  1U
#define JOB_EFI  2U

extern EFI_STATUS EFIAPI J250fUsbDiagCommand(
  UINT16 Request, UINT16 Value, UINT16 Index, VOID *Output, UINTN *Length);

STATIC EFI_HANDLE mParentHandle = NULL;
STATIC UINT64 mCursorAddr = 0;
STATIC CHAR8 mCmdBuf[PYUSB_CMD_CAP];
STATIC UINTN mCmdLen = 0;
STATIC UINTN mCmdOff = 0;
STATIC CHAR8 mPendingCmd[PYUSB_PKT_MAX];
STATIC UINT8 *mStageBuf = NULL;
STATIC UINTN mStageSize = 0;
STATIC UINT32 mStatusFlags = 0;
STATIC volatile UINT32 mJobState = JOB_IDLE;
STATIC volatile UINT32 mJobType = JOB_NONE;
STATIC EFI_STATUS mLastStatus = EFI_SUCCESS;
STATIC UINT32 mHeartbeat = 0;
STATIC UINT32 mTimerCount = 0;
STATIC UINT32 mPollCount = 0;
STATIC UINT32 mEbsAttempts = 0;
STATIC EFI_STATUS mLastPollStatus = EFI_SUCCESS;

VOID EFIAPI J250fPyUsbInit(EFI_HANDLE ImageHandle, UINT32 Flags) {
  mParentHandle = ImageHandle;
  mStatusFlags = Flags;
}

VOID EFIAPI J250fPyUsbSetFlags(UINT32 Flags) {
  mStatusFlags = Flags;
}

VOID EFIAPI J250fPyUsbTick(VOID) {
  mHeartbeat++;
}

VOID EFIAPI J250fPyUsbRecordTimer(VOID) {
  mTimerCount++;
}

VOID EFIAPI J250fPyUsbRecordPoll(EFI_STATUS PollStatus) {
  mPollCount++;
  mLastPollStatus = PollStatus;
}

VOID EFIAPI J250fPyUsbRecordEbsAttempt(VOID) {
  mEbsAttempts++;
}

VOID EFIAPI J250fPyUsbProcessJob(VOID) {
  UINT32 Type;
  EFI_TPL Tpl;

  Tpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  if (mJobState != JOB_QUEUED) {
    gBS->RestoreTPL(Tpl);
    return;
  }
  mJobState = JOB_RUNNING;
  Type = mJobType;
  gBS->RestoreTPL(Tpl);

  if (Type == JOB_CMD) {
    mCmdOff = 0;
    mCmdLen = J250fAdbShellExecute(mPendingCmd, mCmdBuf, sizeof(mCmdBuf));
    if (mCmdLen >= sizeof(mCmdBuf)) mCmdLen = sizeof(mCmdBuf) - 1U;
    mCmdBuf[mCmdLen] = 0;
    mLastStatus = EFI_SUCCESS;
  } else if (Type == JOB_EFI) {
    EFI_HANDLE Img = NULL;
    EFI_STATUS S;
    if (mStageBuf == NULL || mStageSize == 0) {
      mLastStatus = EFI_NOT_READY;
    } else {
      S = gBS->LoadImage(FALSE, mParentHandle, NULL, mStageBuf, mStageSize, &Img);
      if (!EFI_ERROR(S) && Img != NULL) {
        S = gBS->StartImage(Img, NULL, NULL);
      }
      mLastStatus = S;
    }
  }

  Tpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  mJobState = JOB_DONE;
  gBS->RestoreTPL(Tpl);
}

EFI_STATUS EFIAPI J250fPyUsbIn(
  UINT16 Request, UINT16 Value, UINT16 Index, VOID *Output, UINTN *Length)
{
  UINTN MaxLen;
  if (Output == NULL || Length == NULL) return EFI_INVALID_PARAMETER;
  MaxLen = *Length;

  if (Request >= 0x70 && Request <= 0x72) {
    return J250fUsbDiagCommand(Request, Value, Index, Output, Length);
  }

  switch (Request) {
  case 0x80: { /* PING: 12-byte magic + 4-byte flags */
    STATIC CONST CHAR8 Magic[12] = "J250F-PYUSB1";
    if (MaxLen < 16) return EFI_BUFFER_TOO_SMALL;
    CopyMem(Output, Magic, 12);
    CopyMem((UINT8 *)Output + 12, &mStatusFlags, 4);
    *Length = 16;
    return EFI_SUCCESS;
  }
  case 0x82: { /* MEM_READ: reads up to 512 bytes from mCursorAddr, auto-inc */
    UINTN N = MaxLen;
    if (N == 0 || N > PYUSB_PKT_MAX) N = PYUSB_PKT_MAX;
    CopyMem(Output, (CONST VOID *)(UINTN)mCursorAddr, N);
    mCursorAddr += N;
    *Length = N;
    return EFI_SUCCESS;
  }
  case 0x85: { /* CMD_READ: [uint32 remaining][up to 508 bytes] */
    UINT32 Rem;
    UINTN Chunk;
    if (MaxLen < 4) return EFI_BUFFER_TOO_SMALL;
    Rem = (mCmdOff < mCmdLen) ? (UINT32)(mCmdLen - mCmdOff) : 0U;
    Chunk = (MaxLen - 4U);
    if (Chunk > Rem) Chunk = Rem;
    CopyMem(Output, &Rem, 4);
    if (Chunk > 0) {
      CopyMem((UINT8 *)Output + 4, mCmdBuf + mCmdOff, Chunk);
      mCmdOff += Chunk;
    }
    *Length = 4U + Chunk;
    return EFI_SUCCESS;
  }
  case 0x88: { /* EFI_STAGE_EXEC: queue async LoadImage+StartImage */
    UINT64 Status64;
    if (MaxLen < 8) return EFI_BUFFER_TOO_SMALL;
    if (mJobState == JOB_QUEUED || mJobState == JOB_RUNNING) {
      Status64 = (UINT64)EFI_ALREADY_STARTED;
    } else if (mStageBuf == NULL || mStageSize == 0) {
      Status64 = (UINT64)EFI_NOT_READY;
    } else {
      mJobType = JOB_EFI;
      mJobState = JOB_QUEUED;
      Status64 = (UINT64)EFI_SUCCESS;
    }
    CopyMem(Output, &Status64, 8);
    *Length = 8;
    return EFI_SUCCESS;
  }
  case 0x89: { /* SYS_INFO: [SystemTable, gBS, gRT, ParentHandle, Cursor, StageSize] */
    UINT64 Info[6];
    if (MaxLen < sizeof(Info)) return EFI_BUFFER_TOO_SMALL;
    Info[0] = (UINT64)(UINTN)gST;
    Info[1] = (UINT64)(UINTN)gBS;
    Info[2] = (UINT64)(UINTN)gRT;
    Info[3] = (UINT64)(UINTN)mParentHandle;
    Info[4] = mCursorAddr;
    Info[5] = (UINT64)mStageSize;
    CopyMem(Output, Info, sizeof(Info));
    *Length = sizeof(Info);
    return EFI_SUCCESS;
  }
  case 0x8B: { /* JOB_STATUS: [state, type, hb, cmdLen, timerCnt, pollCnt, ebsCnt, resv, lastSt, flags, lastPollSt] */
    UINT32 Head[8];
    UINT64 Tail[3];
    if (MaxLen < 56) return EFI_BUFFER_TOO_SMALL;
    Head[0] = mJobState;
    Head[1] = mJobType;
    Head[2] = mHeartbeat;
    Head[3] = (UINT32)mCmdLen;
    Head[4] = mTimerCount;
    Head[5] = mPollCount;
    Head[6] = mEbsAttempts;
    Head[7] = 0;
    Tail[0] = (UINT64)mLastStatus;
    Tail[1] = (UINT64)mStatusFlags;
    Tail[2] = (UINT64)mLastPollStatus;
    CopyMem(Output, Head, sizeof(Head));
    CopyMem((UINT8 *)Output + sizeof(Head), Tail, sizeof(Tail));
    *Length = 56;
    return EFI_SUCCESS;
  }
  default:
    return EFI_UNSUPPORTED;
  }
}

EFI_STATUS EFIAPI J250fPyUsbOut(
  UINT16 Request, UINT16 Value, UINT16 Index, CONST VOID *Input, UINTN Length)
{
  (VOID)Value;
  (VOID)Index;

  switch (Request) {
  case 0x81: { /* SET_ADDR: 8-byte little-endian address */
    if (Input == NULL || Length != 8) return EFI_INVALID_PARAMETER;
    CopyMem(&mCursorAddr, Input, 8);
    return EFI_SUCCESS;
  }
  case 0x83: { /* MEM_WRITE: writes Length bytes to mCursorAddr, auto-inc */
    if (Length > 0) {
      if (Input == NULL) return EFI_INVALID_PARAMETER;
      CopyMem((VOID *)(UINTN)mCursorAddr, Input, Length);
      mCursorAddr += Length;
    }
    return EFI_SUCCESS;
  }
  case 0x84: { /* CMD_EXEC: queue ASCII command for worker loop */
    UINTN N = Length;
    if (mJobState == JOB_QUEUED || mJobState == JOB_RUNNING) {
      mLastStatus = EFI_ALREADY_STARTED;
      return EFI_SUCCESS;
    }
    if (N >= sizeof(mPendingCmd)) N = sizeof(mPendingCmd) - 1U;
    if (N > 0 && Input != NULL) CopyMem(mPendingCmd, Input, N);
    mPendingCmd[N] = 0;
    mCmdOff = 0;
    mCmdLen = 0;
    mJobType = JOB_CMD;
    mJobState = JOB_QUEUED;
    return EFI_SUCCESS;
  }
  case 0x86: { /* EFI_STAGE_RESET: allocate/reset 4MiB RAM staging buffer */
    EFI_STATUS S;
    if (mStageBuf == NULL) {
      S = gBS->AllocatePool(EfiLoaderData, PYUSB_STAGE_MAX, (VOID **)&mStageBuf);
      if (EFI_ERROR(S)) return S;
    }
    mStageSize = 0;
    return EFI_SUCCESS;
  }
  case 0x87: { /* EFI_STAGE_WRITE: append bytes to staging buffer */
    if (mStageBuf == NULL) return EFI_NOT_READY;
    if (Length > PYUSB_STAGE_MAX - mStageSize) return EFI_OUT_OF_RESOURCES;
    if (Length > 0 && Input != NULL) {
      CopyMem(mStageBuf + mStageSize, Input, Length);
      mStageSize += Length;
    }
    return EFI_SUCCESS;
  }
  case 0x8A: { /* REBOOT */
    gRT->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
    return EFI_SUCCESS;
  }
  default:
    return EFI_UNSUPPORTED;
  }
}
