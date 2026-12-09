/** @file
  J250F RAM crash log + on-screen stage markers (header-only, no libraries).

  A 1 MiB reserved, write-through DRAM region at 0xA7F00000 survives watchdog
  and warm resets. Layout: [0x00000..0x7FFFF] current boot, [0x80000..0xFFFFF]
  previous boot (copied by J250fRamLogInit, excluding the last 4 KiB used
  for runtime breadcrumbs). Each half starts with a 16 byte
  header {Magic, Head, Seq, ExitState} followed by ASCII text.
  Nothing here touches eMMC.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef J250F_RAM_LOG_H_
#define J250F_RAM_LOG_H_

#include <Uefi.h>

#ifndef J250F_RAMLOG_BASE
#define J250F_RAMLOG_BASE   0xA7F00000u
#endif
#define J250F_RAMLOG_HALF   0x00080000u
#define J250F_RAMLOG_HDR    16u
#define J250F_RAMLOG_MAGIC  0x4A4C4F47u

#define J250F_EXIT_ENTERED      1u
#define J250F_EXIT_USB_ENTERED  2u
#define J250F_EXIT_USB_STOPPED  3u
#define J250F_EXIT_USB_FAILED   4u
#define J250F_EXIT_RETURNED     5u
#define J250F_EXIT_FAILED       6u

static inline void J250fRamLogExitState(UINT32 State)
{
  volatile UINT32 *Header = (volatile UINT32 *)(UINTN)J250F_RAMLOG_BASE;
  if (Header[0] == J250F_RAMLOG_MAGIC) Header[3] = State;
}

static inline UINT32 J250fRamLogPreviousExitState(void)
{
  volatile UINT32 *Header = (volatile UINT32 *)(UINTN)(J250F_RAMLOG_BASE + J250F_RAMLOG_HALF);
  return Header[0] == J250F_RAMLOG_MAGIC ? Header[3] : 0;
}

/* Inherited Samsung 540x960 packed RGB888 panel buffer. */
#define J250F_RAMLOG_FB     0xA800035Au
#define J250F_RAMLOG_FB_W   540u
#define J250F_RAMLOG_FB_H   960u

/* Call once, as early as possible, from exactly one module. */
static inline void J250fRamLogInit(void)
{
  volatile UINT32 *Cur = (volatile UINT32 *)(UINTN)J250F_RAMLOG_BASE;
  volatile UINT8  *C   = (volatile UINT8 *)(UINTN)J250F_RAMLOG_BASE;
  volatile UINT8  *P   = C + J250F_RAMLOG_HALF;
  UINT32 Seq = 0, I, Used;

  if (Cur[0] == J250F_RAMLOG_MAGIC &&
      Cur[1] > 0 && Cur[1] <= J250F_RAMLOG_HALF - SIZE_4KB - J250F_RAMLOG_HDR) {
    /* Preserve the previous boot's log; keep the older copy if it was empty. */
    Seq  = Cur[2] + 1;
    Used = J250F_RAMLOG_HDR + Cur[1];
    for (I = 0; I < Used; I++) P[I] = C[I];
  } else if (Cur[0] == J250F_RAMLOG_MAGIC) {
    Seq = Cur[2] + 1;
  } else {
    for (I = 0; I < J250F_RAMLOG_HDR; I++) P[I] = 0;
  }
  Cur[0] = J250F_RAMLOG_MAGIC;
  Cur[1] = 0;
  Cur[2] = Seq;
  Cur[3] = 0;
}

static inline void J250fRamLogWrite(const CHAR8 *Text, UINTN Length)
{
  volatile UINT32 *H = (volatile UINT32 *)(UINTN)J250F_RAMLOG_BASE;
  volatile UINT8  *D = (volatile UINT8 *)(UINTN)J250F_RAMLOG_BASE +
                       J250F_RAMLOG_HDR;
  UINT32 Head;
  UINTN  I;

  if (Text == NULL || H[0] != J250F_RAMLOG_MAGIC) return;
  Head = H[1];
  for (I = 0; I < Length && Head < J250F_RAMLOG_HALF - SIZE_4KB - J250F_RAMLOG_HDR - 1;
       I++) {
    D[Head++] = (UINT8)Text[I];
  }
  H[1] = Head;
}

/* Draw a 20x20 square for Stage (0..19) at the bottom of the panel.
   Green = ok, red = failed. Direct write to the inherited framebuffer. */
static inline void J250fRamLogMarker(UINT32 Stage, BOOLEAN Ok)
{
  volatile UINT8 *Fb = (volatile UINT8 *)(UINTN)J250F_RAMLOG_FB;
  UINT32 X0 = 8u + (Stage % 20u) * 26u;
  UINT32 Y0 = J250F_RAMLOG_FB_H - 30u;
  UINT32 X, Y;

  for (Y = 0; Y < 20u; Y++) {
    for (X = 0; X < 20u; X++) {
      volatile UINT8 *Px = Fb + ((Y0 + Y) * J250F_RAMLOG_FB_W + X0 + X) * 3u;
      Px[0] = Ok ? 0x00 : 0xFF;   /* R */
      Px[1] = Ok ? 0xFF : 0x00;   /* G */
      Px[2] = 0x00;               /* B */
    }
  }
}

#endif
