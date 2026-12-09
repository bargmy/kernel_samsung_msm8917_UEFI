/** Refresh the J250F panel from its GOP shadow buffer.
    SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_DISPLAY_SYNC_H_
#define J250F_DISPLAY_SYNC_H_

#include <Uefi.h>

typedef VOID (EFIAPI *J250F_DISPLAY_SYNC)(VOID);
typedef CONST UINT8 *(EFIAPI *J250F_GET_PREVIOUS_FRAME)(VOID);

#define J250F_SHADOW_BASE          0xA8500000U
#define J250F_SHADOW_SIZE          0x00200000U
#define J250F_SHADOW_WIDTH         540U
#define J250F_SHADOW_HEIGHT        960U
#define J250F_FRAME_ROW_BYTES      ((J250F_SHADOW_WIDTH + 7U) / 8U)

typedef struct {
  J250F_DISPLAY_SYNC Refresh;
  J250F_DISPLAY_SYNC BeginWindows;
  J250F_GET_PREVIOUS_FRAME GetPreviousFrame;
} J250F_DISPLAY_SYNC_PROTOCOL;

extern EFI_GUID gJ250fDisplaySyncProtocolGuid;

#endif
