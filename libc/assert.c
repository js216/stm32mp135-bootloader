// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file assert.c
 * @brief assert(), reporting through the bootloader's error_msg().
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#include <assert.h>

#include "debug.h"

void __assert_fail(const char *expr, const char *file, int line,
                   const char *func)
{
   (void)func;
   error_msg(file, line, expr);
}
