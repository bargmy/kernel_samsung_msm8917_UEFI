#!/usr/bin/env python3
"""
make_j500m_bootimg.py
Gera uma imagem boot.img compatível com Samsung Galaxy J5 (2015) SM-J500M (j5lteub, J500MUBU1BRD1)
contendo BootShim ARM32 + EDK2/Project Mu UEFI FD + QCDT oficial extraído da ROM stock.
"""

import hashlib
import os
import struct
import sys

# Limite real da partição p16 'boot' do SM-J500M (26.624 setores * 512 bytes = 13.00 MiB)
MAX_BOOT_PARTITION_SIZE = 26624 * 512


def build_boot_img(
    kernel_payload_path: str,
    qcdt_path: str,
    output_path: str,
    ramdisk_path: str | None = None,
    add_seandroid: bool = True,
):
    page_size = 2048

    def pad(x: int) -> int:
        return ((x + page_size - 1) // page_size) * page_size

    def pad_bytes(b: bytes) -> bytes:
        p = pad(len(b))
        return b + b"\x00" * (p - len(b))

    with open(kernel_payload_path, "rb") as f:
        kernel_data = f.read()

    ramdisk_data = b""
    if ramdisk_path and os.path.exists(ramdisk_path):
        with open(ramdisk_path, "rb") as f:
            ramdisk_data = f.read()

    with open(qcdt_path, "rb") as f:
        qcdt_data = f.read()

    kernel_size = len(kernel_data)
    ramdisk_size = len(ramdisk_data)
    second_size = 0
    dt_size = len(qcdt_data)

    # Endereços verificados no boot.img stock do SM-J500M (J500MUBU1BQG6)
    kernel_addr = 0x80008000
    ramdisk_addr = 0x82000000
    second_addr = 0x80F00000
    tags_addr = 0x81E00000
    os_version = 0x00000000
    name = b""
    cmdline = (
        b"console=null androidboot.hardware=qcom user_debug=23 "
        b"msm_rtb.filter=0x3F ehci-hcd.park=3 "
        b"androidboot.bootdevice=7824900.sdhci"
    )

    sha = hashlib.sha1()
    sha.update(kernel_data)
    sha.update(struct.pack("<I", kernel_size))
    sha.update(ramdisk_data)
    sha.update(struct.pack("<I", ramdisk_size))
    sha.update(struct.pack("<I", second_size))
    sha.update(qcdt_data)
    sha.update(struct.pack("<I", dt_size))
    img_id = sha.digest().ljust(32, b"\x00")

    header = struct.pack(
        "<8s10I16s512s32s",
        b"ANDROID!",
        kernel_size,
        kernel_addr,
        ramdisk_size,
        ramdisk_addr,
        second_size,
        second_addr,
        tags_addr,
        page_size,
        dt_size,
        os_version,
        name.ljust(16, b"\x00"),
        cmdline.ljust(512, b"\x00"),
        img_id,
    ).ljust(page_size, b"\x00")

    padded_kernel = pad_bytes(kernel_data)
    padded_ramdisk = pad_bytes(ramdisk_data) if ramdisk_size > 0 else b""
    padded_qcdt = pad_bytes(qcdt_data)

    boot_img = header + padded_kernel + padded_ramdisk + padded_qcdt

    if add_seandroid:
        boot_img += b"SEANDROIDENFORCE\x00\x00\x00\x00"

    if len(boot_img) > MAX_BOOT_PARTITION_SIZE:
        raise ValueError(
            f"Imagem ({len(boot_img)} bytes) excede o limite de 13 MiB da partição boot p16 "
            f"({MAX_BOOT_PARTITION_SIZE} bytes) do SM-J500M!"
        )

    with open(output_path, "wb") as f:
        f.write(boot_img)

    sha256 = hashlib.sha256(boot_img).hexdigest()
    print("=======================================================")
    print(" OK: Imagem boot.img gerada para Samsung SM-J500M")
    print("=======================================================")
    print(f" Arquivo:        {output_path}")
    print(f" Tamanho total:  {len(boot_img)} bytes ({len(boot_img)/(1024*1024):.2f} MiB)")
    print(f" Kernel Payload: {kernel_size} bytes (padded: {len(padded_kernel)})")
    print(f" QCDT Size:      {dt_size} bytes (padded: {len(padded_qcdt)})")
    print(f" Limite p16:     {MAX_BOOT_PARTITION_SIZE} bytes (13.00 MiB)")
    print(f" Livre em p16:   {MAX_BOOT_PARTITION_SIZE - len(boot_img)} bytes")
    print(f" SHA-256:        {sha256}")
    print("=======================================================")
    return output_path, len(boot_img), sha256


if __name__ == "__main__":
    if len(sys.argv) < 4:
        print(f"Uso: {sys.argv[0]} <kernel_payload> <J500M.qcdt> <output_boot.img> [ramdisk]")
        sys.exit(1)
    build_boot_img(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else None)
