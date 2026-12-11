#!/usr/bin/env python3
"""Read the J250F APPS/ADSP shared-memory channel state over USB."""

import struct

from j250f_pyusb import PID, VID, mem_read, open_device


SMEM_BASE = 0x86300000
SMEM_SIZE = 0x100000
ADSP_EDGE = 1
CHANNEL_TABLES = ((13, 14), (266, 138))


def probe(read):
    heap = read(SMEM_BASE + 0xC0, 16 + 512 * 16)
    if struct.unpack_from("<I", heap)[0] != 1:
        raise ValueError("The legacy SMEM heap is uninitialized")

    def legacy_item(item_id):
        allocated, offset, size, base = struct.unpack_from("<4I", heap, 16 + item_id * 16)
        if allocated != 1 or (base & ~3) not in (0, SMEM_BASE):
            return None
        if not 0 < size <= 2048 or offset > SMEM_SIZE - size:
            return None
        return read(SMEM_BASE + offset, size)

    private = {}
    toc = read(SMEM_BASE + SMEM_SIZE - 4096, 4096)
    if toc[:4] == b"$TOC":
        version, count = struct.unpack_from("<2I", toc, 4)
        if version != 1 or count > (4096 - 32) // 48:
            raise ValueError("Invalid SMEM partition table")
        for index in range(count):
            entry = 32 + index * 48
            offset, length = struct.unpack_from("<2I", toc, entry)
            hosts = struct.unpack_from("<2H", toc, entry + 12)
            if set(hosts) not in ({0, 2}, {0xFFFE}):
                continue
            if offset < 0x2000 or not 32 <= length <= SMEM_SIZE - 4096 - offset:
                raise ValueError("Invalid ADSP SMEM partition bounds")
            base = SMEM_BASE + offset
            header = read(base, 32)
            size, free = struct.unpack_from("<2I", header, 8)
            if header[:4] != b"$PRT" or size != length or not 32 <= free <= size:
                raise ValueError("Invalid ADSP SMEM partition header")
            cursor = 32
            while cursor < free:
                if free - cursor < 16:
                    raise ValueError("Incomplete SMEM allocation header")
                guard, item_id, padded, padding, gap = struct.unpack_from("<HHIHH", read(base + cursor, 16))
                cursor += 16 + gap
                if guard != 0xA5A5 or padding > padded or cursor + padded > free:
                    raise ValueError("Invalid SMEM allocation bounds")
                private[item_id] = (base + cursor, padded - padding)
                cursor += padded

    def item(item_id):
        if item_id in private:
            address, size = private[item_id]
            return read(address, size) if 0 < size <= 2048 else None
        return legacy_item(item_id)

    channels = []
    for table_id, header_base in CHANNEL_TABLES:
        table = item(table_id)
        if table is None or len(table) % 32:
            continue
        for name, channel_id, flags, references in struct.iter_unpack("<20s3I", table):
            if flags & 0xFF != ADSP_EDGE or channel_id >= 64 or not references:
                continue
            header = item(header_base + channel_id)
            states = None
            if header is not None and len(header) in (40, 88):
                states = (struct.unpack_from("<I", header)[0],
                          struct.unpack_from("<I", header, len(header) // 2)[0])
            channels.append((name.split(b"\0", 1)[0].decode("ascii", "replace"), states))
    return channels


def main():
    device = open_device(VID, PID)
    channels = probe(lambda address, size: mem_read(device, address, size))
    if not channels:
        print("No allocated ADSP channels found.")
    for name, states in channels:
        print(f"{name}: {states if states is not None else 'channel state unavailable'}")


if __name__ == "__main__":
    main()
