// SPDX-License-Identifier: MIT

/**
 * @file inttypes.h
 * @brief printf formats for the fixed-width types the bootloader prints.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef INTTYPES_H
#define INTTYPES_H

#include <stdint.h>

/* The formats of the types in libc/stdint.h. */

#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"
#define PRIu64 "llu"

#endif // INTTYPES_H
