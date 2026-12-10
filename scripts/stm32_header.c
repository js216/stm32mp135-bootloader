// SPDX-License-Identifier: MIT

/**
 * @file stm32_header.c
 * @brief Puts the 512-byte STM32 image header (version 2.0) that the
 * STM32MP13 boot ROM reads in front of a binary.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * The entry point is the ELF file's, and the load address is that of the
 * section named on the command line.  The header has no signature, and its
 * checksum is the sum of the binary's bytes.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 512U

static void fail(const char *what, const char *name)
{
   (void)fprintf(stderr, "stm32_header: %s: %s\n", name, what);
   exit(1);
}

/* Reads the whole of a file; its length goes in *n. */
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

static uint32_t get32(const uint8_t *p)
{
   return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
          (uint32_t)p[3] << 24;
}

static uint32_t get16(const uint8_t *p)
{
   return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static void put32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t)v;
   p[1] = (uint8_t)(v >> 8);
   p[2] = (uint8_t)(v >> 16);
   p[3] = (uint8_t)(v >> 24);
}

/* The entry point of a little-endian ELF32 file, and the address of its
 * section `want`. */
static void elf(const char *name, const char *want, uint32_t *entry,
                uint32_t *addr)
{
   size_t n, i;
   uint8_t *e = slurp(name, &n);
   uint32_t shoff, shentsize, shnum, names;

   if (n < 52 || memcmp(e, "\177ELF\1\1", 6))
      fail("not a little-endian ELF32 file", name);
   *entry    = get32(e + 24);
   shoff     = get32(e + 32);
   shentsize = get16(e + 46);
   shnum     = get16(e + 48);
   if (shentsize < 40 || shoff + (uint64_t)shnum * shentsize > n ||
       get16(e + 50) >= shnum)
      fail("bad section table", name);
   names = get32(e + shoff + get16(e + 50) * shentsize + 16);
   for (i = 0; i < shnum; i++) {
      const uint8_t *s = e + shoff + i * shentsize;
      size_t at        = (size_t)names + get32(s);

      if (at < n && memchr(e + at, 0, n - at) &&
          !strcmp((const char *)e + at, want)) {
         *addr = get32(s + 12);
         free(e);
         return;
      }
   }
   fail("no such section", want);
}

int main(int argc, char **argv)
{
   uint8_t h[HEADER] = {'S', 'T', 'M', 0x32};
   uint32_t entry, addr, sum = 0;
   size_t n, i;
   uint8_t *bin;
   FILE *out;

   if (argc != 5) {
      (void)fprintf(stderr, "usage: stm32_header ELF SECTION BIN OUT\n");
      return 2;
   }
   elf(argv[1], argv[2], &entry, &addr);
   bin = slurp(argv[3], &n);
   if (n > UINT32_MAX)
      fail("too large", argv[3]);
   for (i = 0; i < n; i++)
      sum += bin[i];

   /* bytes 4-67: the signature, zero since none is checked */
   put32(h + 68, sum);
   h[74] = 2; /* header version 2.0 */
   put32(h + 76, (uint32_t)n);
   put32(h + 80, entry);
   put32(h + 88, addr);
   put32(h + 100, 1U << 31);         /* extension flags */
   put32(h + 104, HEADER - 128);     /* the extension header's length */
   memcpy(h + 128, "ST\377\377", 4); /* padding extension header */
   put32(h + 132, HEADER - 128);

   out = fopen(argv[4], "wb");
   if (!out || fwrite(h, 1, HEADER, out) != HEADER ||
       fwrite(bin, 1, n, out) != n || fclose(out))
      fail("cannot write", argv[4]);
   printf("%s: %zu bytes at 0x%08X, entry 0x%08X, checksum 0x%08X\n", argv[4],
          n, (unsigned)addr, (unsigned)entry, (unsigned)sum);
   free(bin);
   return 0;
}
