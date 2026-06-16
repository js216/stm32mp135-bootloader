// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file clock.h
 * @brief RCC clock-tree setup and run-time source switching
 * @author Jakob Kastelic
 * @copyright 2025-2026 Jakob Kastelic
 */

#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

void sysclk_init(void);
void perclk_init(void);
void sysclk_switch_hse(void);
void lse_init(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);

#endif // CLOCK_H

// end file clock.h
