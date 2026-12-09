/** Windows RT 8.1 recovery-kernel identification for warm-reset diagnostics.
    SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_WINDOWS_BUG_CHECK_H
#define J250F_WINDOWS_BUG_CHECK_H

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>

#define J250F_WIN81_BUGCHECK_RVA 0x001DF780U
#define J250F_WIN81_BUGCHECK_WORDS 5U
#define J250F_WIN81_KE_TICK_COUNT_RVA         0x00239B80U
#define J250F_WIN81_KE_NUMBER_PROCESSORS_RVA  0x0023A0E3U
#define J250F_WIN81_KE_LOADER_BLOCK_RVA       0x0023A344U
#define J250F_WIN81_MM_SYSTEM_RANGE_RVA       0x0023A37CU
#define J250F_WIN81_PS_INITIAL_PROCESS_RVA    0x0023AF1CU
#define J250F_WIN81_KERNEL_SPAN              (J250F_WIN81_PS_INITIAL_PROCESS_RVA + sizeof(UINT32))

#define J250F_WIN81_KERNEL_WORD(Base, Rva) (*(CONST volatile UINT32 *)(UINTN)((Base) + (Rva)))

STATIC inline BOOLEAN
J250fWindowsKernelAddress(IN UINT64 Base)
{
  return (Base & EFI_PAGE_MASK) == 0 &&
    ((Base >= 0x993A1000U && Base <= 0xA7F00000U - J250F_WIN81_KERNEL_SPAN) ||
     (Base >= 0xA8700000U && Base <= 0xB0000000U - J250F_WIN81_KERNEL_SPAN) ||
     (Base >= 0xC0000000U && Base <= 0xF0000000U - J250F_WIN81_KERNEL_SPAN));
}

STATIC inline BOOLEAN
J250fWindowsKernelMatches(IN CONST VOID *Image)
{
  /* ARMNT ntoskrnl.exe 6.3.9600.17328 from the recovery WIM. Validate
     its PE identity and an immutable part of .text at its mapped RVA. */
  STATIC CONST UINT32 Signature[] = {
    0xABAAA9A8, 0xAFAEADAC, 0xB3B2B1B0, 0xB7B6B5B4,
    0xBBBAB9B8, 0xBFBEBDBC, 0xC3C2C1C0, 0xC7C6C5C4
  };
  CONST UINT32 *Header = Image;

  return (Header[0] & 0xFFFFU) == 0x5A4D && Header[0x3C / 4] == 0x100 &&
    Header[0x100 / 4] == 0x00004550 && (Header[0x104 / 4] & 0xFFFFU) == 0x01C4 &&
    Header[0x108 / 4] == 0x53FE6BBD && Header[0x150 / 4] == 0x00544000 &&
    CompareMem((CONST UINT8 *)Image + 0x1600, Signature, sizeof(Signature)) == 0;
}

#endif
