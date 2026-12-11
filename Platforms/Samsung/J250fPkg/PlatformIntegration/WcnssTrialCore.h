/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef J250F_WCNSS_TRIAL_CORE_H
#define J250F_WCNSS_TRIAL_CORE_H
#include "WcnssTypes.h"
/* All SMEM addresses are relative offsets. Register addresses are physical. */
struct wt_io {
  void *ctx;
  uint32_t base, size;
  uint32_t (*read32)(void *,uint32_t);
  uint8_t (*read8)(void *,uint32_t);
  void (*write32)(void *,uint32_t,uint32_t);
  void (*write8)(void *,uint32_t,uint8_t);
  void (*barrier)(void *);
  void (*delay_us)(void *,uint32_t);
};
struct wt_chan { uint32_t local,remote,tx,rx,n; int owned; };
enum { WT_OK=0,WT_WAIT=1,WT_MISSING=2,WT_BAD=-1,WT_BUSY=-2,WT_TIMEOUT=-3,WT_PEER=-4,WT_UNSUPPORTED=-5 };
int wt_find(const struct wt_io *,const char *,struct wt_chan *);
int wt_open(const struct wt_io *,struct wt_chan *);
int wt_close(const struct wt_io *,struct wt_chan *);
int wt_send(const struct wt_io *,struct wt_chan *,const uint8_t *,uint32_t);
int wt_receive(const struct wt_io *,struct wt_chan *,uint8_t *,uint32_t,uint32_t *);
/* Query version only; no NV/calibration or RF transmission. */
int wt_version(const struct wt_io *,struct wt_chan *,uint32_t *);
struct wt_power {
  void *ctx;
  uint32_t (*read)(void *,uint32_t);
  void (*write)(void *,uint32_t,uint32_t);
  int (*vote)(void *,uint32_t,uint32_t,const uint32_t *,const uint32_t *,size_t);
  int (*shared_l5)(void *);
  void (*delay)(void *,uint32_t);
  void (*mark)(void *,uint32_t,uint32_t);
};
struct wt_power_state { uint32_t saved_pins[5],pins_changed,iris_id,xo_mhz_x10; };
int wt_power_on(const struct wt_power *,struct wt_power_state *);
void wt_restore_pins(const struct wt_power *,struct wt_power_state *);
#endif
