/** J250F warm-reset diagnostics. SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_RUNTIME_BREADCRUMB_H_
#define J250F_RUNTIME_BREADCRUMB_H_

#include <Uefi.h>

#ifndef J250F_BREADCRUMB_BASE
#define J250F_BREADCRUMB_BASE 0xA7FFF000u
#endif
#define J250F_BREADCRUMB_MAGIC SIGNATURE_32('J', 'R', 'B', '1')
#define J250F_BREADCRUMB_VIRTUAL_MAP BIT0
#define J250F_BREADCRUMB_RESET BIT1
#define J250F_BREADCRUMB_RESET_PTR_CONVERTED BIT2
#define J250F_BREADCRUMB_CPU_EXCEPTION BIT3
#define J250F_BREADCRUMB_WINDOWS_KERNEL BIT4
#define J250F_BREADCRUMB_USB_DEBUG BIT5

enum {
  J250fVirtualMapNotStarted,
  J250fVirtualMapNotifyDrivers,
  J250fVirtualMapRelocateImages,
  J250fVirtualMapConvertTables,
  J250fVirtualMapReturning
};

typedef struct {
  UINT32 Magic;
  UINT32 Flags;
  UINT32 ResetType;
  UINT32 AtRuntime;
  UINT64 ResetStatus;
  UINT64 ResetDataSize;
  UINT32 VirtualMapStage;
  UINT32 RuntimeImageBase;
  UINT32 ExceptionType;
  UINT32 ExceptionPc;
  UINT32 ExceptionLr;
  UINT32 ExceptionCpsr;
  UINT32 ExceptionDfsr;
  UINT32 ExceptionDfar;
  UINT32 ExceptionIfsr;
  UINT32 ExceptionIfar;
  UINT32 WindowsKernelBase;
  UINT32 DebugHold; /* Offset 76, zero to resume. */
} J250F_RUNTIME_BREADCRUMB;

#endif
