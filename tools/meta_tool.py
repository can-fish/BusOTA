#!/usr/bin/env python3
"""BusOTA W3 metadata image generator.

生成可烧写到 STM32F103 元数据区的镜像：
  - W6 布局：copy0 位于 0x08002800，copy1 位于 0x08002C00，各占 1KB 页
  - 元数据为固定 64 字节小端布局（v2），末尾带 CRC16-CCITT
  - --copy both 输出 2KB 区域镜像：copy0=seq，copy1=seq+1（copy1 更新）
"""

import argparse
import struct
import sys
from pathlib import Path

FLASH_PAGE_SIZE = 1024
FLASH_META_REGION_SIZE = 2048
FLASH_APP_A_SIZE = 24 * 1024
FLASH_APP_B_SIZE = 24 * 1024

BOOT_META_MAGIC = 0x41544F42  # "BOTA" little-endian
BOOT_META_VERSION = 2
BOOT_META_SIZE = 64
BOOT_META_CRC_LEN = 62

BOOT_TARGETS = {"a": 0, "b": 1, "none": 0xFF}
BOOT_SLOT_EMPTY = 0
BOOT_SLOT_VALID = 1
BOOT_SLOT_TRIAL = 2


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def put_u16(buf: bytearray, off: int, value: int) -> None:
    struct.pack_into("<H", buf, off, value)


def put_u32(buf: bytearray, off: int, value: int) -> None:
    struct.pack_into("<I", buf, off, value)


def parse_version(text: str):
    parts = text.split(".")
    if len(parts) != 3:
        raise argparse.ArgumentTypeError("版本格式必须是 major.minor.patch，例如 0.2.0")
    try:
        nums = [int(p, 10) for p in parts]
    except ValueError:
        raise argparse.ArgumentTypeError("版本号必须是十进制数字")
    if any(n < 0 or n > 255 for n in nums):
        raise argparse.ArgumentTypeError("版本号每段必须在 0..255 之间")
    return tuple(nums)


def build_meta(target: int, seq: int, version, image_info=None) -> bytes:
    """image_info = (size, crc16, (major, minor, patch)) or None"""
    if seq < 0 or seq > 0xFFFFFFFF:
        raise ValueError("seq 必须在 0..0xFFFFFFFF 之间")

    buf = bytearray(BOOT_META_SIZE)
    put_u32(buf, 0, BOOT_META_MAGIC)
    put_u16(buf, 4, BOOT_META_VERSION)
    put_u16(buf, 6, BOOT_META_SIZE)
    put_u32(buf, 8, seq)
    buf[12] = target
    buf[14] = BOOT_SLOT_EMPTY
    buf[15] = BOOT_SLOT_EMPTY

    if image_info is not None:
        size, crc16, ver = image_info
        if target == 1:  # slot B
            put_u32(buf, 28, size)
            put_u16(buf, 32, crc16)
            buf[34], buf[35], buf[36] = ver
            buf[15] = BOOT_SLOT_VALID
        else:  # slot A（target A 或 none 时都可携带 A 镜像信息）
            put_u32(buf, 16, size)
            put_u16(buf, 20, crc16)
            buf[22], buf[23], buf[24] = ver
            buf[14] = BOOT_SLOT_VALID

    crc = crc16_ccitt(bytes(buf[:BOOT_META_CRC_LEN]))
    put_u16(buf, 62, crc)
    return bytes(buf)


def main() -> int:
    parser = argparse.ArgumentParser(description="BusOTA W3 metadata image generator")
    parser.add_argument("--app", type=Path, help="固件 .bin 路径（计算 size/CRC16；target=none 时可省略）")
    parser.add_argument("--target", choices=sorted(BOOT_TARGETS), default="a",
                        help="启动目标：a / b / none（默认 a）")
    parser.add_argument("--seq", type=int, default=1, help="元数据序号（默认 1）")
    parser.add_argument("--version", type=parse_version, default=(0, 2, 0),
                        help="固件版本 major.minor.patch（默认 0.2.0）")
    parser.add_argument("--copy", choices=("0", "1", "both"), default="0",
                        help="输出哪份副本：0=copy0 1KB，1=copy1 1KB，both=2KB 区域（默认 0）")
    parser.add_argument("--out", type=Path, required=True, help="输出镜像路径")
    args = parser.parse_args()

    target = BOOT_TARGETS[args.target]
    image_info = None
    if args.app is not None:
        app = args.app.read_bytes()
        limit = FLASH_APP_A_SIZE if args.target != "b" else FLASH_APP_B_SIZE
        if len(app) == 0:
            print("错误：app.bin 为空", file=sys.stderr)
            return 1
        if len(app) > limit:
            print(f"错误：app.bin 大小 {len(app)} 超过分区上限 {limit}", file=sys.stderr)
            return 1
        image_info = (len(app), crc16_ccitt(app), args.version)
    elif args.target == "a":
        print("错误：target=a 时必须提供 --app（或改用 --target none）", file=sys.stderr)
        return 1

    if args.copy == "0":
        image = bytearray(b"\xFF" * FLASH_PAGE_SIZE)
        image[0:BOOT_META_SIZE] = build_meta(target, args.seq, args.version, image_info)
        out_size = FLASH_PAGE_SIZE
    elif args.copy == "1":
        image = bytearray(b"\xFF" * FLASH_PAGE_SIZE)
        image[0:BOOT_META_SIZE] = build_meta(target, args.seq, args.version, image_info)
        out_size = FLASH_PAGE_SIZE
    else:
        image = bytearray(b"\xFF" * FLASH_META_REGION_SIZE)
        image[0:BOOT_META_SIZE] = build_meta(target, args.seq, args.version, image_info)
        image[FLASH_PAGE_SIZE:FLASH_PAGE_SIZE + BOOT_META_SIZE] = build_meta(
            target, args.seq + 1, args.version, image_info
        )
        out_size = FLASH_META_REGION_SIZE

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(image)

    meta_crc = image[62] | (image[63] << 8)
    print(f"target={args.target} seq={args.seq} copy={args.copy} "
          f"app_size={image_info[0] if image_info else 0} "
          f"app_crc=0x{image_info[1]:04X}" if image_info else
          f"target={args.target} seq={args.seq} copy={args.copy} app_size=0 app_crc=0x0000")
    print(f"meta_crc=0x{meta_crc:04X} out={args.out} size={out_size}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
