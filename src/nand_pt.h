/* SPDX-License-Identifier: BSD-3-Clause */

/**
 * @file nand_pt.h
 * @brief NAND partition table layout (shared between firmware and
 * nandimage.py).
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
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
 *   142-157 calibration (UBI), never written by the bootloader
 *   158-255 settings (UBI), never written by the bootloader
 */

#ifndef NAND_PT_H
#define NAND_PT_H

#include <stdint.h>

#define NAND_PT_MAGIC     0x4E414E44U /* "NAND" */
#define NAND_PT_VERSION   1U
#define NAND_PT_MAX_PARTS 8U

/* Build-time gate for the SHA-256 kernel-image verification path.
 *
 * When defined to 1, `fmc_bload` recomputes a SHA-256 digest over the
 * block-padded kernel payload at DEF_LINUX_ADDR and refuses to boot if
 * it does not match the on-flash `kernel_sha256[32]` field below. On
 * mismatch the UART prints `kernel: hash mismatch` followed by
 * `bload: refused`, so a subsequent `jump` reports `jump: no kernel
 * loaded`.
 *
 * The macro stays at 0 by default so the entire compute+compare path
 * (the gated `kernel_sha256` field, the gated stub in fmc.c, and the
 * gated call site in fmc_bload) is stripped by the preprocessor and
 * the on-flash PT layout and bootloader binary md5 are unchanged. A
 * later mission section flips this to 1 once `nandimage.py` is
 * teaching the on-flash PT struct to carry the digest.
 */
#define BLOAD_KERNEL_HASH_CHECK 1

#define NAND_BLOCK_BOOT   0U /* bootloader (primary + redundant, 2 blocks) */
#define NAND_BLOCK_SPLASH 2U /* boot logo and font */
#define NAND_SPLASH_BLOCKS 2U /* one block spare for a larger logo */
#define NAND_BLOCK_PT     4U /* partition table */
#define NAND_BLOCK_DTB    5U /* device tree blob */
#define NAND_BLOCK_KERNEL 6U /* kernel image */
#define NAND_KERNEL_MAX_BLOCKS                                                 \
   40U /* reserved for kernel; rootfs follows after */
#define NAND_BLOCK_ROOTFS                                                      \
   (NAND_BLOCK_KERNEL + NAND_KERNEL_MAX_BLOCKS) /* 46 */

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

/* Total size: 4+4+4+4 + 8*24 + 4 = 212 bytes; fits in one NAND page.
 *
 * When BLOAD_KERNEL_HASH_CHECK is enabled, a 32-byte digest field
 * `uint8_t kernel_sha256[32];` is reserved just before the trailing
 * `checksum`. fmc_bload recomputes SHA-256 over the kernel payload
 * loaded into DDR at DEF_LINUX_ADDR and refuses to continue (logging
 * `kernel: hash mismatch`) when it does not match this stored digest.
 * The default build keeps the macro at 0 so the field is dropped by
 * the preprocessor and the struct layout stays byte-identical to its
 * iter-43 form (212 bytes).
 */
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
