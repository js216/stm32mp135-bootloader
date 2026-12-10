// SPDX-License-Identifier: MIT

/**
 * @file dtb.c
 * @brief In-memory DTB patching
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#include "dtb.h"
#include "board.h"
#include "defaults.h"
#include "printf.h"
#include <stdint.h>
#include <string.h>

/* FDT token values (structure block, big-endian). */
#define FDT_MAGIC      0xD00DFEEDU
#define FDT_BEGIN_NODE 1U
#define FDT_END_NODE   2U
#define FDT_PROP       3U
#define FDT_NOP        4U
#define FDT_END        9U

static inline uint32_t fdt_be32(const uint32_t *p)
{
   const uint8_t *b = (const uint8_t *)p;
   return ((uint32_t)b[0] << 24U) | ((uint32_t)b[1] << 16U) |
          ((uint32_t)b[2] << 8U) | (uint32_t)b[3];
}

static inline void fdt_put_be32(uint32_t *p, uint32_t v)
{
   uint8_t *b = (uint8_t *)p;
   b[0]       = (uint8_t)(v >> 24U);
   b[1]       = (uint8_t)(v >> 16U);
   b[2]       = (uint8_t)(v >> 8U);
   b[3]       = (uint8_t)v;
}

/* The length word of property `name` in /chosen of the DTB at DEF_DTB_ADDR,
 * its data following the name offset; NULL if the DTB or the property is
 * missing. */
static uint32_t *chosen_prop(const char *name)
{
   uint32_t *fdt = (uint32_t *)DEF_DTB_ADDR;

   if (fdt_be32(fdt) != FDT_MAGIC) {
      my_printf("dtb: bad FDT magic\r\n");
      return NULL;
   }

   /* FDT header layout (each field is one big-endian uint32):
    *  [0] magic  [1] totalsize  [2] off_dt_struct  [3] off_dt_strings ... */
   const char *strtab = (const char *)fdt + fdt_be32(fdt + 3);
   uint32_t *p        = (uint32_t *)((uint8_t *)fdt + fdt_be32(fdt + 2));
   int depth          = 0;
   int chosen         = 0; /* 1 while inside /chosen */

   for (;;) {
      const uint32_t tok = fdt_be32(p++);

      if (tok == FDT_BEGIN_NODE) {
         const char *node = (const char *)p;
         if ((depth == 1) && (strcmp(node, "chosen") == 0))
            chosen = 1;
         depth++;
         p += (strlen(node) + 4U) / 4U;
      } else if (tok == FDT_END_NODE) {
         depth--;
         if (depth == 1)
            chosen = 0;
      } else if (tok == FDT_PROP) {
         const uint32_t plen = fdt_be32(p);
         if (chosen && (depth == 2) &&
             (strcmp(strtab + fdt_be32(p + 1), name) == 0))
            return p;
         p += 2U + (plen + 3U) / 4U;
      } else if (tok != FDT_NOP) {
         return NULL; /* FDT_END or a token no DTB holds */
      }
   }
}

int dtb_append_bootarg(const char *arg)
{
   uint32_t *fdt   = (uint32_t *)DEF_DTB_ADDR;
   uint32_t *bargs = chosen_prop("bootargs");

   if (bargs == NULL) {
      my_printf("dtb: no bootargs in /chosen, \"%s\" not added\r\n", arg);
      return -1;
   }

   /* The property grows in place: everything after it in the structure
    * block, and the strings block behind that, moves up by `grow`. */
   const uint32_t plen  = fdt_be32(bargs);
   const uint32_t nlen  = plen + 1U + (uint32_t)strlen(arg);
   const uint32_t grow  = ((nlen + 3U) & ~3U) - ((plen + 3U) & ~3U);
   uint8_t *data        = (uint8_t *)(bargs + 2);
   uint8_t *tail        = data + ((plen + 3U) & ~3U);
   const uint32_t total = fdt_be32(fdt + 1);
   uint8_t *end         = (uint8_t *)fdt + total;

   for (uint8_t *q = end; q-- > tail;)
      q[grow] = *q;
   data[plen - 1U] = ' ';
   memcpy(data + plen, arg, nlen - plen);
   memset(data + nlen, 0, (size_t)(tail + grow - (data + nlen)));

   fdt_put_be32(bargs, nlen);
   fdt_put_be32(fdt + 1, total + grow);
   fdt_put_be32(fdt + 3, fdt_be32(fdt + 3) + grow); /* off_dt_strings */
   fdt_put_be32(fdt + 9, fdt_be32(fdt + 9) + grow); /* size_dt_struct */
   return 0;
}

#if NAND_FLASH

/*
 * Remove UBI boot tokens from bootargs string in-place.
 * Drops: "ubi.mtd=rootfs", "root=ubi0:rootfs", "rootfstype=ubifs".
 * Preserves all other tokens (e.g. "clk_ignore_unused").
 * The string may only shrink, so patching in-place is safe.
 */
static void strip_ubi_bootargs(char *args)
{
   static const char *const drop[] = {
       "ubi.mtd=rootfs",
       "root=ubi0:rootfs",
       "rootfstype=ubifs",
       NULL,
   };

   char buf[256];
   char *out       = buf;
   const char *end = buf + sizeof(buf) - 1U;
   int need_space  = 0;

   char *tok = args;
   while (*tok != '\0') {
      /* skip leading spaces */
      while (*tok == ' ')
         tok++;
      if (*tok == '\0')
         break;

      /* find end of token */
      const char *ts = tok;
      while (*tok != ' ' && *tok != '\0')
         tok++;
      const size_t tlen = (size_t)(tok - ts);

      /* check if token should be dropped */
      int drop_it = 0;
      for (int i = 0; drop[i] != NULL; i++) {
         if (strlen(drop[i]) == tlen && strncmp(ts, drop[i], tlen) == 0) {
            drop_it = 1;
            break;
         }
      }
      if (drop_it)
         continue;

      /* append to output */
      if (need_space && out < end)
         *out++ = ' ';
      size_t copy = tlen;
      if ((size_t)(end - out) < copy)
         copy = (size_t)(end - out);
      memcpy(out, ts, copy);
      out += copy;
      need_space = 1;
   }
   *out = '\0';

   /* write back and zero-pad the remainder */
   const size_t new_len = (size_t)(out - buf);
   memcpy(args, buf, new_len + 1U);
}

static int set_addr(const char *name, uint32_t addr)
{
   uint32_t *p = chosen_prop(name);

   if (p == NULL) {
      my_printf("dtb: no %s in /chosen -- add it to .dts\r\n", name);
      return -1;
   }
   if (fdt_be32(p) == 8U) {
      fdt_put_be32(p + 2, 0U);
      fdt_put_be32(p + 3, addr);
   } else {
      fdt_put_be32(p + 2, addr);
   }
   return 0;
}

int dtb_patch_initrd(uint32_t initrd_start, uint32_t initrd_end)
{
   if ((set_addr("linux,initrd-start", initrd_start) != 0) ||
       (set_addr("linux,initrd-end", initrd_end) != 0))
      return -1;

   uint32_t *bargs = chosen_prop("bootargs");
   if (bargs == NULL) {
      my_printf("dtb: bootargs not found in /chosen\r\n");
      return -1;
   }
   strip_ubi_bootargs((char *)(bargs + 2));

   my_printf("dtb_patch: initrd 0x%08lx-0x%08lx\r\n",
             (unsigned long)initrd_start, (unsigned long)initrd_end);
   return 0;
}

#endif /* NAND_FLASH */

// end file dtb.c
