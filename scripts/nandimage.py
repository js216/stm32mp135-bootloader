# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 Jakob Kastelic

"""
Build a NAND flash image with a partition table.

Block layout (matches nand_pt.h):
  0    bootloader primary   (ROM scans 0..3 for STM32 header)
  1    bootloader redundant
  2    splash logo and font (2 blocks)
  4    partition table
  5    DTB
  6+   kernel
  N+   rootfs
"""

import argparse
import hashlib
import re
import struct
import sys
from pathlib import Path

# NAND geometry (must match board.h)
PAGE  = 4096
BLOCK = 64 * PAGE          # 256 KiB per block

# Partition table constants (must match nand_pt.h)
PT_MAGIC     = 0x4E414E44  # "NAND"
PT_VERSION   = 1
PT_MAX_PARTS = 8

BLOCK_BOOT       = 0
BLOCK_SPLASH     = 2
SPLASH_BLOCKS    = 2   # one block spare for a larger logo
BLOCK_PT         = 4
BLOCK_DTB        = 5
BLOCK_KERNEL     = 6
KERNEL_MAX_BLOCKS = 40  # kernel partition is always this many blocks; rootfs follows after
BLOCK_ROOTFS     = BLOCK_KERNEL + KERNEL_MAX_BLOCKS  # 46
# Redundant PT / DTB mirror blocks (must match nand_pt.h). Placed at
# the tail of the kernel reservation so they sit inside the MTD kernel
# partition and are out of reach of the mission's primary-corruption
# steps (which target the ptable / dtb MTD partitions).
BLOCK_PT_MIRROR  = BLOCK_ROOTFS - 2  # 44
BLOCK_DTB_MIRROR = BLOCK_ROOTFS - 1  # 45
# Calibration and settings follow the rootfs; the image carries none of
# their data, only where they are (must match nand_pt.h).
ROOTFS_BLOCKS    = 96
BLOCK_CAL        = BLOCK_ROOTFS + ROOTFS_BLOCKS  # 142
CAL_BLOCKS       = 16
BLOCK_NVDATA     = BLOCK_CAL + CAL_BLOCKS        # 158
BLOCK_END        = 256

# struct nand_part_t:  char name[16], uint32 start_block, uint32 num_blocks
PART_FMT  = '<16sII'
# struct nand_pt_t header: uint32 magic, version, total_blocks, num_parts
PT_HDR_FMT = '<IIII'

# Header file that holds the BLOAD_KERNEL_HASH_CHECK gate macro.
_NAND_PT_H = Path(__file__).resolve().parent.parent / 'src' / 'nand_pt.h'


def _read_macro_value(header_path, macro_name):
    """Return the integer value of `#define <macro_name> <int>` in the
    given header, or None if the macro is missing/non-integer.

    Mirrors the C build-time gate so the partition-table packer agrees
    with the bootloader on whether the kernel SHA-256 field is present.
    """
    try:
        text = Path(header_path).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    pattern = r'#\s*define\s+' + re.escape(macro_name) + r'\s+(-?\d+)\b'
    m = re.search(pattern, text)
    if not m:
        return None
    try:
        return int(m.group(1))
    except ValueError:
        return None


def nblocks(n_bytes):
    return (n_bytes + BLOCK - 1) // BLOCK


def write_block(img, block_idx, data):
    """Write data at block_idx, 0xFF-padded to a whole number of blocks."""
    padded = data + b'\xff' * ((-len(data)) % BLOCK)
    img.seek(block_idx * BLOCK)
    img.write(padded)


def make_partition_table(total_blocks, parts, kernel_payload=None):
    """
    parts: list of (name_str, start_block, num_blocks)
    kernel_payload: raw kernel bytes; only consumed when the gate macro
        BLOAD_KERNEL_HASH_CHECK is 1. The digest is taken over the
        block-padded payload (0xFF tail to a NAND-block boundary) so it
        matches what the bootloader sees in DDR after fmc_bload loads
        `num_blocks * BLOCK_BYTES` worth of NAND.
    Returns bytes for the full nand_pt_t struct.
    """
    header = struct.pack(PT_HDR_FMT, PT_MAGIC, PT_VERSION,
                         total_blocks, len(parts))
    parts_data = b''
    for name, start, n in parts:
        name_b = (name.encode('ascii') + b'\x00' * 16)[:16]
        parts_data += struct.pack(PART_FMT, name_b, start, n)
    # Pad to PT_MAX_PARTS entries
    empty = struct.pack(PART_FMT, b'\x00' * 16, 0, 0)
    parts_data += empty * (PT_MAX_PARTS - len(parts))

    body = header + parts_data

    # The SHA-256 of the block-padded kernel payload, the table's
    # `kernel_sha256[32]`, packed between `parts` and the checksum while
    # BLOAD_KERNEL_HASH_CHECK is 1 (it is); at 0 the table is 212 bytes.
    if (_read_macro_value(_NAND_PT_H, 'BLOAD_KERNEL_HASH_CHECK') or 0) != 0:
        if kernel_payload is not None:
            padded = kernel_payload + b'\xff' * ((-len(kernel_payload)) % BLOCK)
            body += hashlib.sha256(padded).digest()

    checksum = sum(body) & 0xFFFFFFFF
    return body + struct.pack('<I', checksum)


def main():
    parser = argparse.ArgumentParser(
        description='Build a NAND flash image with partition table')
    parser.add_argument('image',   help='Output image file')
    parser.add_argument('--boot',   required=True, metavar='FILE',
                        help='Bootloader binary (.stm32)')
    parser.add_argument('--splash', metavar='FILE',
                        help='Splash blob (scripts/mksplash.py)')
    parser.add_argument('--dtb',    metavar='FILE',
                        help='Device tree blob (.dtb)')
    parser.add_argument('--kernel', metavar='FILE',
                        help='Kernel image')
    parser.add_argument('--rootfs', metavar='FILE',
                        help='Root filesystem image')
    args = parser.parse_args()

    img_path = Path(args.image)
    img_path.parent.mkdir(parents=True, exist_ok=True)
    img_path.write_bytes(b'')

    parts = []
    placements = []   # (label, block, raw_size_bytes)
    kernel_data = None

    with img_path.open('r+b') as img:
        # Bootloader: primary at block 0, redundant at block 1
        boot_data = Path(args.boot).read_bytes()
        write_block(img, BLOCK_BOOT,     boot_data)
        write_block(img, BLOCK_BOOT + 1, boot_data)
        parts.append(('bootloader', BLOCK_BOOT, 2))
        placements.append((Path(args.boot).name + ' [0]', BLOCK_BOOT,     len(boot_data)))
        placements.append((Path(args.boot).name + ' [1]', BLOCK_BOOT + 1, len(boot_data)))

        # Splash next to the bootloader: the panel is painted from it before
        # anything else is read.
        if args.splash:
            splash_data = Path(args.splash).read_bytes()
            splash_blks = nblocks(len(splash_data))
            if splash_blks > SPLASH_BLOCKS:
                print(f'ERROR: splash is {splash_blks} blocks, '
                      f'SPLASH_BLOCKS={SPLASH_BLOCKS}', file=sys.stderr)
                sys.exit(1)
            write_block(img, BLOCK_SPLASH, splash_data)
            parts.append(('splash', BLOCK_SPLASH, SPLASH_BLOCKS))
            placements.append((Path(args.splash).name, BLOCK_SPLASH,
                               len(splash_data)))

        # DTB at a fixed block, even if absent -- the kernel still follows it.
        # Also write a mirror copy at BLOCK_DTB_MIRROR so the bootloader can
        # fall back when the primary DTB block is wiped.
        dtb_data = None
        if args.dtb:
            dtb_data = Path(args.dtb).read_bytes()
            write_block(img, BLOCK_DTB, dtb_data)
            write_block(img, BLOCK_DTB_MIRROR, dtb_data)
            parts.append(('dtb', BLOCK_DTB, nblocks(len(dtb_data))))
            placements.append((Path(args.dtb).name, BLOCK_DTB, len(dtb_data)))
            placements.append((Path(args.dtb).name + ' [mirror]',
                               BLOCK_DTB_MIRROR, len(dtb_data)))

        # Kernel always occupies KERNEL_MAX_BLOCKS regardless of actual size
        if args.kernel:
            kernel_data = Path(args.kernel).read_bytes()
            kernel_blks = nblocks(len(kernel_data))
            if kernel_blks > KERNEL_MAX_BLOCKS - 2:
                print(f'ERROR: kernel is {kernel_blks} blocks, and the last two '
                      f'of KERNEL_MAX_BLOCKS={KERNEL_MAX_BLOCKS} hold the PT and DTB mirrors',
                      file=sys.stderr)
                sys.exit(1)
            write_block(img, BLOCK_KERNEL, kernel_data)
            parts.append(('kernel', BLOCK_KERNEL, kernel_blks))
            placements.append((Path(args.kernel).name, BLOCK_KERNEL, len(kernel_data)))

        # Rootfs always starts at BLOCK_ROOTFS for a fixed MTD layout
        total_blocks = BLOCK_ROOTFS
        rootfs_blks  = 0
        if args.rootfs:
            rootfs_data = Path(args.rootfs).read_bytes()
            rootfs_blks = nblocks(len(rootfs_data))
            if rootfs_blks > ROOTFS_BLOCKS:
                print(f'ERROR: rootfs is {rootfs_blks} blocks, '
                      f'ROOTFS_BLOCKS={ROOTFS_BLOCKS}', file=sys.stderr)
                sys.exit(1)
            write_block(img, BLOCK_ROOTFS, rootfs_data)
            parts.append(('rootfs', BLOCK_ROOTFS, rootfs_blks))
            placements.append((Path(args.rootfs).name, BLOCK_ROOTFS, len(rootfs_data)))
            total_blocks = BLOCK_ROOTFS + rootfs_blks

        # Partition table written last, after total_blocks is
        # known). Also written at BLOCK_PT_MIRROR for the redundant-copy
        # boot path.
        parts.append(('ptable', BLOCK_PT, 1))
        parts.append(('cal', BLOCK_CAL, CAL_BLOCKS))
        parts.append(('nvdata', BLOCK_NVDATA, BLOCK_END - BLOCK_NVDATA))
        pt_bytes = make_partition_table(total_blocks, parts,
                                        kernel_payload=kernel_data)
        write_block(img, BLOCK_PT, pt_bytes)
        write_block(img, BLOCK_PT_MIRROR, pt_bytes)
        placements.append(('partition table', BLOCK_PT, len(pt_bytes)))
        placements.append(('partition table [mirror]',
                           BLOCK_PT_MIRROR, len(pt_bytes)))

    # Summary
    placements.sort(key=lambda x: x[1])
    print()
    print('{:<28} {:>5}  {:>10}  {:>6}'.format('File', 'Block', 'Size', 'Blocks'))
    print('-' * 55)
    for label, blk, size in placements:
        print('{:<28} {:>5}  {:>10}  {:>6}'.format(
            label, blk, size, nblocks(size)))
    print()
    print(f'total_blocks = {total_blocks}')
    print(f'fmc_flush will use this automatically via partition table.')


if __name__ == '__main__':
    main()
