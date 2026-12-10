/* SPDX-License-Identifier: MIT */

/**
 * @file nand_map.h
 * @brief Where each block of a NAND image goes, and which blocks the
 * bootloader may erase or program.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * An image block is its block number in nand.img, which is the physical
 * block on a NAND with no bad blocks.  Every partition has a fixed extent
 * of physical blocks, so where one lies never depends on bad blocks
 * outside it.  A fixed block is written where it is or not at all; a
 * kernel or rootfs block goes to the next good block of its extent.  The
 * calibration and settings extents are kept: only an explicit range erase
 * touches them.
 */

#ifndef NAND_MAP_H
#define NAND_MAP_H

#include <stdint.h>

#define NAND_NONE UINT32_MAX

enum nand_kind {
   NAND_FIXED,
   NAND_SKIP,
   NAND_KEPT,
};

struct nand_extent {
   uint32_t start;
   uint32_t end;
   enum nand_kind kind;
};

/* The extent holding block `blk`, or NULL at or past NAND_BLOCK_END. */
const struct nand_extent *nand_extent_of(uint32_t blk);

/* The physical block image block `img` goes to, or NAND_NONE: a fixed
 * block that is bad, a skipping extent out of good blocks, or a kept or
 * unused block. */
uint32_t nand_map(uint32_t img, int (*is_bad)(uint32_t));

/* Whether the bootloader may erase or program `phys` of its own accord. */
int nand_writable(uint32_t phys);

#endif /* NAND_MAP_H */
