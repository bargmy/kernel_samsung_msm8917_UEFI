/** @file
  Scan out the reserved Windows BGRX framebuffer on the inherited J250F panel.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Protocol/J250fFrameBuffer.h>
#include <Protocol/J250fDisplayHandoff.h>

#define J250F_MDP_BASE        0x01A00000U
#define J250F_SRC_SIZE       0x000U
#define J250F_SRC_IMG_SIZE   0x004U
#define J250F_SRC_XY         0x008U
#define J250F_OUT_SIZE       0x00CU
#define J250F_OUT_XY         0x010U
#define J250F_SRC_ADDR       0x014U
#define J250F_SRC_YSTRIDE    0x024U
#define J250F_SRC_FORMAT     0x030U
#define J250F_SRC_UNPACK     0x034U
#define J250F_SRC_OP_MODE    0x038U
#define J250F_CTL_TOP        0x014U
#define J250F_CTL_FLUSH      0x018U

/* Tightly packed, interleaved BGRX8888, with source alpha disabled. */
#define J250F_MDP_BGRX_FORMAT 0x000236FFU
#define J250F_MDP_BGRX_UNPACK 0x03020001U
#define J250F_MDP_BGR_UNPACK  0x00020001U
/* msm8917 mdss_mdp_hwio.h: compression, flip and deinterlace change how a
   linear CPU-rendered source is consumed. Inherited color correction stays. */
#define J250F_UNSUPPORTED_OPS ((1U << 0) | (1U << 13) | (1U << 14) | \
                               (1U << 22) | (1U << 23))

typedef struct {
  UINT32 PipeOffset;
  UINT32 FlushBit;
  UINT32 StageShift;
} J250F_MDP_PIPE;

STATIC CONST J250F_MDP_PIPE mPipes[] = {
  { 0x05000U,  0U,  0U }, /* VIG0 */
  { 0x15000U,  3U,  9U }, /* RGB0 */
  { 0x17000U,  4U, 12U }, /* RGB1 */
  { 0x25000U, 11U, 18U }  /* DMA0 */
};

STATIC CONST UINT32 mCtlOffsets[] = { 0x2000U, 0x2200U, 0x2400U };

STATIC BOOLEAN
J250fLinearSourceGeometryMatches(UINT32 Base)
{
  UINT32 Size = (J250F_SHADOW_HEIGHT << 16) | J250F_SHADOW_WIDTH;
  return MmioRead32(Base + J250F_SRC_SIZE) == Size &&
         MmioRead32(Base + J250F_SRC_IMG_SIZE) == Size &&
         MmioRead32(Base + J250F_SRC_XY) == 0 &&
         MmioRead32(Base + J250F_OUT_SIZE) == Size &&
         MmioRead32(Base + J250F_OUT_XY) == 0;
}

EFI_STATUS EFIAPI
J250fStartWindowsScanout(VOID)
{
  UINTN Index;
  UINT32 PipeBase = 0;
  UINT32 CtlBase = 0;
  UINT32 FlushBit = 0;
  UINT32 StageShift = 0;
  UINT32 OldStride = 0;
  UINT32 OldFormat = 0;
  UINT32 OldUnpack = 0;
  UINT32 NewStride;

  if (!J250DisplayFirmwareDrawingAllowed())
    return EFI_NOT_READY;

  /* Find the inherited packed BGR888 source before touching any register. */
  for (Index = 0; Index < ARRAY_SIZE(mPipes); ++Index) {
    UINT32 Base = J250F_MDP_BASE + mPipes[Index].PipeOffset;
    UINT32 Stride, Format, Unpack;
    if (MmioRead32(Base + J250F_SRC_ADDR) != J250F_PANEL_BASE ||
        !J250fLinearSourceGeometryMatches(Base))
      continue;

    Stride = MmioRead32(Base + J250F_SRC_YSTRIDE);
    Format = MmioRead32(Base + J250F_SRC_FORMAT);
    Unpack = MmioRead32(Base + J250F_SRC_UNPACK);
    if ((Stride & 0xFFFFU) != J250F_SHADOW_WIDTH * 3U ||
        Format != 0x0002243FU || Unpack != J250F_MDP_BGR_UNPACK ||
        (MmioRead32(Base + J250F_SRC_OP_MODE) & J250F_UNSUPPORTED_OPS) != 0)
      continue;

    if (PipeBase != 0)
      return EFI_UNSUPPORTED;
    PipeBase = Base;
    FlushBit = mPipes[Index].FlushBit;
    StageShift = mPipes[Index].StageShift;
    OldStride = Stride;
    OldFormat = Format;
    OldUnpack = Unpack;
  }
  if (PipeBase == 0)
    return EFI_NOT_FOUND;

  /* Match the video-mode controller driving that pipe. */
  for (Index = 0; Index < ARRAY_SIZE(mCtlOffsets); ++Index) {
    UINT32 Base = J250F_MDP_BASE + mCtlOffsets[Index];
    UINT32 Layers = MmioRead32(Base) | MmioRead32(Base + 4U);
    if ((MmioRead32(Base + J250F_CTL_TOP) & BIT17) != 0 ||
        ((Layers >> StageShift) & 7U) == 0)
      continue;

    if (CtlBase != 0)
      return EFI_UNSUPPORTED;
    CtlBase = Base;
  }
  if (CtlBase == 0)
    return EFI_NOT_FOUND;

  NewStride = (OldStride & 0xFFFF0000U) | (J250F_SHADOW_WIDTH * 4U);
  WriteBackDataCacheRange((VOID *)(UINTN)J250F_SHADOW_BASE,
                          J250F_SHADOW_WIDTH * J250F_SHADOW_HEIGHT * 4U);
  MmioWrite32(PipeBase + J250F_SRC_ADDR, J250F_SHADOW_BASE);
  MmioWrite32(PipeBase + J250F_SRC_YSTRIDE, NewStride);
  MmioWrite32(PipeBase + J250F_SRC_UNPACK, J250F_MDP_BGRX_UNPACK);
  MmioWrite32(PipeBase + J250F_SRC_FORMAT, J250F_MDP_BGRX_FORMAT);
  MemoryFence();

  if (MmioRead32(PipeBase + J250F_SRC_ADDR) != J250F_SHADOW_BASE ||
      MmioRead32(PipeBase + J250F_SRC_YSTRIDE) != NewStride ||
      MmioRead32(PipeBase + J250F_SRC_FORMAT) != J250F_MDP_BGRX_FORMAT ||
      MmioRead32(PipeBase + J250F_SRC_UNPACK) != J250F_MDP_BGRX_UNPACK) {
    MmioWrite32(PipeBase + J250F_SRC_ADDR, J250F_PANEL_BASE);
    MmioWrite32(PipeBase + J250F_SRC_YSTRIDE, OldStride);
    MmioWrite32(PipeBase + J250F_SRC_UNPACK, OldUnpack);
    MmioWrite32(PipeBase + J250F_SRC_FORMAT, OldFormat);
    MemoryFence();
    MmioWrite32(CtlBase + J250F_CTL_FLUSH, 1U << FlushBit);
    MemoryFence();
    return EFI_DEVICE_ERROR;
  }

  MmioWrite32(CtlBase + J250F_CTL_FLUSH, 1U << FlushBit);
  MemoryFence();
  return EFI_SUCCESS;
}

/* Read back the live source. This does not assume that the direct32 switch
   succeeded and performs no register writes. The first implementation only
   supports one inherited, linear, unscaled video-mode source. */
EFI_STATUS EFIAPI
J250fDescribeWindowsScanout(OUT J250_DISPLAY_HANDOFF *Handoff)
{
  UINTN Index;
  UINT32 PipeOffset = 0;
  UINT32 CtlOffset = 0;
  UINT32 StageShift = 0;
  UINT32 Address = 0;
  UINT32 Pitch = 0;
  UINT32 Format = 0;
  UINT32 Unpack = 0;
  UINT32 OpMode = 0;
  UINT32 PixelFormat = 0;

  if (Handoff == NULL)
    return EFI_INVALID_PARAMETER;
  for (Index = 0; Index < ARRAY_SIZE(mPipes); ++Index) {
    UINT32 Base = J250F_MDP_BASE + mPipes[Index].PipeOffset;
    UINT32 CandidateAddress = MmioRead32(Base + J250F_SRC_ADDR);
    UINT32 CandidatePitch = MmioRead32(Base + J250F_SRC_YSTRIDE) & 0xFFFFU;
    UINT32 CandidateFormat = MmioRead32(Base + J250F_SRC_FORMAT);
    UINT32 CandidateUnpack = MmioRead32(Base + J250F_SRC_UNPACK);
    UINT32 CandidateOpMode = MmioRead32(Base + J250F_SRC_OP_MODE);
    UINT32 CandidatePixelFormat;

    if (!J250fLinearSourceGeometryMatches(Base) ||
        (CandidateOpMode & J250F_UNSUPPORTED_OPS) != 0)
      continue;
    if (CandidateAddress == J250F_PANEL_BASE &&
        CandidatePitch == J250F_SHADOW_WIDTH * 3U &&
        CandidateFormat == 0x0002243FU && CandidateUnpack == J250F_MDP_BGR_UNPACK) {
      CandidatePixelFormat = J250_DISPLAY_FORMAT_BGR888;
    } else if (CandidateAddress == J250F_SHADOW_BASE &&
               CandidatePitch == J250F_SHADOW_WIDTH * 4U &&
               CandidateFormat == J250F_MDP_BGRX_FORMAT &&
               CandidateUnpack == J250F_MDP_BGRX_UNPACK) {
      CandidatePixelFormat = J250_DISPLAY_FORMAT_BGRX8888;
    } else {
      continue;
    }
    if (PipeOffset != 0)
      return EFI_UNSUPPORTED;
    PipeOffset = mPipes[Index].PipeOffset;
    StageShift = mPipes[Index].StageShift;
    Address = CandidateAddress;
    Pitch = CandidatePitch;
    Format = CandidateFormat;
    Unpack = CandidateUnpack;
    OpMode = CandidateOpMode;
    PixelFormat = CandidatePixelFormat;
  }
  if (PipeOffset == 0)
    return EFI_NOT_FOUND;
  for (Index = 0; Index < ARRAY_SIZE(mCtlOffsets); ++Index) {
    UINT32 Base = J250F_MDP_BASE + mCtlOffsets[Index];
    UINT32 Layers = MmioRead32(Base) | MmioRead32(Base + 4U);
    if ((MmioRead32(Base + J250F_CTL_TOP) & BIT17) != 0 ||
        ((Layers >> StageShift) & 7U) == 0)
      continue;
    if (CtlOffset != 0)
      return EFI_UNSUPPORTED;
    CtlOffset = mCtlOffsets[Index];
  }
  if (CtlOffset == 0)
    return EFI_NOT_FOUND;

  Handoff->Width = J250F_SHADOW_WIDTH;
  Handoff->Height = J250F_SHADOW_HEIGHT;
  Handoff->Pitch = Pitch;
  Handoff->PixelFormat = PixelFormat;
  Handoff->FramebufferAddress = Address;
  Handoff->FramebufferBytes = Pitch * J250F_SHADOW_HEIGHT;
  Handoff->MdpAddress = J250F_MDP_BASE;
  Handoff->PipeOffset = PipeOffset;
  Handoff->CtlOffset = CtlOffset;
  Handoff->SourceFormat = Format;
  Handoff->SourceUnpack = Unpack;
  Handoff->SourceOpMode = OpMode;
  if (PixelFormat == J250_DISPLAY_FORMAT_BGRX8888)
    Handoff->Flags |= J250_DISPLAY_FLAG_DIRECT32;
  return EFI_SUCCESS;
}
