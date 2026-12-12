/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef J250F_DVFS_H
#define J250F_DVFS_H
#define J250F_FREQ_REPORT 0xD8110000U
#define J250F_FREQ_ENABLE 0x31534644U
#ifdef J250F_CPU1_PAYLOAD
struct cpu_freq {
  uint32_t enable, samples, step, fault;
  int32_t peak;
  uint32_t cooldown, stable, owned, original_l, cfg, l;
  uint32_t sensor_hash, stale;
};
void cpu1_scale(volatile struct cpu_freq *s, uint32_t elapsed);
#endif
#endif
