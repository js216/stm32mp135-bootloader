/* SPDX-License-Identifier: MIT */

/**
 * @file nand_pt.h
 * @brief NAND partition table layout (shared between firmware and
 * scripts/nandimage.c).
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * Block layout, all below 64 MiB (block 256):
 *   0       bootloader primary   (ROM scans blocks 0..3 for STM32 header)
 *   1       bootloader redundant
 *   2-3     splash logo and font
 *   4       partition table      (this struct, first page of block)
 *   5       DTB
 *   6-43    kernel, skipping bad blocks within
 *   44, 45  partition table and DTB mirrors
 *   46-141  rootfs (UBI), skipping bad blocks within
 *   142-157 calibration, never written by the bootloader; not yet formatted
 *   158-255 settings, never written by the bootloader; not yet formatted
 */

#ifndef NAND_PT_H
#define NAND_PT_H

#include <stdint.h>

#define NAND_PT_MAGIC     0x4E414E44U /* "NAND" */
#define NAND_PT_VERSION   1U
#define NAND_PT_MAX_PARTS 8U

/* At 1, `fmc_bload` recomputes a SHA-256 digest over the block-padded
 * kernel payload at DEF_LINUX_ADDR and refuses to boot if it does not
 * match the table's `kernel_sha256[32]`: the UART prints `kernel: hash
 * mismatch` and `bload: refused`.  At 0 the digest field and its check
 * are left out. */
#define BLOAD_KERNEL_HASH_CHECK 1

#define NAND_BLOCK_BOOT    0U /* bootloader (primary + redundant, 2 blocks) */
#define NAND_BLOCK_SPLASH  2U /* boot logo and font */
#define NAND_SPLASH_BLOCKS 2U /* one block spare for a larger logo */
#define NAND_BLOCK_PT      4U /* partition table */
#define NAND_BLOCK_DTB     5U /* device tree blob */
#define NAND_BLOCK_KERNEL  6U /* kernel image */
/* Reserved for the kernel; the rootfs follows, at block 46. */
#define NAND_KERNEL_MAX_BLOCKS 40U
#define NAND_BLOCK_ROOTFS      (NAND_BLOCK_KERNEL + NAND_KERNEL_MAX_BLOCKS)

/* Redundant PT/DTB mirror slots at the tail of the kernel reservation
 * (blocks 44 + 45, just before the rootfs region at block 46), read by
 * physical block number. */
#define NAND_BLOCK_PT_MIRROR  (NAND_BLOCK_ROOTFS - 2U) /* 44 */
#define NAND_BLOCK_DTB_MIRROR (NAND_BLOCK_ROOTFS - 1U) /* 45 */

#define NAND_ROOTFS_BLOCKS 96U
#define NAND_BLOCK_CAL     (NAND_BLOCK_ROOTFS + NAND_ROOTFS_BLOCKS) /* 142 */
#define NAND_CAL_BLOCKS    16U
#define NAND_BLOCK_NVDATA  (NAND_BLOCK_CAL + NAND_CAL_BLOCKS) /* 158 */
#define NAND_BLOCK_END     256U /* nothing at or above it is used */

struct nand_part {
   char name[16];
   uint32_t start_block;
   uint32_t num_blocks;
};

/* 4+4+4+4 + 8*24 + 4 = 212 bytes, and 244 with BLOAD_KERNEL_HASH_CHECK's
 * 32-byte kernel digest before the checksum; one NAND page holds it. */
struct nand_pt {
   uint32_t magic;
   uint32_t version;
   uint32_t total_blocks; /* total used blocks; default n for fmc_flush */
   uint32_t num_parts;
   struct nand_part parts[NAND_PT_MAX_PARTS];
#if BLOAD_KERNEL_HASH_CHECK
   /* SHA-256 digest of the block-padded kernel payload. When the gate
    * is 1 fmc_bload logs `kernel: hash mismatch` on a digest miss. */
   uint8_t kernel_sha256[32];
#endif
   uint32_t checksum; /* sum of all preceding bytes, mod 2^32 */
};

#endif /* NAND_PT_H */
