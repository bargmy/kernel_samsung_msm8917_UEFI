#ifndef DISPLAY_TEST_UEFI_H
#define DISPLAY_TEST_UEFI_H
#include <stddef.h>
#include <stdint.h>
typedef uint32_t UINT32;
typedef uintptr_t UINTN;
typedef void VOID;
typedef int EFI_STATUS;
typedef int BOOLEAN;
#define STATIC static
#define CONST const
#define EFIAPI
#define OUT
#define EFI_SUCCESS 0
#define EFI_UNSUPPORTED 3
#define EFI_NOT_FOUND 14
#define EFI_DEVICE_ERROR 7
#define EFI_INVALID_PARAMETER 2
#define EFI_NOT_READY 6
#define BIT0 1U
#define BIT17 (1U<<17)
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#endif
