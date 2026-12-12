/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250_GPU_SCM_H
#define J250_GPU_SCM_H
#include "j250_gpu_power.h"
struct j250_gpu_scm_ops {
    void *context;
    /* AArch32 SMC32. Preserve the returned continuation registers on retry. */
    void (*invoke)(void *,uint32_t registers[8]);
    void (*delay_us)(void *,uint32_t microseconds);
};
/* Probe SCM32, query exact call availability, then restore(device18,context0).
   Only the ABI availability probe is atomic; RESTORE is a regular call.
   No SMC64 or legacy ABI guessing. Both return words must
   indicate success. Interrupted and busy calls have separate finite bounds. */
int j250_gpu_secure_restore(const struct j250_gpu_scm_ops *,
                            uint32_t *transport,uint32_t *service);
#endif
