// SPDX-License-Identifier: MIT

/**
 * @file nandimage.c
 * @brief Builds a NAND flash image with the partition table the
 * bootloader reads.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * The layout is that of src/nand_pt.h.  Each part is padded with 0xFF to
 * whole blocks; the DTB and the partition table also go to their mirror
 * blocks.  With BLOAD_KERNEL_HASH_CHECK the table carries the SHA-256 of
 * the block-padded kernel, as fmc_bload computes it, or zeros without a
 * kernel.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nand_pt.h"
#include "sha256.h"

/* FMC_BLOCK_SIZE_PAGES pages of FMC_PAGE_SIZE_BYTES, as in board.h */
#define BLOCK (64U * 4096U)

struct placement {
   char *label;
   uint32_t block;
   size_t size;
};

static FILE *img;
static const char *img_name;
static struct placement placed[16];
static unsigned nplaced;

static const char usage[] =
    "usage: nandimage IMAGE --boot FILE [--splash FILE] [--dtb FILE] "
    "[--kernel FILE] [--rootfs FILE]\n";

static void fail(const char *what, const char *name)
{
   (void)fprintf(stderr, "nandimage: %s: %s\n", name, what);
   exit(1);
}

static void bad_usage(const char *what, const char *arg)
{
   (void)fprintf(stderr, "%snandimage: %s%s\n", usage, what, arg);
   exit(2);
}

static uint8_t *slurp(const char *name, size_t *n)
{
   FILE *f = fopen(name, "rb");
   uint8_t *b;
   long len;

   if (!f)
      fail("cannot open", name);
   if (fseek(f, 0, SEEK_END) || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET))
      fail("cannot size", name);
   b = malloc((size_t)len + 1);
   if (!b || fread(b, 1, (size_t)len, f) != (size_t)len)
      fail("cannot read", name);
   (void)fclose(f);
   *n = (size_t)len;
   return b;
}

static uint32_t nblocks(size_t n)
{
   return (uint32_t)((n + BLOCK - 1) / BLOCK);
}

static void write_block(uint32_t block, const uint8_t *data, size_t n)
{
   static uint8_t ff[BLOCK];
   size_t pad = (size_t)nblocks(n) * BLOCK - n;

   memset(ff, 0xFF, sizeof(ff));
   if (fseek(img, (long)block * (long)BLOCK, SEEK_SET) ||
       fwrite(data, 1, n, img) != n || fwrite(ff, 1, pad, img) != pad)
      fail("cannot write", img_name);
}

static void place(const char *path, const char *suffix, uint32_t block,
                  size_t size)
{
   const char *base    = strrchr(path, '/');
   struct placement *p = &placed[nplaced++];

   base     = base ? base + 1 : path;
   p->label = malloc(strlen(base) + strlen(suffix) + 1);
   if (!p->label)
      fail("out of memory", path);
   strcat(strcpy(p->label, base), suffix);
   p->block = block;
   p->size  = size;
}

static void put32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t)v;
   p[1] = (uint8_t)(v >> 8);
   p[2] = (uint8_t)(v >> 16);
   p[3] = (uint8_t)(v >> 24);
}

static void add_part(uint8_t *pt, const char *name, uint32_t start, uint32_t n)
{
   static uint32_t i;
   uint8_t *e =
       pt + offsetof(struct nand_pt, parts) + i * sizeof(struct nand_part);

   memcpy(e, name, strlen(name));
   put32(e + offsetof(struct nand_part, start_block), start);
   put32(e + offsetof(struct nand_part, num_blocks), n);
   put32(pt + offsetof(struct nand_pt, num_parts), ++i);
}

static void put_file(const char *path, uint32_t block, const uint8_t *data,
                     size_t n)
{
   write_block(block, data, n);
   place(path, "", block, n);
}

static int cmp_block(const void *a, const void *b)
{
   const struct placement *x = a, *y = b;

   return (x->block > y->block) - (x->block < y->block);
}

int main(int argc, char **argv)
{
   const char *boot = NULL, *splash = NULL, *dtb = NULL, *kernel = NULL,
              *rootfs                 = NULL;
   uint8_t pt[sizeof(struct nand_pt)] = {0};
   uint32_t total_blocks = NAND_BLOCK_ROOTFS, sum = 0;
   uint8_t *data;
   size_t n, i;
   int a;

   for (a = 1; a < argc; a++) {
      const char **opt = !strcmp(argv[a], "--boot")     ? &boot
                         : !strcmp(argv[a], "--splash") ? &splash
                         : !strcmp(argv[a], "--dtb")    ? &dtb
                         : !strcmp(argv[a], "--kernel") ? &kernel
                         : !strcmp(argv[a], "--rootfs") ? &rootfs
                                                        : NULL;

      if (!strcmp(argv[a], "-h") || !strcmp(argv[a], "--help")) {
         fputs(usage, stdout);
         return 0;
      }
      if (opt && a + 1 < argc)
         *opt = argv[++a];
      else if (opt)
         bad_usage("no FILE after ", argv[a]);
      else if (argv[a][0] == '-' || img_name)
         bad_usage("unknown argument ", argv[a]);
      else
         img_name = argv[a];
   }
   if (!img_name)
      bad_usage("no IMAGE", "");
   if (!boot)
      bad_usage("no --boot", "");

   img = fopen(img_name, "wb+");
   if (!img)
      fail("cannot open", img_name);

   data = slurp(boot, &n);
   write_block(NAND_BLOCK_BOOT, data, n);
   write_block(NAND_BLOCK_BOOT + 1, data, n);
   add_part(pt, "bootloader", NAND_BLOCK_BOOT, 2);
   place(boot, " [0]", NAND_BLOCK_BOOT, n);
   place(boot, " [1]", NAND_BLOCK_BOOT + 1, n);
   free(data);

   if (splash) {
      data = slurp(splash, &n);
      if (nblocks(n) > NAND_SPLASH_BLOCKS) {
         (void)fprintf(stderr,
                       "ERROR: splash is %u blocks, "
                       "SPLASH_BLOCKS=%u\n",
                       (unsigned)nblocks(n), NAND_SPLASH_BLOCKS);
         return 1;
      }
      put_file(splash, NAND_BLOCK_SPLASH, data, n);
      add_part(pt, "splash", NAND_BLOCK_SPLASH, NAND_SPLASH_BLOCKS);
      free(data);
   }

   if (dtb) {
      data = slurp(dtb, &n);
      if (nblocks(n) > 1) {
         (void)fprintf(stderr,
                       "ERROR: dtb is %u blocks, and it has "
                       "one\n",
                       (unsigned)nblocks(n));
         return 1;
      }
      put_file(dtb, NAND_BLOCK_DTB, data, n);
      write_block(NAND_BLOCK_DTB_MIRROR, data, n);
      add_part(pt, "dtb", NAND_BLOCK_DTB, nblocks(n));
      place(dtb, " [mirror]", NAND_BLOCK_DTB_MIRROR, n);
      free(data);
   }

   if (kernel) {
      data = slurp(kernel, &n);
      if (nblocks(n) > NAND_KERNEL_MAX_BLOCKS - 2) {
         (void)fprintf(stderr,
                       "ERROR: kernel is %u blocks, and the "
                       "last two of KERNEL_MAX_BLOCKS=%u hold "
                       "the PT and DTB mirrors\n",
                       (unsigned)nblocks(n), NAND_KERNEL_MAX_BLOCKS);
         return 1;
      }
      put_file(kernel, NAND_BLOCK_KERNEL, data, n);
      add_part(pt, "kernel", NAND_BLOCK_KERNEL, nblocks(n));
#if BLOAD_KERNEL_HASH_CHECK
      {
         size_t padded_n = (size_t)nblocks(n) * BLOCK;
         uint8_t *padded = malloc(padded_n + 1);

         if (!padded)
            fail("out of memory", kernel);
         memset(padded, 0xFF, padded_n);
         memcpy(padded, data, n);
         sha256(padded, (uint32_t)padded_n,
                pt + offsetof(struct nand_pt, kernel_sha256));
         free(padded);
      }
#endif
      free(data);
   }

   if (rootfs) {
      data = slurp(rootfs, &n);
      if (nblocks(n) > NAND_ROOTFS_BLOCKS) {
         (void)fprintf(stderr,
                       "ERROR: rootfs is %u blocks, "
                       "ROOTFS_BLOCKS=%u\n",
                       (unsigned)nblocks(n), NAND_ROOTFS_BLOCKS);
         return 1;
      }
      put_file(rootfs, NAND_BLOCK_ROOTFS, data, n);
      add_part(pt, "rootfs", NAND_BLOCK_ROOTFS, nblocks(n));
      total_blocks += nblocks(n);
      free(data);
   }

   add_part(pt, "ptable", NAND_BLOCK_PT, 1);
   add_part(pt, "cal", NAND_BLOCK_CAL, NAND_CAL_BLOCKS);
   add_part(pt, "nvdata", NAND_BLOCK_NVDATA,
            NAND_BLOCK_END - NAND_BLOCK_NVDATA);
   put32(pt + offsetof(struct nand_pt, magic), NAND_PT_MAGIC);
   put32(pt + offsetof(struct nand_pt, version), NAND_PT_VERSION);
   put32(pt + offsetof(struct nand_pt, total_blocks), total_blocks);
   for (i = 0; i < offsetof(struct nand_pt, checksum); i++)
      sum += pt[i];
   put32(pt + offsetof(struct nand_pt, checksum), sum);
   write_block(NAND_BLOCK_PT, pt, sizeof(pt));
   write_block(NAND_BLOCK_PT_MIRROR, pt, sizeof(pt));
   place("partition table", "", NAND_BLOCK_PT, sizeof(pt));
   place("partition table", " [mirror]", NAND_BLOCK_PT_MIRROR, sizeof(pt));
   if (fclose(img))
      fail("cannot write", img_name);

   qsort(placed, nplaced, sizeof(placed[0]), cmp_block);
   printf("\n%-28s %5s  %10s  %6s\n", "File", "Block", "Size", "Blocks");
   printf("-------------------------------------------------------\n");
   for (i = 0; i < nplaced; i++)
      printf("%-28s %5u  %10zu  %6u\n", placed[i].label,
             (unsigned)placed[i].block, placed[i].size,
             (unsigned)nblocks(placed[i].size));
   printf("\ntotal_blocks = %u\n", (unsigned)total_blocks);
   printf("fmc_flush will use this automatically via partition "
          "table.\n");
   return 0;
}
