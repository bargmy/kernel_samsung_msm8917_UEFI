/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef J250F_WCNSS_IMAGE_H
#define J250F_WCNSS_IMAGE_H
#include "WcnssTypes.h"
#define WCNSS_FW_BASE 0x8da00000u
#define WCNSS_FW_SIZE 0x00700000u
#define WCNSS_PAS_ID 6u
#define WCNSS_MAX_METADATA 65536u
#define WCNSS_MAX_SEGMENTS 128u
struct wcnss_segment { uint32_t index, address, filesz, memsz; };
struct wcnss_plan { uint32_t base, size, entry, count; struct wcnss_segment seg[WCNSS_MAX_SEGMENTS]; };
struct wcnss_image { const uint8_t *metadata,*payload; uint32_t metadata_size; struct wcnss_plan plan; };
/* Parse original signed ELF32 MDT, not an arbitrary executable. Supports
 * all-relocatable or all-fixed images inside the DTS carveout; mixed layouts
 * are rejected. The PAS validates cryptographic signatures, not this parser. */
int wcnss_plan_image(const uint8_t *,size_t,struct wcnss_plan *);
/* JWN2: magic, metadata size, image base, image size, entry, MDT, flat image.
 * Recomputes the segment plan and checks exact package length. */
int wcnss_parse_package(const uint8_t *,size_t,struct wcnss_image *);
/* Required platform callbacks. prepare MUST verify the firmware carveout,
 * exclusive power/clock/pin control, SCM convention and safe subsystem state.
 * copy must write ONLY the validated plan and clean caches. abort must perform
 * PAS shutdown if needed and safely release only owned votes; return nonzero
 * if rollback is not confirmed. No call is made unless image validation passes.
 */
struct wcnss_boot_ops {
    void *ctx;
    int (*prepare)(void *,const struct wcnss_plan *);
    int (*pas_init)(void *,const uint8_t *,uint32_t);
    int (*pas_mem)(void *,uint32_t,uint32_t);
    int (*copy)(void *,uint32_t,const uint8_t *,uint32_t);
    int (*pas_start)(void *);
    int (*ready)(void *);
    int (*abort)(void *,unsigned stage);
};
enum wcnss_boot_stage { WBOOT_VALIDATED=1,WBOOT_PREPARE,WBOOT_INIT,WBOOT_MEM,WBOOT_COPY,WBOOT_AUTH,WBOOT_READY,WBOOT_DONE };
struct wcnss_boot_report { unsigned stage;int error,rollback_error; };
int wcnss_boot_run(const uint8_t *,size_t,const struct wcnss_boot_ops *,struct wcnss_boot_report *);
#endif
