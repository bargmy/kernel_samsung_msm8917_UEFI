/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef J250F_STORAGE_VIEW_H
#define J250F_STORAGE_VIEW_H

#include <stddef.h>
#include <stdint.h>

#define J250F_VIEW_SECTOR_SIZE 512U
#define J250F_VIEW_PHYSICAL_SECTORS 30777344U
#define J250F_VIEW_ENTRY_SECTORS 32U
#define J250F_VIEW_PRIMARY_SECTORS (2U + J250F_VIEW_ENTRY_SECTORS)
#define J250F_VIEW_BACKUP_SECTORS (1U + J250F_VIEW_ENTRY_SECTORS)

enum j250f_view_status {
    J250F_VIEW_OK,
    J250F_VIEW_BAD_GPT,
    J250F_VIEW_NOT_READY,
    J250F_VIEW_BAD_RANGE,
    J250F_VIEW_READ_ONLY,
    J250F_VIEW_IO_ERROR
};

struct j250f_storage_view {
    uint64_t sectors;
    uint8_t primary[J250F_VIEW_PRIMARY_SECTORS * J250F_VIEW_SECTOR_SIZE];
    uint8_t backup_header[J250F_VIEW_SECTOR_SIZE];
};

/* The only backend operation is a read of whole 512-byte sectors. */
typedef int (*j250f_view_read_backend)(void *context, uint64_t lba,
                                       uint32_t sectors, void *data);

enum j250f_view_status j250f_view_init(
    struct j250f_storage_view *view, uint64_t physical_sectors,
    const uint8_t primary_header[J250F_VIEW_SECTOR_SIZE],
    const uint8_t primary_entries[J250F_VIEW_ENTRY_SECTORS * J250F_VIEW_SECTOR_SIZE],
    const uint8_t backup_header[J250F_VIEW_SECTOR_SIZE],
    const uint8_t backup_entries[J250F_VIEW_ENTRY_SECTORS * J250F_VIEW_SECTOR_SIZE]);

enum j250f_view_status j250f_view_select_os(struct j250f_storage_view *view,
    const uint8_t *entries, j250f_view_read_backend read_disk, void *ctx);

enum j250f_view_status j250f_view_read(
    const struct j250f_storage_view *view, j250f_view_read_backend backend,
    void *context, uint64_t byte_offset, size_t byte_count, void *data);

enum j250f_view_status j250f_view_write(const struct j250f_storage_view *view);
int j250f_view_translate_write(const struct j250f_storage_view *view,
                               uint64_t lba, uint64_t count, uint32_t *physical);

#endif
