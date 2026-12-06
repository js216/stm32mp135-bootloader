// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file string.c
 * @brief The string functions the bootloader uses, its own.
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#include <stdint.h>
#include <string.h>

/* The compiler turns a copying or filling loop into a call to memcpy or
 * memset, which here would be the function calling itself. */
#ifdef __clang__
#define NO_LIBCALLS __attribute__((no_builtin))
#else
#define NO_LIBCALLS                                                            \
   __attribute__((optimize("no-tree-loop-distribute-patterns")))
#endif

NO_LIBCALLS void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
   uint8_t *d       = dst;
   const uint8_t *s = src;

   /* Words where both ends are aligned alike: the DDR and MSC buffers are
    * megabytes. */
   if ((((uintptr_t)d ^ (uintptr_t)s) & 3U) == 0U) {
      while (n && ((uintptr_t)d & 3U)) {
         *d++ = *s++;
         n--;
      }
      uint32_t *dw       = (uint32_t *)(uintptr_t)d;
      const uint32_t *sw = (const uint32_t *)(uintptr_t)s;
      for (; n >= 4U; n -= 4U)
         *dw++ = *sw++;
      d = (uint8_t *)dw;
      s = (const uint8_t *)sw;
   }
   while (n--)
      *d++ = *s++;
   return dst;
}

NO_LIBCALLS void *memset(void *dst, int c, size_t n)
{
   uint8_t *d       = dst;
   const uint8_t b  = (uint8_t)c;
   const uint32_t w = 0x01010101U * b;

   while (n && ((uintptr_t)d & 3U)) {
      *d++ = b;
      n--;
   }
   uint32_t *dw = (uint32_t *)(uintptr_t)d;
   for (; n >= 4U; n -= 4U)
      *dw++ = w;
   d = (uint8_t *)dw;
   while (n--)
      *d++ = b;
   return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
   const uint8_t *p = a;
   const uint8_t *q = b;

   for (; n; n--, p++, q++)
      if (*p != *q)
         return (*p < *q) ? -1 : 1;
   return 0;
}

size_t strlen(const char *s)
{
   const char *p = s;

   while (*p)
      p++;
   return (size_t)(p - s);
}

int strcmp(const char *a, const char *b)
{
   while (*a && (*a == *b)) {
      a++;
      b++;
   }
   return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
   for (; n; n--, a++, b++) {
      if (*a != *b)
         return (int)(unsigned char)*a - (int)(unsigned char)*b;
      if (!*a)
         return 0;
   }
   return 0;
}

NO_LIBCALLS char *strncpy(char *restrict dst, const char *restrict src,
                          size_t n)
{
   size_t i = 0;

   for (; i < n && src[i]; i++)
      dst[i] = src[i];
   for (; i < n; i++)
      dst[i] = '\0';
   return dst;
}

char *strchr(const char *s, int c)
{
   const char ch = (char)c;

   for (;; s++) {
      if (*s == ch)
         return (char *)s;
      if (!*s)
         return NULL;
   }
}
