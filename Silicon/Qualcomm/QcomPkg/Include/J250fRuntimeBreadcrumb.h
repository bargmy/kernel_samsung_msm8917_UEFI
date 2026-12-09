/** J250F warm-reset diagnostics. SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_RUNTIME_BREADCRUMB_H_
#define J250F_RUNTIME_BREADCRUMB_H_

#include <Uefi.h>

#define J250F_BREADCRUMB_BASE 0xA7FFF000u
#define J250F_BREADCRUMB_MAGIC SIGNATURE_32('J', 'R', 'B', '1')
#define J250F_BREADCRUMB_VIRTUAL_MAP BIT0
#define J250F_BREADCRUMB_RESET BIT1

typedef struct {
  UINT32 Magic;
  UINT32 Flags;
  UINT32 ResetType;
  UINT32 AtRuntime;
  UINT64 ResetStatus;
  UINT64 ResetDataSize;
} J250F_RUNTIME_BREADCRUMB;

#endif
