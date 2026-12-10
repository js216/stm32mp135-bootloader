// SPDX-License-Identifier: MIT

/**
 * @file setup.h
 * @brief Driver and board low-level setup
 * @author Jakob Kastelic
 * @copyright 2025 Stanford Research Systems, Inc.
 */

#ifndef SETUP_H
#define SETUP_H

#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_ddr.h"
#include "stm32mp13xx_hal_pcd.h"
#include "stm32mp13xx_hal_sd.h"
#include "stm32mp13xx_hal_uart.h"

/* RCC_MP_RSTSCLRR as the boot ROM left it, read first thing in main(). */
extern uint32_t reset_flags;
const char *reset_cause(void);

void pmic_init(void);
void etzpc_init(void);
void gpio_init(void);
void uart4_init(void);
int uart4_rx_held_low(uint32_t ms);
void gic_init(void);
void mmu_init(void);
void usb_init(void);

#endif // SETUP_H

// end file setup.h
