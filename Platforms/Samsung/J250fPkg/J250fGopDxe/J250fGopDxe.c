/** @file
  Samsung J250F inherited-framebuffer GOP.

  Samsung aboot initializes the panel with packed BGR888 scanout. The GOP
  exposes a separate linear BGRX framebuffer to Windows and mirrors it to
  the panel until the Windows handoff. At ExitBootServices the display pipe
  can switch to direct BGRX scanout without changing the panel mode.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiDxe.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/J250fTextLog.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/EdidActive.h>
#include <Protocol/J250fDisplaySync.h>
#include <Protocol/J250fDisplayHandoff.h>
#include <Protocol/J250fGpuHandoff.h>
#include <Configuration/J250fDisplay.h>
#include <Resources/font5x12.h>

#ifndef J250F_GOP_NATIVE_BGRX
#define J250F_GOP_NATIVE_BGRX 0
#endif

#define J250F_FB_REGION_BASE  0xA8000000u
#define J250F_FB_REGION_SIZE  0x00300000u

typedef struct {
  VENDOR_DEVICE_PATH      Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} J250F_GOP_DEVICE_PATH;

STATIC J250F_GOP_DEVICE_PATH mDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      { (UINT8)sizeof(VENDOR_DEVICE_PATH),
        (UINT8)(sizeof(VENDOR_DEVICE_PATH) >> 8) }
    },
    J250F_DISPLAY_DEVICE_GUID
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { (UINT8)sizeof(EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION mInfo;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE    mMode;
STATIC EFI_HANDLE                           mHandle;
STATIC UINT8                               *mPixels;
STATIC UINTN                                mWidth;
STATIC UINTN                                mHeight;
STATIC UINTN                                mStride;
STATIC UINTN                                mBytesPerPixel;
STATIC UINTN                                mFramebufferBytes;
STATIC BOOLEAN                              mNativeBgrx = (J250F_GOP_NATIVE_BGRX != 0);
STATIC UINT8                               *mShadowBgrx = NULL;
STATIC UINT8                               *mShadowSnap = NULL;
STATIC EFI_EVENT                            mShadowTimer = NULL;
STATIC EFI_EVENT                            mShadowEbs = NULL;
STATIC BOOLEAN                              mShadowActive;
STATIC J250F_TEXT_LOG                      *mPanelLog;
STATIC UINT32                              mPanelRevision;
STATIC BOOLEAN                             mPanelWasVisible;
STATIC BOOLEAN                             mShadowRepaint;
STATIC BOOLEAN                             mWindowsDisplayStarted;
STATIC UINT8                               *mPreviousFrame;

typedef struct {
  UINT32 Magic;
  UINT32 Crc;
} J250F_FRAME_MARKER;

STATIC_ASSERT(sizeof(J250F_FRAME_MARKER) == 8U, "Windows frame marker layout");
STATIC_ASSERT(J250F_SHADOW_WIDTH * J250F_SHADOW_HEIGHT * 4U + sizeof(J250F_FRAME_MARKER) <=
              J250F_SHADOW_SIZE, "Windows frame must fit the reserved range");

EFI_STATUS EFIAPI J250fStartWindowsScanout(VOID);
EFI_STATUS EFIAPI J250fDescribeWindowsScanout(OUT J250_DISPLAY_HANDOFF *Handoff);

STATIC EFI_STATUS EFIAPI J250fQueryMode(
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This,
  IN UINT32 ModeNumber,
  OUT UINTN *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info
  );

STATIC EFI_STATUS EFIAPI J250fSetMode(
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This,
  IN UINT32 ModeNumber
  );

STATIC EFI_STATUS EFIAPI J250fBlt(
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This,
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *BltBuffer OPTIONAL,
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION BltOperation,
  IN UINTN SourceX,
  IN UINTN SourceY,
  IN UINTN DestinationX,
  IN UINTN DestinationY,
  IN UINTN Width,
  IN UINTN Height,
  IN UINTN Delta OPTIONAL
  );

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL mGop = {
  J250fQueryMode,
  J250fSetMode,
  J250fBlt,
  &mMode
};

STATIC BOOLEAN
ScreenRectFits(UINTN X, UINTN Y, UINTN W, UINTN H)
{
  return W != 0 && H != 0 &&
         X < mWidth && Y < mHeight &&
         W <= mWidth - X && H <= mHeight - Y;
}

STATIC UINT8 *
PhysicalPixel(UINTN X, UINTN Y)
{
  return mPixels + (Y * mStride + X) * mBytesPerPixel;
}

STATIC BOOLEAN UseWindowsFramebuffer(VOID)
{
  return mShadowActive && mPanelLog != NULL && mPanelLog->SuppressPanel;
}

STATIC UINT8 *WindowsPixel(UINTN X, UINTN Y)
{
  return mShadowBgrx + (Y * mStride + X) * 4;
}

/* The inherited 24-bit Samsung panel buffer uses B, G, R byte order.
   The optional 32-bit case must match the ACTUAL MDP scanout byte order. */
STATIC VOID
PutPixel(UINTN X, UINTN Y, CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *P)
{
  UINT8 *Dst = PhysicalPixel(X, Y);
  if (UseWindowsFramebuffer()) {
    CopyMem(WindowsPixel(X, Y), P, sizeof(*P));
    return;
  }
  if (mBytesPerPixel == 3) {
    Dst[0] = P->Blue;
    Dst[1] = P->Green;
    Dst[2] = P->Red;
  } else {
    if (mNativeBgrx) {
      Dst[0] = P->Blue;
      Dst[1] = P->Green;
      Dst[2] = P->Red;
    } else {
      Dst[0] = P->Red;
      Dst[1] = P->Green;
      Dst[2] = P->Blue;
    }
    Dst[3] = 0;
  }
}

STATIC VOID
GetPixel(UINTN X, UINTN Y, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *P)
{
  CONST UINT8 *Src = PhysicalPixel(X, Y);
  if (UseWindowsFramebuffer()) {
    CopyMem(P, WindowsPixel(X, Y), sizeof(*P));
    P->Reserved = 0;
    return;
  }
  if (mBytesPerPixel == 3) {
    P->Blue = Src[0];
    P->Green = Src[1];
    P->Red = Src[2];
  } else {
    if (mNativeBgrx) {
      P->Blue = Src[0];
      P->Green = Src[1];
      P->Red = Src[2];
    } else {
      P->Red = Src[0];
      P->Green = Src[1];
      P->Blue = Src[2];
    }
  }
  P->Reserved = 0;
}

STATIC VOID
FlushRect(UINTN X, UINTN Y, UINTN W, UINTN H)
{
  if (UseWindowsFramebuffer()) return;
  UINT8 *First = PhysicalPixel(X, Y);
  UINTN Size = (H - 1) * mStride * mBytesPerPixel +
               W * mBytesPerPixel;
  WriteBackInvalidateDataCacheRange(First, Size);
}

STATIC EFI_STATUS
CheckBufferLayout(UINTN BufferX, UINTN BufferY,
                  UINTN Width, UINTN Height, UINTN *Delta)
{
  UINTN RowBytes;
  UINTN LastRow;

  if (BufferX > MAX_UINTN / sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL) - Width)
    return EFI_INVALID_PARAMETER;

  RowBytes = (BufferX + Width) * sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  if (*Delta == 0)
    *Delta = Width * sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  if (*Delta < RowBytes || BufferY > MAX_UINTN - (Height - 1))
    return EFI_INVALID_PARAMETER;

  LastRow = BufferY + Height - 1;
  if (LastRow > (MAX_UINTN - RowBytes) / *Delta)
    return EFI_INVALID_PARAMETER;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
J250fQueryMode(IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This,
               IN UINT32 ModeNumber, OUT UINTN *SizeOfInfo,
               OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info)
{
  EFI_STATUS Status;
  if (This != &mGop || SizeOfInfo == NULL || Info == NULL)
    return EFI_INVALID_PARAMETER;
  *Info = NULL;
  if (ModeNumber != 0)
    return EFI_INVALID_PARAMETER;

  Status = gBS->AllocatePool(
    EfiBootServicesData, sizeof(mInfo), (VOID **)Info);
  if (EFI_ERROR(Status))
    return Status;
  CopyMem(*Info, &mInfo, sizeof(mInfo));
  *SizeOfInfo = sizeof(mInfo);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
J250fSetMode(IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This, IN UINT32 ModeNumber)
{
  if (This != &mGop || ModeNumber != 0)
    return EFI_INVALID_PARAMETER;
  DEBUG((DEBUG_WARN, "[GOP] SetMode(0)\n"));
  /* No alternate timings: the original Samsung bootloader owns DSI init.
     Reprogramming MDSS without a board-specific sequence could blank panel. */
  mMode.Mode = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
J250fBlt(IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This,
         IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *BltBuffer OPTIONAL,
         IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION Op,
         IN UINTN SourceX, IN UINTN SourceY,
         IN UINTN DestinationX, IN UINTN DestinationY,
         IN UINTN Width, IN UINTN Height, IN UINTN Delta OPTIONAL)
{
  UINTN Row, Col, BufferX, BufferY;
  EFI_STATUS Status;
  EFI_TPL OldTpl;

  if (!J250DisplayFirmwareDrawingAllowed())
    return EFI_NOT_READY;

  if (This != &mGop || mPixels == NULL || Width == 0 || Height == 0 ||
      Op >= EfiGraphicsOutputBltOperationMax)
    return EFI_INVALID_PARAMETER;

  if (Op == EfiBltVideoFill || Op == EfiBltBufferToVideo) {
    if (!ScreenRectFits(DestinationX, DestinationY, Width, Height))
      return EFI_INVALID_PARAMETER;
  }
  if (Op == EfiBltVideoToBltBuffer || Op == EfiBltVideoToVideo) {
    if (!ScreenRectFits(SourceX, SourceY, Width, Height))
      return EFI_INVALID_PARAMETER;
  }
  if (Op == EfiBltVideoToVideo &&
      !ScreenRectFits(DestinationX, DestinationY, Width, Height))
    return EFI_INVALID_PARAMETER;

  if (Op != EfiBltVideoToVideo && BltBuffer == NULL)
    return EFI_INVALID_PARAMETER;

  if (Op == EfiBltBufferToVideo || Op == EfiBltVideoToBltBuffer) {
    BufferX = (Op == EfiBltBufferToVideo) ? SourceX : DestinationX;
    BufferY = (Op == EfiBltBufferToVideo) ? SourceY : DestinationY;
    Status = CheckBufferLayout(BufferX, BufferY, Width, Height, &Delta);
    if (EFI_ERROR(Status))
      return Status;
  }

  OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
  switch (Op) {
  case EfiBltVideoFill:
    for (Row = 0; Row < Height; ++Row)
      for (Col = 0; Col < Width; ++Col)
        PutPixel(DestinationX + Col, DestinationY + Row, BltBuffer);
    FlushRect(DestinationX, DestinationY, Width, Height);
    break;

  case EfiBltBufferToVideo:
    for (Row = 0; Row < Height; ++Row) {
      CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Src =
        (CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)(
          (CONST UINT8 *)BltBuffer + (SourceY + Row) * Delta +
          SourceX * sizeof(*BltBuffer));
      for (Col = 0; Col < Width; ++Col)
        PutPixel(DestinationX + Col, DestinationY + Row, &Src[Col]);
    }
    FlushRect(DestinationX, DestinationY, Width, Height);
    break;

  case EfiBltVideoToBltBuffer:
    for (Row = 0; Row < Height; ++Row) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Dst =
        (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)(
          (UINT8 *)BltBuffer + (DestinationY + Row) * Delta +
          DestinationX * sizeof(*BltBuffer));
      for (Col = 0; Col < Width; ++Col)
        GetPixel(SourceX + Col, SourceY + Row, &Dst[Col]);
    }
    break;

  case EfiBltVideoToVideo: {
    BOOLEAN Shadow = UseWindowsFramebuffer();
    UINTN PixelBytes = Shadow ? 4 : mBytesPerPixel;
    /* Copy backwards for overlapping moves, just like memmove. */
    for (Row = 0; Row < Height; ++Row) {
      UINTN R = (DestinationY > SourceY) ? Height - 1 - Row : Row;
      for (Col = 0; Col < Width; ++Col) {
        UINTN C = (DestinationY == SourceY && DestinationX > SourceX)
                    ? Width - 1 - Col : Col;
        UINT8 *Dst = Shadow ? WindowsPixel(DestinationX + C, DestinationY + R)
                            : PhysicalPixel(DestinationX + C, DestinationY + R);
        CONST UINT8 *Src = Shadow ? WindowsPixel(SourceX + C, SourceY + R)
                                  : PhysicalPixel(SourceX + C, SourceY + R);
        CopyMem(Dst, Src, PixelBytes);
      }
    }
    FlushRect(DestinationX, DestinationY, Width, Height);
    break;
  }

  default:
    gBS->RestoreTPL(OldTpl);
    return EFI_INVALID_PARAMETER;
  }
  gBS->RestoreTPL(OldTpl);
  return EFI_SUCCESS;
}

STATIC VOID ComposePanelLog(UINTN FirstRow, BOOLEAN Visible) {
  CONST UINT8 *Src = mShadowBgrx + FirstRow * mStride * 4;
  UINT8 *Dst = mPixels + FirstRow * mStride * 3;
  UINTN Y, X;
  for (Y = FirstRow; Y < mHeight; ++Y) {
    UINTN Line = (Y - FirstRow) / 12;
    UINTN FontRow = (Y - FirstRow) % 12;
    CONST CHAR8 *Text = Visible ? mPanelLog->PanelText[
      (mPanelLog->PanelRow + 1 + Line) % J250F_PANEL_LOG_LINES] : NULL;
    for (X = 0; X < mStride; ++X, Src += 4, Dst += 3) {
      UINT8 Ch = (Text != NULL && X < mWidth && X / 6 < J250F_PANEL_LOG_COLUMNS)
        ? (UINT8)Text[X / 6] : 0;
      BOOLEAN Ink = Ch >= 32 && Ch < 127 && X % 6 < 5 &&
        ((font5x12[(Ch - 32) * 2 + FontRow / 6] >> ((FontRow % 6) * 5 + X % 6)) & 1);
      if (Ink) {
        Dst[0] = Dst[1] = Dst[2] = 255;
      } else {
        UINTN Shift = Visible ? 1 : 0;
        Dst[0] = Src[0] >> Shift;
        Dst[1] = Src[1] >> Shift;
        Dst[2] = Src[2] >> Shift;
      }
    }
  }
}

STATIC BOOLEAN mPhoneBlank;
STATIC VOID EFIAPI ShadowSyncCallback(IN EFI_EVENT Event, IN VOID *Context) {
  UINTN Total, I;
  UINTN FirstLogRow = mHeight;
  UINT8 *Src, *Snap, *Dst;
  BOOLEAN Changed = FALSE;
  BOOLEAN LogPixelsChanged = FALSE;
  BOOLEAN LogVisible;
  (VOID)Event;
  (VOID)Context;
  if (mPhoneBlank || !mShadowActive || !J250DisplayFirmwareDrawingAllowed()) return;
  LogVisible = mPanelLog != NULL && mPanelLog->SuppressPanel &&
               mHeight >= 12 * J250F_PANEL_LOG_LINES;
  if (LogVisible || mPanelWasVisible) {
    FirstLogRow = mHeight - 12 * J250F_PANEL_LOG_LINES;
  }
  /* Only pixels that the OS loader changed in the 32-bit buffer are copied to
     the panel, so console output drawn straight to the panel is never erased. */
  Total = mStride * mHeight;
  Src = mShadowBgrx;
  Snap = mShadowSnap;
  Dst = mPixels;
  for (I = 0; I < Total; ++I) {
    if (mShadowRepaint || Src[0] != Snap[0] || Src[1] != Snap[1] || Src[2] != Snap[2]) {
      if (I < FirstLogRow * mStride) {
        Dst[0] = Src[0]; /* B */
        Dst[1] = Src[1]; /* G */
        Dst[2] = Src[2]; /* R */
      } else {
        LogPixelsChanged = TRUE;
      }
      Snap[0] = Src[0];
      Snap[1] = Src[1];
      Snap[2] = Src[2];
      Changed = TRUE;
    }
    Src += 4;
    Snap += 4;
    Dst += 3;
  }
  mShadowRepaint = FALSE;
  if (LogVisible != mPanelWasVisible || LogPixelsChanged ||
      (LogVisible && mPanelRevision != mPanelLog->PanelRevision)) {
    ComposePanelLog(FirstLogRow, LogVisible);
    mPanelWasVisible = LogVisible;
    if (LogVisible) mPanelRevision = mPanelLog->PanelRevision;
    Changed = TRUE;
  }
  if (Changed) WriteBackInvalidateDataCacheRange(mPixels, mFramebufferBytes);
}

/* MobileStartup ARM32 reads SetState at offset four. Keep panel rails
   under aboot control and blank only the inherited BGR888 scanout. */
typedef struct {
  UINT32 Revision;
  EFI_STATUS (EFIAPI *SetState)(VOID *, UINT32);
} PHONE_DISPLAY_POWER;
STATIC EFI_GUID mPowerGuid = {0xf352021d,0x9593,0x4432,{0xbf,0x04,0x67,0xb9,0xf3,0xb7,0x60,0x08}};
STATIC EFI_GUID mActiveGuid = EFI_EDID_ACTIVE_PROTOCOL_GUID;
STATIC EFI_EDID_ACTIVE_PROTOCOL mPanelEdid = {0, NULL}; // Fixed panel, no EDID.
STATIC EFI_STATUS EFIAPI PhoneSetState(VOID *This, UINT32 State) {
  EFI_TPL Old;
  if (This == NULL || (State != 1 && State != 2)) return EFI_INVALID_PARAMETER;
  if (!mShadowActive || !J250DisplayFirmwareDrawingAllowed()) return EFI_NOT_READY;
  Old = gBS->RaiseTPL(TPL_NOTIFY);
  mPhoneBlank = State == 1;
  if (mPhoneBlank) {
    ZeroMem(mPixels, mStride * mHeight * 3);
    WriteBackInvalidateDataCacheRange(mPixels, mStride * mHeight * 3);
  } else {
    mShadowRepaint = TRUE;
    ShadowSyncCallback(NULL, NULL);
  }
  gBS->RestoreTPL(Old);
  return EFI_SUCCESS;
}
STATIC PHONE_DISPLAY_POWER mPhonePower = {0x10000, PhoneSetState};

STATIC VOID EFIAPI ShadowEbsCallback(IN EFI_EVENT Event, IN VOID *Context) {
  volatile J250F_FRAME_MARKER *Marker = (VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS;
  volatile J250_DISPLAY_HANDOFF *Handoff =
    (VOID *)(UINTN)J250_DISPLAY_HANDOFF_ADDRESS;
  J250_DISPLAY_HANDOFF Snapshot;
  volatile J250_GPU_HANDOFF *Gpu=(VOID *)(UINTN)J250_GPU_HANDOFF_ADDRESS;

  /* ExitBootServices may be signalled again following a retry. Never touch
     scanout or republish sequence fields after ownership became visible. */
  if (!J250DisplayFirmwareDrawingAllowed()) return;

  if (mPhoneBlank) { mPhoneBlank = FALSE; mShadowRepaint = TRUE; }
  ShadowSyncCallback(Event, Context);
  mShadowActive = FALSE;
  if (mWindowsDisplayStarted && (UINTN)mShadowBgrx == J250F_SHADOW_BASE &&
      (UINTN)mPixels == J250F_PANEL_BASE) {
    Marker->Crc = CalculateCrc32(mShadowBgrx, mMode.FrameBufferSize);
    MemoryFence();
    Marker->Magic = EFI_ERROR(J250fStartWindowsScanout())
      ? J250F_FRAME_MARKER_MAGIC : J250F_FRAME_DIRECT_MAGIC;
    WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS, sizeof(*Marker));
  }
  ZeroMem(&Snapshot, sizeof(Snapshot));
  Snapshot.Version = J250_DISPLAY_VERSION;
  Snapshot.Size = sizeof(Snapshot);
  Snapshot.GopAddress = (UINT32)mMode.FrameBufferBase;
  Snapshot.GopPitch = (UINT32)mInfo.PixelsPerScanLine * 4U;
  Snapshot.Owner = J250_DISPLAY_OWNER_FIRMWARE;
  Snapshot.Flags = J250_DISPLAY_FLAG_EBS_DONE;
  /* Describe only the actual inherited video-mode source, after the optional
     direct32 transition. No guessed framebuffer or mode is advertised. */
  if (mWindowsDisplayStarted && (UINTN)mShadowBgrx == J250F_SHADOW_BASE &&
      !EFI_ERROR(J250fDescribeWindowsScanout(&Snapshot))) {
    Snapshot.Flags |= J250_DISPLAY_FLAG_LIVE_VALID | J250_DISPLAY_FLAG_VIDEO_MODE;
  }
  CopyMem((VOID *)Handoff, &Snapshot, sizeof(Snapshot));
  MemoryFence();
  Handoff->Signature = J250_DISPLAY_SIGNATURE;
  MemoryFence();
  /* Freeze the GPU preparation record only after the actual scanout has
     been selected. A power/SCM failure never advertises GPU readiness. */
  if (Gpu->Signature==J250_GPU_HANDOFF_SIGNATURE &&
      Gpu->Version==J250_GPU_HANDOFF_VERSION &&
      Gpu->Size==J250_GPU_HANDOFF_SIZE && Gpu->LastStatus==0 &&
      Gpu->Flags==(J250_GPU_READY_MASK&~J250_GPU_FLAG_EBS) &&
      (Snapshot.Flags&J250_DISPLAY_FLAG_LIVE_VALID)!=0) {
    Gpu->FramebufferAddress=Snapshot.FramebufferAddress;
    Gpu->FramebufferBytes=Snapshot.FramebufferBytes;
    Gpu->FramebufferPitch=Snapshot.Pitch;
    Gpu->PixelFormat=Snapshot.PixelFormat;
    MemoryFence();
    Gpu->Flags|=J250_GPU_FLAG_EBS;
    MemoryFence();
  }
}

STATIC VOID EFIAPI RefreshShadow(VOID) {
  if (!J250DisplayFirmwareDrawingAllowed()) return;
  EFI_TPL Previous = gBS->RaiseTPL(TPL_NOTIFY);
  ShadowSyncCallback(NULL, NULL);
  gBS->RestoreTPL(Previous);
}

STATIC VOID EFIAPI BeginWindowsDisplay(VOID) {
  if (!J250DisplayFirmwareDrawingAllowed()) return;
  EFI_TPL Previous = gBS->RaiseTPL(TPL_NOTIFY);
  if (UseWindowsFramebuffer()) {
    mWindowsDisplayStarted = TRUE;
    /* Discard the original firmware console image before Windows draws. */
    ZeroMem(mShadowBgrx, mMode.FrameBufferSize);
    mShadowRepaint = TRUE;
    ShadowSyncCallback(NULL, NULL);
  }
  gBS->RestoreTPL(Previous);
}

STATIC CONST UINT8 *EFIAPI GetPreviousFrame(VOID) {
  return mPreviousFrame;
}

STATIC J250F_DISPLAY_SYNC_PROTOCOL mDisplaySync = {
  RefreshShadow, BeginWindowsDisplay, GetPreviousFrame
};

STATIC VOID CapturePreviousFrame(IN CONST UINT8 *Pixels, IN UINTN Bytes) {
  volatile J250F_FRAME_MARKER *Marker = (VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS;
  UINT32 Magic = Marker->Magic;
  UINT32 Crc = Marker->Crc;
  UINTN Row, Column;
  UINTN PackedBytes = J250F_FRAME_ROW_BYTES * J250F_SHADOW_HEIGHT;

  Marker->Magic = 0;
  WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS, sizeof(*Marker));
  if (Magic != J250F_FRAME_MARKER_MAGIC && Magic != J250F_FRAME_DIRECT_MAGIC) {
    DEBUG((DEBUG_WARN, "[WINDOWS FRAME] previous handoff marker unavailable\n"));
    return;
  }
  if (Crc == CalculateCrc32((VOID *)Pixels, Bytes)) {
    DEBUG((DEBUG_WARN, "[WINDOWS FRAME] pixels unchanged after firmware handoff\n"));
    return;
  }

  if (EFI_ERROR(gBS->AllocatePool(EfiBootServicesData, PackedBytes, (VOID **)&mPreviousFrame)))
    return;
  ZeroMem(mPreviousFrame, PackedBytes);
  for (Row = 0; Row < J250F_SHADOW_HEIGHT; ++Row) {
    for (Column = 0; Column < J250F_SHADOW_WIDTH; ++Column, Pixels += 4) {
      /* Retain bright text from the stop screen at the original resolution. */
      if (Pixels[0] >= 180 && Pixels[1] >= 180 && Pixels[2] >= 180)
        mPreviousFrame[Row * J250F_FRAME_ROW_BYTES + Column / 8] |= (UINT8)(0x80U >> (Column % 8));
    }
  }
}

EFI_STATUS EFIAPI
J250fGopPublish(IN EFI_HANDLE ImageHandle,
                 IN EFI_SYSTEM_TABLE *SystemTable)
{
  UINT64 Address = FixedPcdGet64(PcdMipiFrameBufferAddress);
  UINT32 Bpp = FixedPcdGet32(PcdMipiFrameBufferPixelBpp);
  EFI_GRAPHICS_OUTPUT_PROTOCOL *ExistingGop = NULL;
  UINTN Bytes;
  EFI_STATUS Status;

  (VOID)ImageHandle;
  (VOID)SystemTable;

  /* The standalone GOP DXE and the eMMC recovery path both use this core.
     Never install a duplicate GOP on a phone where the first DXE succeeded. */
  Status = gBS->LocateProtocol(
    &gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&ExistingGop);
  if (!EFI_ERROR(Status) && ExistingGop != NULL) {
    DEBUG((DEBUG_WARN, "J250F GOP: already present, skipping duplicate\n"));
    return EFI_SUCCESS;
  }

  mWidth = FixedPcdGet32(PcdMipiFrameBufferWidth);
  mHeight = FixedPcdGet32(PcdMipiFrameBufferHeight);
  mStride = FixedPcdGet32(PcdMipiFrameBufferPixelsPerScanLine);
  if (mStride == 0)
    mStride = mWidth;

  if (mWidth == 0 || mHeight == 0 || mWidth > 4096 ||
      mHeight > 4096 || mStride < mWidth || mStride > 4096 ||
      (Bpp != 24 && Bpp != 32))
    return EFI_UNSUPPORTED;

  Bytes = Bpp / 8;
  mFramebufferBytes = mStride * mHeight * Bytes;
  if (Address < J250F_FB_REGION_BASE ||
      Address - J250F_FB_REGION_BASE > J250F_FB_REGION_SIZE ||
      mFramebufferBytes > J250F_FB_REGION_SIZE ||
      Address - J250F_FB_REGION_BASE >
        J250F_FB_REGION_SIZE - mFramebufferBytes)
    return EFI_DEVICE_ERROR;

  /* Native 32-bit scanout must have a word-aligned physical buffer. */
  if (Bpp == 32 && ((Address & 3u) != 0))
    return EFI_UNSUPPORTED;

  mPixels = (UINT8 *)(UINTN)Address;
  mBytesPerPixel = Bytes;
  ZeroMem(&mInfo, sizeof(mInfo));
  mInfo.Version = 0;
  mInfo.HorizontalResolution = (UINT32)mWidth;
  mInfo.VerticalResolution = (UINT32)mHeight;
  mInfo.PixelsPerScanLine = (UINT32)mStride;

  if (Bpp == 24) {
    EFI_PHYSICAL_ADDRESS BgrxRam = 0;
    UINTN BgrxBytes = mStride * mHeight * 4;
    if (mWidth == J250F_SHADOW_WIDTH && mHeight == J250F_SHADOW_HEIGHT &&
        mStride == J250F_SHADOW_WIDTH) {
      BgrxRam = J250F_SHADOW_BASE;
      CapturePreviousFrame((CONST UINT8 *)(UINTN)BgrxRam, BgrxBytes);
    } else if (EFI_ERROR(gBS->AllocatePages(AllocateAnyPages, EfiReservedMemoryType,
                                            EFI_SIZE_TO_PAGES(BgrxBytes), &BgrxRam))) {
      BgrxRam = 0;
    }
    if (BgrxRam != 0) {
      UINTN Total = mStride * mHeight, I;
      UINT8 *Src = mPixels;
      UINT8 *Dst = (UINT8 *)(UINTN)BgrxRam;
      EFI_PHYSICAL_ADDRESS SnapRam = 0;
      mShadowBgrx = Dst;
      for (I = 0; I < Total; ++I) {
        Dst[0] = Src[0]; /* B */
        Dst[1] = Src[1]; /* G */
        Dst[2] = Src[2]; /* R */
        Dst[3] = 0;
        Src += 3;
        Dst += 4;
      }
      if (!EFI_ERROR(gBS->AllocatePages(AllocateAnyPages, EfiBootServicesData,
                                        EFI_SIZE_TO_PAGES(BgrxBytes), &SnapRam)) &&
          SnapRam != 0) {
        mShadowSnap = (UINT8 *)(UINTN)SnapRam;
        CopyMem(mShadowSnap, mShadowBgrx, BgrxBytes);
      }
      mInfo.PixelFormat = PixelBlueGreenRedReserved8BitPerColor;
      mMode.FrameBufferBase = BgrxRam;
      mMode.FrameBufferSize = BgrxBytes;
    } else {
      mInfo.PixelFormat = PixelBltOnly;
      mMode.FrameBufferBase = 0;
      mMode.FrameBufferSize = 0;
    }
  } else {
    mInfo.PixelFormat = mNativeBgrx
      ? PixelBlueGreenRedReserved8BitPerColor
      : PixelRedGreenBlueReserved8BitPerColor;
    mMode.FrameBufferBase = Address;
    mMode.FrameBufferSize = mFramebufferBytes;
  }

  if ((UINTN)mShadowBgrx != J250F_SHADOW_BASE || (UINTN)mPixels != J250F_PANEL_BASE) {
    volatile J250F_FRAME_MARKER *Marker = (VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS;
    Marker->Magic = 0;
    WriteBackInvalidateDataCacheRange((VOID *)(UINTN)J250F_FRAME_MARKER_ADDRESS, sizeof(*Marker));
  }

  mMode.MaxMode = 1;
  mMode.Mode = 0;
  mMode.Info = &mInfo;
  mMode.SizeOfInfo = sizeof(mInfo);

  /*
    CoreInstallMultipleProtocolInterfaces() refuses to install a DevicePath
    that already exists (EFI_ALREADY_STARTED) and never reaches the later
    GOP entry. That is the exact failure observed on the J250F.
    Install GOP FIRST and separately. A DevicePath collision can no longer
    block or roll back the GraphicsOutput protocol.
  */
  Status = gBS->InstallProtocolInterface(
    &mHandle, &gEfiGraphicsOutputProtocolGuid, EFI_NATIVE_INTERFACE, &mGop);
  if (EFI_ERROR(Status)) {
    DEBUG((DEBUG_ERROR, "J250F GOP: InstallProtocolInterface(GOP)=%r\n", Status));
    return Status;
  }

  if (mShadowSnap != NULL &&
      !EFI_ERROR(gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, ShadowEbsCallback,
                                    NULL, &gEfiEventExitBootServicesGuid, &mShadowEbs))) {
    EFI_GUID LogGuid = J250F_TEXT_LOG_GUID;
    VOID *Hob = GetFirstGuidHob(&LogGuid);
    if (Hob != NULL && GET_GUID_HOB_DATA_SIZE(Hob) == sizeof(*mPanelLog)) {
      J250F_TEXT_LOG *Log = GET_GUID_HOB_DATA(Hob);
      if (Log->Magic == J250F_TEXT_LOG_MAGIC) mPanelLog = Log;
    }
    mShadowActive = TRUE;
    (VOID)gBS->InstallProtocolInterface(&mHandle, &mActiveGuid, EFI_NATIVE_INTERFACE, &mPanelEdid);
    (VOID)gBS->InstallProtocolInterface(&mHandle, &mPowerGuid, EFI_NATIVE_INTERFACE, &mPhonePower);
    (VOID)gBS->InstallProtocolInterface(&mHandle, &gJ250fDisplaySyncProtocolGuid,
                                        EFI_NATIVE_INTERFACE, &mDisplaySync);
    if (!EFI_ERROR(gBS->CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_NOTIFY,
                                    ShadowSyncCallback, NULL, &mShadowTimer)) &&
        EFI_ERROR(gBS->SetTimer(mShadowTimer, TimerPeriodic, 1000000))) {
      (VOID)gBS->CloseEvent(mShadowTimer);
    }
  }

  /* Use a J250F-specific Vendor DevicePath GUID, not the generic GOP GUID.
     This is separate so a failed path installation leaves GOP functional. */
  {
    EFI_STATUS PathStatus = gBS->InstallProtocolInterface(
      &mHandle, &gEfiDevicePathProtocolGuid, EFI_NATIVE_INTERFACE,
      &mDevicePath);
    DEBUG((DEBUG_WARN,
      "J250F GOP: GOP=Success Path=%r handle=%p %ux%u BPP=%u fmt=%u fb=0x%Lx\n",
      PathStatus, mHandle, (UINT32)mWidth, (UINT32)mHeight, Bpp,
      (UINT32)mInfo.PixelFormat, Address));
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
J250fGopEntry(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  return J250fGopPublish(ImageHandle, SystemTable);
}
