/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250_GPU_POWER_H
#define J250_GPU_POWER_H
#if defined(J250F_PLATFORM)
#include <Uefi.h>
typedef UINT32 uint32_t;
typedef UINTN size_t;
#else
#include <stdint.h>
#include <stddef.h>
#endif
#include "J250fGpuHandoff.h"
enum j250_power_result {
    J250_POWER_OK=0, J250_POWER_ARGUMENT=-1, J250_POWER_RESERVATION=-2,
    J250_POWER_RPM=-3, J250_POWER_TIMEOUT=-4, J250_POWER_READBACK=-5,
    J250_POWER_BUSY=-6, J250_POWER_SECURE=-7, J250_POWER_LAYOUT=-8
};
struct j250_power_ops {
    void *context;
    uint32_t (*read32)(void *,uint32_t physical);
    void (*write32)(void *,uint32_t physical,uint32_t value);
    void (*barrier)(void *);
    void (*delay_us)(void *,uint32_t microseconds);
    int (*reserved)(void *,uint32_t base,uint32_t bytes);
    int (*rpm_vote)(void *,uint32_t set,uint32_t type,uint32_t id,
                    const uint32_t *keys,const uint32_t *values,size_t count);
    /* Restore TZ-owned routing for secure device18, context0. Return0 only
       when transport and service return0; preserve their separate statuses. */
    int (*secure_restore)(void *,uint32_t *transport,uint32_t *service);
};
/* Firmware-only platform preparation. No GPU ring is executed. On success
   ME and VBIF remain halted so Windows can safely attach restricted tables.
   Shared voltage/clock votes remain held until cold shutdown, also on error.
   Do not call again after EBS or while another GPU owner is active. */
int j250_gpu_prepare_platform(const struct j250_power_ops *,J250_GPU_HANDOFF *);
#endif
