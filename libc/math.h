// SPDX-License-Identifier: MIT

/**
 * @file math.h
 * @brief What the bootloader takes from math.h: isnan, which the compiler
 *        knows, for printf.c, and float_t for the ST system code.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef MATH_H
#define MATH_H

#define isnan(x) __builtin_isnan(x)

/* C99 7.12: float_t is float when float operations are evaluated in float. */
#if __FLT_EVAL_METHOD__ != 0
#error "float_t is float only when __FLT_EVAL_METHOD__ is 0"
#endif
typedef float float_t;

#endif // MATH_H
