// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file inttypes.h
 * @brief printf formats for the fixed-width types the bootloader prints.
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#ifndef INTTYPES_H
#define INTTYPES_H

#include <stdint.h>

/* The formats follow from how the compiler defines the types: uint32_t is
 * unsigned long on arm-none-eabi and unsigned int on arm-linux, and the
 * Makefile defines UINT32_IS_LONG for the first.  A compiler that defines
 * them otherwise fails to build here. */
#ifdef UINT32_IS_LONG
typedef char inttypes_u32_is_unsigned_long
    [__builtin_types_compatible_p(uint32_t, unsigned long) ? 1 : -1];
#define PRIu32 "lu"
#define PRIx32 "lx"
#define PRIX32 "lX"
#else
typedef char inttypes_u32_is_unsigned_int
    [__builtin_types_compatible_p(uint32_t, unsigned int) ? 1 : -1];
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#endif
typedef char inttypes_u64_is_unsigned_long_long
    [__builtin_types_compatible_p(uint64_t, unsigned long long) ? 1 : -1];
#define PRIu64 "llu"

#endif // INTTYPES_H
