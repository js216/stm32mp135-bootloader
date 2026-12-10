// SPDX-License-Identifier: MIT

/**
 * @file sdimage.c
 * @brief Builds an SD card image: the files at fixed LBAs where they fit,
 * then the partitions, each listed in an MBR.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * The first file goes to LBA 128, the second to 640 and the third to 896,
 * each moved up past the one before if it does not fit; any later file and
 * every partition follows the one before.  Each region is padded with zeros
 * to whole sectors, and --pad SIZE (512, 64K, 2M, 0x400) reserves room
 * after the file or partition it follows.
 */

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR 512U

struct item {
   const char *path;
   uint64_t pad;
   uint64_t lba;
   uint64_t size;
};

static FILE *img;

static void fail(const char *what, const char *name)
{
   (void)fprintf(stderr, "error: %s '%s'\n", what, name);
   exit(1);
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

static const char *base(const char *path)
{
   const char *s = strrchr(path, '/');

   return s ? s + 1 : path;
}

/* A size such as 512, 64K, 2M or 0x400: decimal without leading zeros or
 * 0x hex, then an optional K or M. */
static uint64_t parse_size(const char *text)
{
   static const char digits[] = "0123456789abcdef";
   size_t n                   = strlen(text);
   const char *d              = text, *end;
   uint64_t mult = 1, v = 0, base = 10;

   if (n && strchr("kK", text[n - 1]))
      mult = 1024;
   else if (n && strchr("mM", text[n - 1]))
      mult = 1024 * 1024;
   end = text + n - (mult > 1);
   if (end - d > 2 && d[0] == '0' && (d[1] == 'x' || d[1] == 'X')) {
      base = 16;
      d += 2;
   } else if (d == end || (end - d > 1 && d[0] == '0')) {
      fail("cannot parse size", text);
   }
   for (; d < end; d++) {
      uint64_t c =
          (uint64_t)(strchr(digits, tolower((unsigned char)*d)) - digits);

      if (c >= base || v > (UINT64_MAX - c) / base)
         fail("cannot parse size", text);
      v = v * base + c;
   }
   if (v > UINT64_MAX / mult)
      fail("cannot parse size", text);
   return v * mult;
}

/* Writes data at the LBA, then zeros for the pad and up to a whole sector.
 * Returns the bytes taken. */
static uint64_t write_at(const char *name, uint64_t lba, const uint8_t *data,
                         size_t n, uint64_t pad)
{
   static const uint8_t zero[SECTOR];
   uint64_t size = (n + pad + SECTOR - 1) / SECTOR * SECTOR;
   uint64_t left = size - n;

   if (fseek(img, (long)(lba * SECTOR), SEEK_SET) ||
       fwrite(data, 1, n, img) != n)
      fail("cannot write", name);
   while (left) {
      size_t k = left < SECTOR ? (size_t)left : SECTOR;

      if (fwrite(zero, 1, k, img) != k)
         fail("cannot write", name);
      left -= k;
   }
   return size;
}

static uint64_t place(uint64_t preferred, uint64_t current, const char *name)
{
   if (preferred >= current)
      return preferred;
   printf("warning: %s cannot be placed at preferred LBA %llu, "
          "using %llu instead\n",
          name, (unsigned long long)preferred, (unsigned long long)current);
   return current;
}

static void put32(uint8_t *p, uint64_t v)
{
   p[0] = (uint8_t)v;
   p[1] = (uint8_t)(v >> 8);
   p[2] = (uint8_t)(v >> 16);
   p[3] = (uint8_t)(v >> 24);
}

static void print_row(const struct item *it)
{
   printf("%-25s %-8llu %-10llu %-8llu\n", base(it->path),
          (unsigned long long)it->lba, (unsigned long long)it->size,
          (unsigned long long)(it->size / SECTOR));
}

int main(int argc, char **argv)
{
   static const uint64_t preferred[] = {128, 640, 896};
   struct item *files, *parts, *last = NULL;
   size_t nf = 0, np = 0, i, n;
   uint64_t lba      = 0;
   int saw_partition = 0, a = 2;
   uint8_t mbr[SECTOR] = {0};

   if (argc < 3) {
      printf("Usage: sdimage image.img file1 [--pad SIZE] "
             "[file2 ...] [--partition part1 [--pad SIZE] ...]\n");
      printf("       --pad reserves slack after the preceding "
             "file or partition\n");
      return 1;
   }
   files = calloc((size_t)argc, sizeof(*files));
   parts = calloc((size_t)argc, sizeof(*parts));
   if (!files || !parts)
      fail("out of memory building", argv[1]);

   while (a < argc) {
      if (!strcmp(argv[a], "--partition")) {
         saw_partition = 1;
         for (a++; a < argc && strncmp(argv[a], "--", 2); a++) {
            last       = &parts[np++];
            last->path = argv[a];
         }
      } else if (!strcmp(argv[a], "--pad")) {
         if (!last) {
            (void)fprintf(stderr, "error: --pad must "
                                  "follow a file or a partition\n");
            return 1;
         }
         if (a + 1 >= argc) {
            (void)fprintf(stderr, "error: --pad needs a size\n");
            return 1;
         }
         last->pad = parse_size(argv[a + 1]);
         a += 2;
      } else {
         if (saw_partition)
            printf("warning: non-partition file '%s' comes "
                   "after --partition; this may overlap "
                   "partition space\n",
                   argv[a]);
         last       = &files[nf++];
         last->path = argv[a++];
      }
   }

   img = fopen(argv[1], "wb+");
   if (!img)
      fail("cannot write", argv[1]);

   for (i = 0; i < nf; i++) {
      uint8_t *data = slurp(files[i].path, &n);

      files[i].lba  = i == 0  ? preferred[0]
                      : i < 3 ? place(preferred[i], lba, base(files[i].path))
                              : lba;
      files[i].size = write_at(argv[1], files[i].lba, data, n, files[i].pad);
      lba           = files[i].lba + files[i].size / SECTOR;
      free(data);
   }
   for (i = 0; i < np; i++) {
      uint8_t *data = slurp(parts[i].path, &n);

      parts[i].lba  = lba;
      parts[i].size = write_at(argv[1], lba, data, n, parts[i].pad);
      lba += parts[i].size / SECTOR;
      free(data);
   }

   if (np) {
      for (i = 0; i < np; i++) {
         uint8_t *e = mbr + 446 + i * 16;

         if (i >= 4) {
            printf("warning: only 4 partitions supported, "
                   "skipping %s\n",
                   base(parts[i].path));
            continue;
         }
         e[4] = 0x83; /* Linux */
         put32(e + 8, parts[i].lba);
         put32(e + 12, parts[i].size / SECTOR);
      }
      mbr[510] = 0x55;
      mbr[511] = 0xAA;
      if (fseek(img, 0, SEEK_SET) || fwrite(mbr, 1, SECTOR, img) != SECTOR)
         fail("cannot write", argv[1]);
   }
   if (fclose(img))
      fail("cannot write", argv[1]);

   printf("\n%-25s %-8s %-10s %-8s\n", "File", "LBA", "Size", "Blocks");
   printf("-------------------------------------------------------\n");
   for (i = 0; i < nf; i++)
      print_row(&files[i]);
   for (i = 0; i < np; i++)
      print_row(&parts[i]);
   return 0;
}
