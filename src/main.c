// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file main.c
 * @brief Application entry point
 * @author Jakob Kastelic
 * @copyright 2025 Jakob Kastelic
 */

#include "board.h"
#include "clock.h"
#include "cmd.h"
#include "ctp.h"
#include "ddr.h"
#include "eth.h"
#include "fmc.h"
#include "lcd.h"
#include "lmk.h"
#include "setup.h"
#include "splash.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_gpio.h"
#include <stdint.h>

#if !NAND_FLASH
#include "sd.h"
#endif

static void blink(void)
{
   static uint32_t last_blink = 0;
   uint32_t now               = HAL_GetTick();
   if (now - last_blink >= 1000) {
      last_blink = now;
      HAL_GPIO_TogglePin(GPIOA, GPIO_PIN_13);
   }
}

int main(void)
{
   /* Before sysclk_init(): HAL_RCC_DeInit() clears the flags. */
   reset_flags = RCC->MP_RSTSCLRR;
   HAL_Init();
   sysclk_init();
   pmic_init();
   perclk_init();
   uart4_init();
   etzpc_init();
   gic_init();
   gpio_init();
   lmk_init();
   sysclk_switch_hse();
   ddr_init();
   mmu_init();
   /* Black before the backlight comes up, or the panel shows whatever DDR
    * powered on holding. */
   lcd_color(0, 0, 0, 0);
   lcd_init();
#if LCD_DISPLAY
   ctp_init();
#endif
   fmc_init();
   splash_init();
#if !NAND_FLASH
   sd_init();
#endif
   blink();
   cmd_init();
   cmd_autoboot();
   eth_init();
   usb_init();

   while (1) {
      cmd_poll();
      blink();
   }

   return 0;
}

// end file main.c
