// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file lcd.c
 * @brief LCD display and CTP touch control.
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#include "lcd.h"

#include "board.h"

#if LCD_DISPLAY

#include "ctp.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_gpio_ex.h"
#include "stm32mp13xx_hal_rcc.h"
#include <stddef.h>
#include <stdint.h>

struct lcd_pin_cfg {
   GPIO_TypeDef *port;
   uint16_t pin;
   uint32_t af;
};

/* global variables */

/* TIM1 CH3N drives the backlight.
 *
 * The values are the ones Linux's pwm-backlight ends up writing for this
 * panel at its default brightness.  Handing the timer over already in that
 * state leaves the driver nothing to change, so the backlight does not dip
 * while it takes over. */
#define BL_PSC   4U
#define BL_ARR   0xEE33U
#define BL_CCMR2 0x68U   /* OC3M = PWM mode 1, preloaded */
#define BL_CCER  0x500U  /* CC3E | CC3NE, both active high */

/* The driver writes the compare as the period minus the duty, so zero is
 * full brightness.  The panel runs at full from here until userspace has a
 * setting to apply: every state Linux passes through while it takes the
 * timer over is full too, so none of them shows. */
#define BL_CCR3_FULL 0U

static void lcd_backlight_set(uint32_t pct)
{
   if (pct > 100U)
      pct = 100U;

   TIM1->CCR3 = ((BL_ARR + 1U) / 100U) * (100U - pct);
}

static void lcd_backlight_init(void)
{
   __HAL_RCC_TIM1_CLK_ENABLE();

   GPIO_InitTypeDef gpio;
   gpio.Pin       = LCD_BL_PIN;
   gpio.Mode      = GPIO_MODE_AF_PP;
   gpio.Pull      = GPIO_NOPULL;
   gpio.Speed     = GPIO_SPEED_FREQ_LOW;
   gpio.Alternate = GPIO_AF1_TIM1;
   HAL_GPIO_Init(LCD_BL_PORT, &gpio);

   TIM1->CR1   = 0U;
   TIM1->PSC   = BL_PSC;
   TIM1->ARR   = BL_ARR;
   TIM1->CCMR2 = BL_CCMR2;
   TIM1->CCER  = BL_CCER;
   TIM1->BDTR  = TIM_BDTR_MOE;
   TIM1->CCR3 = BL_CCR3_FULL;
   TIM1->EGR   = TIM_EGR_UG;
   TIM1->CR1   = TIM_CR1_ARPE | TIM_CR1_CEN;
}

static void lcd_panel_pin_setup(void)
{
   static const struct lcd_pin_cfg pins[] = {
       {LCD_CLK_PORT,   LCD_CLK_PIN,   LCD_CLK_AF  },
       {LCD_HSYNC_PORT, LCD_HSYNC_PIN, LCD_HSYNC_AF},
       {LCD_VSYNC_PORT, LCD_VSYNC_PIN, LCD_VSYNC_AF},
       {LCD_DE_PORT,    LCD_DE_PIN,    LCD_DE_AF   },
       {LCD_R3_PORT,    LCD_R3_PIN,    LCD_R3_AF   },
       {LCD_R4_PORT,    LCD_R4_PIN,    LCD_R4_AF   },
       {LCD_R5_PORT,    LCD_R5_PIN,    LCD_R5_AF   },
       {LCD_R6_PORT,    LCD_R6_PIN,    LCD_R6_AF   },
       {LCD_R7_PORT,    LCD_R7_PIN,    LCD_R7_AF   },
       {LCD_G2_PORT,    LCD_G2_PIN,    LCD_G2_AF   },
       {LCD_G3_PORT,    LCD_G3_PIN,    LCD_G3_AF   },
       {LCD_G4_PORT,    LCD_G4_PIN,    LCD_G4_AF   },
       {LCD_G5_PORT,    LCD_G5_PIN,    LCD_G5_AF   },
       {LCD_G6_PORT,    LCD_G6_PIN,    LCD_G6_AF   },
       {LCD_G7_PORT,    LCD_G7_PIN,    LCD_G7_AF   },
       {LCD_B3_PORT,    LCD_B3_PIN,    LCD_B3_AF   },
       {LCD_B4_PORT,    LCD_B4_PIN,    LCD_B4_AF   },
       {LCD_B5_PORT,    LCD_B5_PIN,    LCD_B5_AF   },
       {LCD_B6_PORT,    LCD_B6_PIN,    LCD_B6_AF   },
       {LCD_B7_PORT,    LCD_B7_PIN,    LCD_B7_AF   },
   };

   GPIO_InitTypeDef gpio;
   gpio.Mode  = GPIO_MODE_AF_PP;
   gpio.Pull  = GPIO_NOPULL;
   /* The DTS drives this bus at slew-rate 0; twenty lines switching together
    * at 24 MHz ring badly at anything faster. */
   gpio.Speed = GPIO_SPEED_FREQ_LOW;

   for (size_t i = 0; i < (sizeof(pins) / sizeof(pins[0])); i++) {
      gpio.Pin       = pins[i].pin;
      gpio.Alternate = pins[i].af;
      HAL_GPIO_Init(pins[i].port, &gpio);
   }
}

/* One fixed mode, programmed by register: the whole FSBL has to fit the
 * SYSRAM the ROM loads it into. */
#define TIM_HS   (LCD_HSYNC - 1U)
#define TIM_VS   (LCD_VSYNC - 1U)
#define TIM_AHBP (LCD_HSYNC + LCD_HBP - 1U)
#define TIM_AVBP (LCD_VSYNC + LCD_VBP - 1U)
#define TIM_AAW  (LCD_WIDTH + TIM_AHBP)
#define TIM_AAH  (LCD_HEIGHT + TIM_AVBP)
#define TIM_TW   (TIM_AAW + LCD_HFP)
#define TIM_TH   (TIM_AAH + LCD_VFP)

/* This LTDC does not use the classic pixel-format encoding: 2 there is
 * RGBA8888, which fetches four bytes a pixel from a buffer holding two.
 * RGB565 carries no alpha, so the layer blends on the constant one. */
#define LTDC_PF_RGB565 4U
#define LTDC_BF_CA     0x00000405U

/* Global configuration 2 carries the log2 of the AXI bus width in bytes.
 * The controller fetches whole bus beats, so a line is that much longer
 * than its pixels; short-changing it makes the DMA restart mid-line. */
#define LTDC_GC2R (*(volatile uint32_t *)(LTDC_BASE + 0x20U))

static void lcd_panel_init(void)
{
   lcd_panel_pin_setup();

   __HAL_RCC_LTDC_CLK_ENABLE();
   __HAL_RCC_LTDC_FORCE_RESET();
   __HAL_RCC_LTDC_RELEASE_RESET();

   LTDC->SSCR = (TIM_HS << 16U) | TIM_VS;
   LTDC->BPCR = (TIM_AHBP << 16U) | TIM_AVBP;
   LTDC->AWCR = (TIM_AAW << 16U) | TIM_AAH;
   LTDC->TWCR = (TIM_TW << 16U) | TIM_TH;

   /* Hsync, Vsync and data enable are all active low, and the data is
    * clocked out on the rising edge: every polarity bit stays zero. */
   LTDC->GCR &= ~(LTDC_GCR_HSPOL | LTDC_GCR_VSPOL | LTDC_GCR_DEPOL |
                  LTDC_GCR_PCPOL);
   LTDC->BCCR = 0U;

   LTDC_Layer1->WHPCR  = ((TIM_AHBP + LCD_WIDTH) << 16U) | (TIM_AHBP + 1U);
   LTDC_Layer1->WVPCR  = ((TIM_AVBP + LCD_HEIGHT) << 16U) | (TIM_AVBP + 1U);
   LTDC_Layer1->PFCR   = LTDC_PF_RGB565;
   LTDC_Layer1->CACR   = 255U;
   LTDC_Layer1->DCCR   = 0U;
   LTDC_Layer1->BFCR   = LTDC_BF_CA;
   LTDC_Layer1->CFBAR  = LCD_FB_ADDR;
   const uint32_t bus_bytes = 1U << ((LTDC_GC2R >> 4U) & 7U);
   LTDC_Layer1->CFBLR =
      ((LCD_WIDTH * 2U) << 16U) | ((LCD_WIDTH * 2U) + bus_bytes - 1U);
   LTDC_Layer1->CFBLNR = LCD_HEIGHT;
   LTDC_Layer1->CR    |= LTDC_LxCR_LEN;

   LTDC->SRCR = LTDC_SRCR_IMR;
   LTDC->GCR |= LTDC_GCR_LTDCEN;

   my_printf("lcd: %ux%u, %lu-byte bus, pitch %u, line %lu\r\n", LCD_WIDTH,
             LCD_HEIGHT, (unsigned long)bus_bytes, LCD_WIDTH * 2U,
             (unsigned long)((LCD_WIDTH * 2U) + bus_bytes - 1U));

   GPIO_InitTypeDef gpio;
   gpio.Pin   = LCD_DISP_PIN;
   gpio.Mode  = GPIO_MODE_OUTPUT_PP;
   gpio.Pull  = GPIO_NOPULL;
   gpio.Speed = GPIO_SPEED_FREQ_LOW;
   HAL_GPIO_Init(LCD_DISP_PORT, &gpio);
   HAL_GPIO_WritePin(LCD_DISP_PORT, LCD_DISP_PIN, GPIO_PIN_SET);
}

void lcd_init(void)
{
   lcd_backlight_init();
   lcd_panel_init();
}

void lcd_backlight(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;

   if (argc > 0)
      lcd_backlight_set(arg1);
}

void lcd_color(int argc, uint32_t r, uint32_t g, uint32_t b)
{
   (void)argc;
   volatile uint16_t *lcd_fb = (volatile uint16_t *)LCD_FB_ADDR;
   const uint16_t v = (uint16_t)(((r & 0xF8U) << 8U) | ((g & 0xFCU) << 3U) |
                                 (b >> 3U));

   for (uint32_t y = 0; y < LCD_HEIGHT; y++)
      for (uint32_t x = 0; x < LCD_WIDTH; x++)
         lcd_fb[(y * LCD_WIDTH) + x] = v;

   /* make sure CPU writes reach DDR before LTDC reads */
   L1C_CleanDCacheAll();
}

#else // LCD_DISPLAY

void lcd_init(void)
{
}

#endif // LCD_DISPLAY

// end file lcd.c
