/** @file
  Scan out the reserved Windows BGRX framebuffer on the inherited J250F panel.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Protocol/J250fFrameBuffer.h>

#define J250F_MDP_BASE        0x01A00000U
#define J250F_SRC_SIZE       0x000U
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

  /* Find the inherited packed BGR888 source before touching any register. */
  for (Index = 0; Index < ARRAY_SIZE(mPipes); ++Index) {
    UINT32 Base = J250F_MDP_BASE + mPipes[Index].PipeOffset;
    UINT32 Stride, Format, Unpack;
    if (MmioRead32(Base + J250F_SRC_ADDR) != J250F_PANEL_BASE ||
        MmioRead32(Base + J250F_SRC_SIZE) !=
          ((J250F_SHADOW_HEIGHT << 16) | J250F_SHADOW_WIDTH))
      continue;

    Stride = MmioRead32(Base + J250F_SRC_YSTRIDE);
    Format = MmioRead32(Base + J250F_SRC_FORMAT);
    Unpack = MmioRead32(Base + J250F_SRC_UNPACK);
    if ((Stride & 0xFFFFU) != J250F_SHADOW_WIDTH * 3U ||
        Format != 0x0002243FU || Unpack != J250F_MDP_BGR_UNPACK ||
        (MmioRead32(Base + J250F_SRC_OP_MODE) & BIT0) != 0)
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
