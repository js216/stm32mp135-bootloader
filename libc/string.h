// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file string.h
 * @brief The string functions the bootloader uses, its own.
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#ifndef STRING_H
#define STRING_H

#include <stddef.h>
#include <sys/cdefs.h>

void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strncpy(char *restrict dst, const char *restrict src, size_t n);
char *strchr(const char *s, int c);

#endif // STRING_H
