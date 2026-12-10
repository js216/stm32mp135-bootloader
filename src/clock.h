// SPDX-License-Identifier: MIT

/**
 * @file clock.h
 * @brief RCC clock-tree setup and run-time source switching
 * @author Jakob Kastelic
 * @copyright 2025-2026 Stanford Research Systems, Inc.
 */

#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

void sysclk_init(void);
void perclk_init(void);
/** Re-base the PLLs onto HSE and drop HSI.  Returns 0 on success, -1 if HSE
 *  never becomes ready (in which case nothing is changed and the system
 *  stays on HSI).  Non-fatal by design: manual clock bring-up must be able
 *  to fail without wedging the prompt. */
int sysclk_switch_hse(void);

/** "hse_switch" console command wrapper around sysclk_switch_hse(). */
void hse_switch(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void lse_init(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);

#endif // CLOCK_H

// end file clock.h
