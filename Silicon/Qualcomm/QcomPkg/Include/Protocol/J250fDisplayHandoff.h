/** @file
  J250F display ownership ABI, shared by UEFI, CPU1 and the Windows miniport.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef J250F_DISPLAY_HANDOFF_H_
#define J250F_DISPLAY_HANDOFF_H_

/* The page lies inside Upper RAM Reserved, after the 16 KiB monitor window
   and before the SDCC command trace. UEFI and Windows map it noncacheable.
   No native pointers, bitfields, BOOLEAN or compiler-dependent packing. */
#define J250_DISPLAY_HANDOFF_ADDRESS 0xD800C000U
#define J250_DISPLAY_HANDOFF_BYTES   0x1000U
#define J250_DISPLAY_SIGNATURE      0x3144484AU /* "JHD1" */
#define J250_DISPLAY_VERSION        1U
#define J250_DISPLAY_DESCRIPTOR_BYTES 128U
#define J250_DISPLAY_ACPI_HID       "HNBD0001"

#define J250_DISPLAY_FLAG_LIVE_VALID  0x00000001U
#define J250_DISPLAY_FLAG_EBS_DONE    0x00000002U
#define J250_DISPLAY_FLAG_MONITOR     0x00000004U
#define J250_DISPLAY_FLAG_DIRECT32    0x00000008U
#define J250_DISPLAY_FLAG_VIDEO_MODE  0x00000010U
#define J250_DISPLAY_FLAG_READY (J250_DISPLAY_FLAG_LIVE_VALID | J250_DISPLAY_FLAG_EBS_DONE | J250_DISPLAY_FLAG_MONITOR | J250_DISPLAY_FLAG_VIDEO_MODE)

#define J250_DISPLAY_FORMAT_BGR888   1U
#define J250_DISPLAY_FORMAT_BGRX8888 2U
#define J250_DISPLAY_OWNER_FIRMWARE  1U
#define J250_DISPLAY_OWNER_WINDOWS   2U
#define J250_DISPLAY_COMMAND_ACQUIRE 1U
#define J250_DISPLAY_COMMAND_RELEASE 2U
#define J250_DISPLAY_STATUS_OK       0U
#define J250_DISPLAY_STATUS_NOT_READY 1U
#define J250_DISPLAY_STATUS_BAD_COMMAND 2U

/* Host publishes Command, a full memory barrier, then a NEW nonzero
   RequestSequence. CPU1 finishes its current scanline, DSBs all framebuffer
   stores, publishes Owner/Status, DSBs, then AckSequence. Host waits for
   exactly its sequence AND the requested Owner. No timeout ever gives
   ownership; a timeout must leave the framebuffer untouched. There is no
   automatic lease expiry, watchdog reclaim, or post-stop redraw.
   RELEASE is an explicit handback: the caller first stops its writes and
   DSBs, then waits for ACK before giving the original GOP buffer to Windows.
   Windows uses one serialized producer. RequestSequence wraps while skipping0.
   Snapshot fields through GopPitch are immutable after EBS_DONE. */
typedef struct {
  unsigned int Signature;          /* 0x00, published last at EBS */
  unsigned int Version;            /* 0x04 */
  unsigned int Size;               /* 0x08 */
  unsigned int Flags;              /* 0x0c */
  unsigned int Width;              /* 0x10 */
  unsigned int Height;             /* 0x14 */
  unsigned int Pitch;              /* 0x18, bytes */
  unsigned int PixelFormat;        /* 0x1c */
  unsigned int FramebufferAddress; /* 0x20, physical32 */
  unsigned int FramebufferBytes;   /* 0x24, Pitch * Height */
  unsigned int MdpAddress;         /* 0x28, diagnostic identity only */
  unsigned int PipeOffset;         /* 0x2c */
  unsigned int CtlOffset;          /* 0x30 */
  unsigned int SourceFormat;       /* 0x34, register snapshot */
  unsigned int SourceUnpack;       /* 0x38 */
  unsigned int SourceOpMode;       /* 0x3c */
  unsigned int GopAddress;         /* 0x40, original BGRX POST buffer */
  unsigned int GopPitch;           /* 0x44 */
  volatile unsigned int RequestSequence; /* 0x48, Windows writes */
  volatile unsigned int Command;         /* 0x4c, Windows writes */
  volatile unsigned int AckSequence;     /* 0x50, CPU1 writes */
  volatile unsigned int Owner;           /* 0x54, CPU1 writes */
  volatile unsigned int Status;          /* 0x58, CPU1 writes */
  volatile unsigned int MonitorHeartbeat;/* 0x5c, CPU1 writes */
  unsigned int Reserved[8];              /* 0x60..0x7f, zero */
} J250_DISPLAY_HANDOFF;

typedef char J250_DISPLAY_HANDOFF_SIZE_CHECK[
  sizeof(J250_DISPLAY_HANDOFF) == J250_DISPLAY_DESCRIPTOR_BYTES ? 1 : -1];

/* Firmware CPU0 never draws again after ExitBootServices, including an
   explicit RELEASE. Only CPU1 may resume the known fallback conversion.
   This header is also used before the MMU is enabled, so no library calls. */
static __inline int J250DisplayFirmwareDrawingAllowed(void)
{
  const volatile J250_DISPLAY_HANDOFF *H =
    (const volatile J250_DISPLAY_HANDOFF *)(unsigned long)J250_DISPLAY_HANDOFF_ADDRESS;
  return H->Signature != J250_DISPLAY_SIGNATURE ||
         (H->Flags & J250_DISPLAY_FLAG_EBS_DONE) == 0U;
}
#endif
