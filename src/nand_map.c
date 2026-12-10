/* SPDX-License-Identifier: MIT */

/**
 * @file nand_map.c
 * @brief Image-to-physical NAND block mapping.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#include "nand_map.h"
#include "board.h"

#if NAND_FLASH
#include "nand_pt.h"
#include <stddef.h>
#include <stdint.h>

static const struct nand_extent extents[] = {
    {NAND_BLOCK_BOOT,      NAND_BLOCK_SPLASH,    NAND_FIXED},
    {NAND_BLOCK_SPLASH,    NAND_BLOCK_PT,        NAND_FIXED},
    {NAND_BLOCK_PT,        NAND_BLOCK_DTB,       NAND_FIXED},
    {NAND_BLOCK_DTB,       NAND_BLOCK_KERNEL,    NAND_FIXED},
    {NAND_BLOCK_KERNEL,    NAND_BLOCK_PT_MIRROR, NAND_SKIP },
    {NAND_BLOCK_PT_MIRROR, NAND_BLOCK_ROOTFS,    NAND_FIXED},
    {NAND_BLOCK_ROOTFS,    NAND_BLOCK_CAL,       NAND_SKIP },
    {NAND_BLOCK_CAL,       NAND_BLOCK_NVDATA,    NAND_KEPT },
    {NAND_BLOCK_NVDATA,    NAND_BLOCK_END,       NAND_KEPT },
};

const struct nand_extent *nand_extent_of(uint32_t blk)
{
   for (size_t i = 0; i < sizeof(extents) / sizeof(extents[0]); i++)
      if (blk >= extents[i].start && blk < extents[i].end)
         return &extents[i];
   return NULL;
}

uint32_t nand_map(uint32_t img, int (*is_bad)(uint32_t))
{
   const struct nand_extent *e = nand_extent_of(img);
   if (e == NULL || e->kind == NAND_KEPT)
      return NAND_NONE;
   if (e->kind == NAND_FIXED)
      return is_bad(img) ? NAND_NONE : img;
   uint32_t k = img - e->start;
   for (uint32_t b = e->start; b < e->end; b++) {
      if (is_bad(b))
         continue;
      if (k == 0U)
         return b;
      k--;
   }
   return NAND_NONE;
}

int nand_writable(uint32_t phys)
{
   return phys < NAND_BLOCK_CAL;
}

#endif // NAND_FLASH

// end file nand_map.c
