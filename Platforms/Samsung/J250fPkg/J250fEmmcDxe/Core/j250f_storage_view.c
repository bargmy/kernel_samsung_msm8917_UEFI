/* SPDX-License-Identifier: GPL-2.0-only */
#include "j250f_storage_view.h"

#define SECTOR J250F_VIEW_SECTOR_SIZE
#define ENTRY_SIZE 128U
#define ENTRY_COUNT 128U
#define ENTRIES_BYTES (ENTRY_SIZE * ENTRY_COUNT)
#define HEADER_SIZE 92U
#define FIRST_USABLE 34U
#define CACHE_VIRTUAL 2048U
#define CACHE_SECTORS 409600U
#define DATA_VIRTUAL (CACHE_VIRTUAL + CACHE_SECTORS)
#define DATA_SECTORS 22740952U
#define BACKUP_VIRTUAL (DATA_VIRTUAL + DATA_SECTORS)
#define SYNTHETIC_SECTORS (BACKUP_VIRTUAL + J250F_VIEW_BACKUP_SECTORS)

struct allowed_partition {
    uint32_t number;
    uint32_t physical_first;
    uint32_t virtual_first;
    uint32_t sectors;
    uint8_t type[16];
    const char *name;
};

static const struct allowed_partition allowed[] = {
    {46, 7503872, CACHE_VIRTUAL, CACHE_SECTORS,
     {0x94,0xC6,0x94,0x55,0x71,0xC8,0x5F,0x4B,0x90,0xB1,0x69,0x0A,0x6F,0x68,0xE0,0xF7}, "cache"},
    {48, 8036352, DATA_VIRTUAL, DATA_SECTORS,
     {0xE6,0xE7,0x81,0x1B,0x0D,0xF5,0x9B,0x41,0xA7,0x39,0x2A,0xEE,0xF8,0xDA,0x33,0x35}, "userdata"}
};

static const uint8_t gpt_magic[] = {'E','F','I',' ','P','A','R','T'};
static const uint8_t physical_id[] =
    {0x32,0x1B,0x10,0x98,0xE2,0xBB,0xF2,0x4B,0xA0,0x6E,0x2B,0xB3,0x3D,0x00,0x0C,0x20};
static const uint8_t virtual_id[] =
    {0xCF,0x42,0xE5,0xD6,0x3A,0xF9,0xC0,0x45,0xBD,0x70,0x8B,0x30,0xAA,0x57,0x86,0xB4};
static const uint8_t basic_data_type[] =
    {0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7};
static const uint8_t esp_type[] =
    {0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B};

static void copy_bytes(uint8_t *out, const uint8_t *in, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        out[i] = in[i];
}

static void zero_bytes(uint8_t *out, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        out[i] = 0;
}

static int equal_bytes(const uint8_t *a, const uint8_t *b, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

static uint64_t get_le(const uint8_t *p, unsigned bytes)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= (uint64_t)p[i] << (8U * i);
    return value;
}

static void put_le(uint8_t *p, uint64_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i) {
        p[i] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t crc32(const uint8_t *p, size_t count)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < count; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0U - (crc & 1U)) & 0xEDB88320U);
    }
    return ~crc;
}

static int valid_header(const uint8_t *header, int backup, uint32_t entries_crc)
{
    const uint32_t last = J250F_VIEW_PHYSICAL_SECTORS - 1U;
    uint8_t copy[HEADER_SIZE];
    if (!equal_bytes(header, gpt_magic, sizeof(gpt_magic)) ||
        get_le(header + 8, 4) != 0x10000U || get_le(header + 12, 4) != HEADER_SIZE ||
        get_le(header + 20, 4) != 0 ||
        get_le(header + 24, 8) != (backup ? last : 1U) ||
        get_le(header + 32, 8) != (backup ? 1U : last) ||
        get_le(header + 40, 8) != FIRST_USABLE ||
        get_le(header + 48, 8) != last - J250F_VIEW_BACKUP_SECTORS ||
        !equal_bytes(header + 56, physical_id, sizeof(physical_id)) ||
        get_le(header + 72, 8) != (backup ? last - J250F_VIEW_ENTRY_SECTORS : 2U) ||
        get_le(header + 80, 4) != ENTRY_COUNT || get_le(header + 84, 4) != ENTRY_SIZE ||
        get_le(header + 88, 4) != entries_crc)
        return 0;
    copy_bytes(copy, header, sizeof(copy));
    zero_bytes(copy + 16, 4);
    return crc32(copy, sizeof(copy)) == get_le(header + 16, 4);
}

static int valid_partition(const uint8_t *entries, const struct allowed_partition *part)
{
    uint8_t unique[16] = {0};
    uint8_t name[72] = {0};
    const uint8_t *entry = entries + (part->number - 1U) * ENTRY_SIZE;
    uint64_t last = part->physical_first + part->sectors - 1U;
    unique[0] = (uint8_t)part->number;
    for (size_t i = 0; part->name[i]; ++i)
        name[2U * i] = (uint8_t)part->name[i];
    if (!equal_bytes(entry + 16, unique, sizeof(unique)) ||
        !equal_bytes(entry + 56, name, sizeof(name)) ||
        get_le(entry + 32, 8) != part->physical_first || get_le(entry + 40, 8) != last)
        return 0;
    static const uint8_t empty_type[16] = {0};
    for (unsigned i = 0; i < ENTRY_COUNT; ++i) {
        const uint8_t *other = entries + i * ENTRY_SIZE;
        if (other == entry || equal_bytes(other, empty_type, sizeof(empty_type)))
            continue;
        if (equal_bytes(other + 16, unique, sizeof(unique)) ||
            (get_le(other + 32, 8) <= last &&
             get_le(other + 40, 8) >= part->physical_first))
            return 0;
    }
    return 1;
}

static int matching_entries(const uint8_t *primary, const uint8_t *backup)
{
    for (unsigned index = 0; index < ENTRY_COUNT; ++index) {
        const uint8_t *left = primary + index * ENTRY_SIZE;
        const uint8_t *right = backup + index * ENTRY_SIZE;
        const uint8_t *samsung_type = NULL;
        const uint8_t *windows_type = NULL;
        for (size_t target = 0; target < sizeof(allowed) / sizeof(allowed[0]); ++target) {
            if (index + 1U == allowed[target].number) {
                samsung_type = allowed[target].type;
                windows_type = target == 0 ? esp_type : basic_data_type;
                break;
            }
        }
        if (!samsung_type) {
            if (!equal_bytes(left, right, ENTRY_SIZE))
                return 0;
        } else if ((!equal_bytes(left, samsung_type, 16) && !equal_bytes(left, windows_type, 16)) ||
                   (!equal_bytes(right, samsung_type, 16) && !equal_bytes(right, windows_type, 16)) ||
                   !equal_bytes(left + 16, right + 16, ENTRY_SIZE - 16U)) {
            return 0;
        }
    }
    return 1;
}

/* Same GPT structure as the WP81 disk: protective MBR, mirrored arrays and
 * independently checksummed headers. Only the two validated entries are used.
 */
static void make_header(uint8_t *header, int backup, uint32_t entries_crc)
{
    const uint32_t last = SYNTHETIC_SECTORS - 1U;
    copy_bytes(header, gpt_magic, sizeof(gpt_magic));
    put_le(header + 8, 0x10000U, 4);
    put_le(header + 12, HEADER_SIZE, 4);
    put_le(header + 24, backup ? last : 1U, 8);
    put_le(header + 32, backup ? 1U : last, 8);
    put_le(header + 40, FIRST_USABLE, 8);
    put_le(header + 48, BACKUP_VIRTUAL - 1U, 8);
    copy_bytes(header + 56, virtual_id, sizeof(virtual_id));
    put_le(header + 72, backup ? BACKUP_VIRTUAL : 2U, 8);
    put_le(header + 80, ENTRY_COUNT, 4);
    put_le(header + 84, ENTRY_SIZE, 4);
    put_le(header + 88, entries_crc, 4);
    put_le(header + 16, crc32(header, HEADER_SIZE), 4);
}

enum j250f_view_status j250f_view_init(
    struct j250f_storage_view *view, uint64_t physical_sectors,
    const uint8_t primary_header[SECTOR], const uint8_t primary_entries[ENTRIES_BYTES],
    const uint8_t backup_header[SECTOR], const uint8_t backup_entries[ENTRIES_BYTES])
{
    if (!view)
        return J250F_VIEW_BAD_GPT;
    view->sectors = 0;
    if (physical_sectors != J250F_VIEW_PHYSICAL_SECTORS || !primary_header || !primary_entries ||
        !backup_header || !backup_entries)
        return J250F_VIEW_BAD_GPT;
    if (!valid_header(primary_header, 0, crc32(primary_entries, ENTRIES_BYTES)) ||
        !valid_header(backup_header, 1, crc32(backup_entries, ENTRIES_BYTES)) ||
        !matching_entries(primary_entries, backup_entries))
        return J250F_VIEW_BAD_GPT;
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
        if (!valid_partition(primary_entries, &allowed[i]))
            return J250F_VIEW_BAD_GPT;
    }

    zero_bytes(view->primary, sizeof(view->primary));
    zero_bytes(view->backup_header, sizeof(view->backup_header));
    uint8_t *mbr = view->primary;
    mbr[447] = 0x00;
    mbr[448] = 0x02;
    mbr[450] = 0xEE;
    mbr[451] = mbr[452] = mbr[453] = 0xFF;
    put_le(mbr + 454, 1, 4);
    put_le(mbr + 458, SYNTHETIC_SECTORS - 1U, 4);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    uint8_t *entries = mbr + 2U * SECTOR;
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
        const struct allowed_partition *part = &allowed[i];
        uint8_t *entry = entries + i * ENTRY_SIZE;
        const uint8_t *original = primary_entries + (part->number - 1U) * ENTRY_SIZE;
        copy_bytes(entry, i == 0 ? esp_type : basic_data_type, sizeof(basic_data_type));
        copy_bytes(entry + 16, original + 16, 16);
        put_le(entry + 32, part->virtual_first, 8);
        put_le(entry + 40, part->virtual_first + part->sectors - 1U, 8);
        copy_bytes(entry + 56, original + 56, ENTRY_SIZE - 56U);
    }
    uint32_t crc = crc32(entries, ENTRIES_BYTES);
    make_header(mbr + SECTOR, 0, crc);
    make_header(view->backup_header, 1, crc);
    view->sectors = SYNTHETIC_SECTORS;
    return J250F_VIEW_OK;
}

enum j250f_view_status j250f_view_read(
    const struct j250f_storage_view *view, j250f_view_read_backend backend,
    void *context, uint64_t byte_offset, size_t byte_count, void *data)
{
    if (!view || view->sectors != SYNTHETIC_SECTORS)
        return J250F_VIEW_NOT_READY;
    if (byte_offset % SECTOR || byte_count % SECTOR || (byte_count && !data))
        return J250F_VIEW_BAD_RANGE;
    uint64_t lba = byte_offset / SECTOR;
    uint64_t count = byte_count / SECTOR;
    if (lba > view->sectors || count > view->sectors - lba)
        return J250F_VIEW_BAD_RANGE;
    if (!count)
        return J250F_VIEW_OK;

    uint64_t end = lba + count;
    uint8_t *out = data;
    if (end <= CACHE_VIRTUAL) {
        size_t available = 0;
        if (lba < J250F_VIEW_PRIMARY_SECTORS) {
            available = (J250F_VIEW_PRIMARY_SECTORS - (size_t)lba) * SECTOR;
            if (available > byte_count)
                available = byte_count;
            copy_bytes(out, view->primary + (size_t)lba * SECTOR, available);
        }
        zero_bytes(out + available, byte_count - available);
        return J250F_VIEW_OK;
    }
    if (lba >= BACKUP_VIRTUAL) {
        size_t index = (size_t)(lba - BACKUP_VIRTUAL);
        size_t available = (J250F_VIEW_ENTRY_SECTORS - index) * SECTOR;
        if (available > byte_count)
            available = byte_count;
        copy_bytes(out, view->primary + (2U + index) * SECTOR, available);
        if (available < byte_count)
            copy_bytes(out + available, view->backup_header, SECTOR);
        return J250F_VIEW_OK;
    }
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
        const struct allowed_partition *part = &allowed[i];
        if (lba >= part->virtual_first && end <= part->virtual_first + part->sectors) {
            if (!backend)
                return J250F_VIEW_IO_ERROR;
            uint64_t physical = part->physical_first + lba - part->virtual_first;
            if (!backend(context, physical, (uint32_t)count, out)) {
                zero_bytes(out, byte_count);
                return J250F_VIEW_IO_ERROR;
            }
            return J250F_VIEW_OK;
        }
    }
    return J250F_VIEW_BAD_RANGE;
}

int j250f_view_translate_write(const struct j250f_storage_view *view,
                               uint64_t lba, uint64_t count, uint32_t *physical)
{
    if (!view || view->sectors != SYNTHETIC_SECTORS || !physical ||
        lba < DATA_VIRTUAL || lba >= BACKUP_VIRTUAL ||
        !count || count > BACKUP_VIRTUAL - lba)
        return 0;
    *physical = allowed[1].physical_first + (uint32_t)(lba - DATA_VIRTUAL);
    return 1;
}

enum j250f_view_status j250f_view_write(const struct j250f_storage_view *view)
{
    return view && view->sectors == SYNTHETIC_SECTORS ?
        J250F_VIEW_READ_ONLY : J250F_VIEW_NOT_READY;
}
