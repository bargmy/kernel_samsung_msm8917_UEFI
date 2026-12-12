/** Freestanding CPU1 display ownership state machine.
    SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_DISPLAY_OWNERSHIP_H_
#define J250F_DISPLAY_OWNERSHIP_H_
#include <Protocol/J250fDisplayHandoff.h>

/* The caller supplies a full system barrier, not a compiler-only fence. */
static __inline void J250DisplayMonitorService(
  volatile J250_DISPLAY_HANDOFF *H, void (*Barrier)(void))
{
  unsigned int Sequence, Command;
  if (H->Signature != J250_DISPLAY_SIGNATURE ||
      H->Version != J250_DISPLAY_VERSION ||
      H->Size != J250_DISPLAY_DESCRIPTOR_BYTES)
    return;
  H->MonitorHeartbeat++;
  H->Flags |= J250_DISPLAY_FLAG_MONITOR;
  Sequence = H->RequestSequence;
  if (Sequence == 0U || Sequence == H->AckSequence)
    return;
  Barrier();
  Command = H->Command;
  Barrier();
  if (Sequence != H->RequestSequence)
    return;
  if ((H->Flags & J250_DISPLAY_FLAG_READY) != J250_DISPLAY_FLAG_READY) {
    H->Status = J250_DISPLAY_STATUS_NOT_READY;
  } else if (Command == J250_DISPLAY_COMMAND_ACQUIRE) {
    /* This routine is called between rows. Complete every previous pixel
       store before publishing ownership and, finally, the acknowledgement. */
    Barrier();
    H->Owner = J250_DISPLAY_OWNER_WINDOWS;
    H->Status = J250_DISPLAY_STATUS_OK;
  } else if (Command == J250_DISPLAY_COMMAND_RELEASE) {
    Barrier();
    H->Owner = J250_DISPLAY_OWNER_FIRMWARE;
    H->Status = J250_DISPLAY_STATUS_OK;
  } else {
    H->Status = J250_DISPLAY_STATUS_BAD_COMMAND;
  }
  Barrier();
  H->AckSequence = Sequence;
  Barrier();
}

static __inline int J250DisplayMonitorMayDraw(
  const volatile J250_DISPLAY_HANDOFF *H)
{
  /* Unknown versions never permit firmware to start drawing after a valid
     signature. Before EBS the old marker remains the secondary guard. */
  return H->Signature != J250_DISPLAY_SIGNATURE ||
    (H->Version == J250_DISPLAY_VERSION &&
     H->Size == J250_DISPLAY_DESCRIPTOR_BYTES &&
     H->Owner == J250_DISPLAY_OWNER_FIRMWARE);
}

static __inline int J250DisplayDebugRangeAllowed(
  const volatile J250_DISPLAY_HANDOFF *H,
  unsigned int Address, unsigned int Length, int Write)
{
  unsigned int Last;
  if (Length == 0U) return 1;
  if (Address > 0xFFFFFFFFU - (Length - 1U)) return 0;
  Last = Address + Length - 1U;
  if (H->Signature != J250_DISPLAY_SIGNATURE ||
      (H->Flags & J250_DISPLAY_FLAG_EBS_DONE) == 0U)
    return 1;
  /* Framebuffer reads remain available to the screenshot diagnostic; they
     may observe a partially updated frame but cannot replace OS pixels. */
  if (Write &&
      ((Address <= 0xA82FFFFFU && Last >= 0xA8000000U) ||
       (Address <= 0xA86FFFFFU && Last >= 0xA8500000U)))
    return 0;
  if (Write && Address < J250_DISPLAY_HANDOFF_ADDRESS + J250_DISPLAY_HANDOFF_BYTES &&
      Last >= J250_DISPLAY_HANDOFF_ADDRESS)
    return 0;
  if (Address <= 0x01AFFFFFU && Last >= 0x01A00000U &&
      (Write || H->Owner == J250_DISPLAY_OWNER_WINDOWS))
    return 0;
  /* GPU/SMMU register reads may have side effects. USB inspection must not
     race a Windows command stream, and writes stay blocked after EBS. */
  if (((Address<=0x01C0FFFFU && Last>=0x01C00000U) ||
       (Address<=0x01F0FFFFU && Last>=0x01F00000U)) &&
      (Write || H->Owner==J250_DISPLAY_OWNER_WINDOWS))
    return 0;
  if (Write && Address<=0xD8FFFFFFU && Last>=0xD8800000U)
    return 0;
  return 1;
}
#endif
