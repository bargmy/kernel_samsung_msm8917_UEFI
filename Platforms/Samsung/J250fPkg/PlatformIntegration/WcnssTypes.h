/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef J250F_WCNSS_TYPES_H
#define J250F_WCNSS_TYPES_H
/* Real Mu builds define J250F_PLATFORM in the platform DSC. No libc required. */
#if defined(J250F_PLATFORM)
#include <Uefi.h>
typedef UINT8 uint8_t;
typedef UINT32 uint32_t;
typedef UINTN size_t;
#ifndef UINT32_MAX
#define UINT32_MAX MAX_UINT32
#endif
#else
#include <stddef.h>
#include <stdint.h>
#endif
#endif
