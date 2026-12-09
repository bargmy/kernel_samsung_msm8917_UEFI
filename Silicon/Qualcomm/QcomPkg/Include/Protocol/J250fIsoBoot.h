/** Read the recovery ISO's root boot manager. SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_ISO_BOOT_H_
#define J250F_ISO_BOOT_H_

#include <Uefi.h>

typedef EFI_STATUS (EFIAPI *J250F_READ_ISO_BOOT_MANAGER)(
  OUT EFI_HANDLE *Device,
  OUT VOID **ImageBuffer,
  OUT UINTN *ImageSize
  );

typedef struct {
  J250F_READ_ISO_BOOT_MANAGER ReadBootManager;
} J250F_ISO_BOOT_PROTOCOL;

extern EFI_GUID gJ250fIsoBootProtocolGuid;

#endif
