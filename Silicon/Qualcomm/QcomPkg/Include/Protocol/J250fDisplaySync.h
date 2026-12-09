/** Refresh the J250F panel from its GOP shadow buffer.
    SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_DISPLAY_SYNC_H_
#define J250F_DISPLAY_SYNC_H_

#include <Uefi.h>

typedef VOID (EFIAPI *J250F_DISPLAY_SYNC)(VOID);

typedef struct {
  J250F_DISPLAY_SYNC Refresh;
  J250F_DISPLAY_SYNC BeginWindows;
} J250F_DISPLAY_SYNC_PROTOCOL;

extern EFI_GUID gJ250fDisplaySyncProtocolGuid;

#endif
