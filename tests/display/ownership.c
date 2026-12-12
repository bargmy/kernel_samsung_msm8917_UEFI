/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <Protocol/J250fDisplayOwnership.h>

static J250_DISPLAY_HANDOFF h;
static unsigned barriers, pending_writes, mutation_barrier;
static void barrier(void)
{
  ++barriers;
  atomic_thread_fence(memory_order_seq_cst);
  pending_writes = 0;
  if (barriers == mutation_barrier) ++h.RequestSequence;
}
static void fresh(void)
{
  memset(&h, 0, sizeof h);
  h.Signature = J250_DISPLAY_SIGNATURE;
  h.Version = J250_DISPLAY_VERSION;
  h.Size = sizeof h;
  h.Flags = J250_DISPLAY_FLAG_READY & ~J250_DISPLAY_FLAG_MONITOR;
  h.Owner = J250_DISPLAY_OWNER_FIRMWARE;
  barriers = pending_writes = mutation_barrier = 0;
}
static void request(unsigned command, unsigned sequence)
{
  h.Command = command;
  atomic_thread_fence(memory_order_seq_cst);
  h.RequestSequence = sequence;
  J250DisplayMonitorService(&h, barrier);
}
int main(void)
{
  unsigned saved;
  assert(sizeof(h) == 128);
  assert(offsetof(J250_DISPLAY_HANDOFF, RequestSequence) == 0x48);
  assert(offsetof(J250_DISPLAY_HANDOFF, Owner) == 0x54);
  assert(offsetof(J250_DISPLAY_HANDOFF, Reserved) == 0x60);
  fresh();
  pending_writes = 1;
  request(J250_DISPLAY_COMMAND_ACQUIRE, 1);
  assert(h.AckSequence == 1 && h.Owner == J250_DISPLAY_OWNER_WINDOWS);
  assert(h.Status == J250_DISPLAY_STATUS_OK && !pending_writes && barriers >= 4);
  assert(!J250DisplayMonitorMayDraw(&h));
  saved = h.MonitorHeartbeat;
  for (unsigned i = 0; i < 20000; ++i) {
    J250DisplayMonitorService(&h, barrier);
    assert(h.Owner == J250_DISPLAY_OWNER_WINDOWS && !J250DisplayMonitorMayDraw(&h));
  }
  assert(h.MonitorHeartbeat == saved + 20000);
  request(J250_DISPLAY_COMMAND_RELEASE, 2);
  assert(h.AckSequence == 2 && h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  assert(J250DisplayMonitorMayDraw(&h));
  for (unsigned i = 3; i < 403; ++i) {
    unsigned acquire = i & 1;
    request(acquire ? J250_DISPLAY_COMMAND_ACQUIRE : J250_DISPLAY_COMMAND_RELEASE, i);
    assert(h.AckSequence == i && h.Status == 0);
    assert(h.Owner == (acquire ? J250_DISPLAY_OWNER_WINDOWS : J250_DISPLAY_OWNER_FIRMWARE));
  }
  request(J250_DISPLAY_COMMAND_ACQUIRE, 0xFFFFFFFFU);
  request(J250_DISPLAY_COMMAND_RELEASE, 1U);
  assert(h.AckSequence == 1 && h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  request(J250_DISPLAY_COMMAND_ACQUIRE, 0U);
  assert(h.AckSequence == 1 && h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  request(0x87654321U, 2);
  assert(h.AckSequence == 2 && h.Status == J250_DISPLAY_STATUS_BAD_COMMAND);
  assert(h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  request(J250_DISPLAY_COMMAND_ACQUIRE, 2); /* duplicate sequence is ignored */
  assert(h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  fresh(); mutation_barrier = 2;
  request(J250_DISPLAY_COMMAND_ACQUIRE, 8);
  assert(h.AckSequence == 0 && h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  J250DisplayMonitorService(&h, barrier);
  assert(h.AckSequence == 9 && h.Owner == J250_DISPLAY_OWNER_WINDOWS);
  for (unsigned bit = 1; bit <= 0x10; bit <<= 1) {
    if (!(J250_DISPLAY_FLAG_READY & bit) || bit == J250_DISPLAY_FLAG_MONITOR) continue;
    fresh(); h.Flags &= ~bit;
    request(J250_DISPLAY_COMMAND_ACQUIRE, 1);
    assert(h.AckSequence == 1 && h.Status == J250_DISPLAY_STATUS_NOT_READY);
    assert(h.Owner == J250_DISPLAY_OWNER_FIRMWARE);
  }
  fresh(); h.Signature ^= 1; request(1,1); assert(!h.AckSequence && !h.MonitorHeartbeat);
  fresh(); h.Version++; request(1,1); assert(!h.AckSequence && !h.MonitorHeartbeat);
  assert(!J250DisplayMonitorMayDraw(&h));
  fresh(); h.Size--; request(1,1); assert(!h.AckSequence && !h.MonitorHeartbeat);
  assert(!J250DisplayMonitorMayDraw(&h));
  fresh(); h.Owner = J250_DISPLAY_OWNER_WINDOWS;
  const unsigned starts[] = {0xA8000000,0xA8500000,J250_DISPLAY_HANDOFF_ADDRESS,0x01A00000,0x01C00000,0x01F00000,0xD8800000};
  const unsigned lengths[] = {0x300000,0x200000,0x1000,0x100000,0x10000,0x10000,0x800000};
  for (unsigned i = 0; i < sizeof(starts)/sizeof(starts[0]); ++i) {
    unsigned first=starts[i],last=first+lengths[i]-1;
    assert(!J250DisplayDebugRangeAllowed(&h,first,1,1));
    assert(!J250DisplayDebugRangeAllowed(&h,last,1,1));
    assert(!J250DisplayDebugRangeAllowed(&h,first-1,2,1));
    assert(!J250DisplayDebugRangeAllowed(&h,last,2,1));
    assert(J250DisplayDebugRangeAllowed(&h,first-1,1,1));
    assert(J250DisplayDebugRangeAllowed(&h,last+1,1,1));
    assert(J250DisplayDebugRangeAllowed(&h,first,0,1));
  }
  assert(!J250DisplayDebugRangeAllowed(&h,0xFFFFFFFFU,2,1));
  assert(J250DisplayDebugRangeAllowed(&h,0xA8000000,4,0));
  assert(J250DisplayDebugRangeAllowed(&h,0xA8500000,4,0));
  assert(J250DisplayDebugRangeAllowed(&h,J250_DISPLAY_HANDOFF_ADDRESS,128,0));
  assert(!J250DisplayDebugRangeAllowed(&h,0x01A00000,4,0));
  assert(!J250DisplayDebugRangeAllowed(&h,0x01C00000,4,0));
  assert(!J250DisplayDebugRangeAllowed(&h,0x01F00000,4,0));
  assert(J250DisplayDebugRangeAllowed(&h,0xD8800000,4,0));
  h.Owner = J250_DISPLAY_OWNER_FIRMWARE;
  assert(J250DisplayDebugRangeAllowed(&h,0xA8000000,4,0));
  assert(J250DisplayDebugRangeAllowed(&h,0x01A00000,4,0));
  h.Flags = 0;
  assert(J250DisplayDebugRangeAllowed(&h,0xA8000000,4,1));
  puts("PASS ownership: ABI, acquire/release, no automatic reclaim, sequence wrap/race, invalid descriptors, barriers, USB exclusion");
  return 0;
}
