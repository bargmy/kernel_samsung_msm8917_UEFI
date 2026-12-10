/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef J250F_SDCC_TRACE_H_
#define J250F_SDCC_TRACE_H_

/* Dedicated trace in the CPU1 mailbox page, beyond the crash record. */
#define J250F_SDCC_TRACE_BASE  0xD8001200U
#define J250F_SDCC_TRACE_MAGIC 0x53444343U
#define J250F_SDCC_TRACE_MAX   64U
#define J250F_SDCC_TRACE_SIZE  (16U + J250F_SDCC_TRACE_MAX * 16U)
#define J250F_SDCC_POWER_ARM   0xD8001700U
#define J250F_CPU1_CODE_BASE   0xD8008000U
#define J250F_CPU1_CODE_SIZE   0x2000U

#endif
