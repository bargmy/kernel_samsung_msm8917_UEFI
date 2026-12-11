#!/usr/bin/env python3
"""Validate the stock split ADSP image for the J250F reserved region."""

import argparse
import struct
from pathlib import Path


REGION_BASE = 0x8C200000
REGION_SIZE = 0x01800000
PROGRAM_HEADER = struct.Struct("<8I")


def load_plan(directory):
    metadata = (directory / "adsp.mdt").read_bytes()
    if len(metadata) < 52 or metadata[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("Expected little-endian ELF32 ADSP metadata")
    entry, table = struct.unpack_from("<II", metadata, 24)
    header_size, count = struct.unpack_from("<HH", metadata, 42)
    if header_size != PROGRAM_HEADER.size or table < 52 or table + count * header_size > len(metadata):
        raise ValueError("Invalid ELF program header table")

    segments = []
    for index in range(count):
        kind, _, _, physical, file_size, memory_size, flags, alignment = PROGRAM_HEADER.unpack_from(
            metadata, table + index * header_size
        )
        if kind != 1 or (flags >> 24) & 7 == 2 or not (file_size or memory_size):
            continue
        if not flags & (1 << 27) or file_size > memory_size or physical + memory_size > 1 << 32:
            raise ValueError(f"Invalid or non-relocatable ADSP segment {index}")
        if alignment and alignment & (alignment - 1):
            raise ValueError(f"Invalid alignment for ADSP segment {index}")
        if file_size and (directory / f"adsp.b{index:02d}").stat().st_size != file_size:
            raise ValueError(f"ADSP segment {index} has the wrong file size")
        segments.append((physical, index, file_size, memory_size, flags, alignment))

    if not segments or not any(flags & 1 and address <= entry < address + size
                               for address, _, _, size, flags, _ in segments):
        raise ValueError("ADSP entry point is outside its executable segments")
    segments.sort()
    origin = segments[0][0]
    plan = []
    end = REGION_BASE
    for physical, index, file_size, memory_size, _, alignment in segments:
        destination = REGION_BASE + physical - origin
        if destination < end or destination + memory_size > REGION_BASE + REGION_SIZE:
            raise ValueError(f"ADSP segment {index} overlaps a segment or exceeds reserved memory")
        if alignment and (destination - physical) % alignment:
            raise ValueError(f"ADSP segment {index} cannot be relocated at the required alignment")
        end = destination + memory_size
        plan.append((index, destination, file_size, memory_size))
    return REGION_BASE + entry - origin, plan


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--pack", type=Path, help="write metadata and relocated image for Project Mu")
    args = parser.parse_args()
    try:
        entry, plan = load_plan(args.directory)
        if args.pack:
            metadata = (args.directory / "adsp.mdt").read_bytes()
            image = bytearray(REGION_SIZE)
            for index, address, file_size, _ in plan:
                if file_size:
                    offset = address - REGION_BASE
                    image[offset:offset + file_size] = (args.directory / f"adsp.b{index:02d}").read_bytes()
            args.pack.write_bytes(struct.pack("<4sIII", b"JAD1", len(metadata), REGION_SIZE, entry) + metadata + image)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    for index, address, file_size, memory_size in plan:
        print(f"Segment {index:02d} -> {address:#010x}, file {file_size:#x}, memory {memory_size:#x}")
    print(f"Validated {len(plan)} segments, relocated entry {entry:#010x}")


if __name__ == "__main__":
    main()
