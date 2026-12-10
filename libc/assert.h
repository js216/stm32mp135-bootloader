// SPDX-License-Identifier: MIT

/**
 * @file assert.h
 * @brief assert(), reporting through the bootloader's error_msg().
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef ASSERT_H
#define ASSERT_H

void __assert_fail(const char *expr, const char *file, int line,
                   const char *func);

#define assert(e)                                                              \
   ((e) ? (void)0 : __assert_fail(#e, __FILE__, __LINE__, __func__))

#endif // ASSERT_H
