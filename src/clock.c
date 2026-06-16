// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file clock.c
 * @brief RCC clock-tree setup and run-time source switching
 * @author Jakob Kastelic
 * @copyright 2025-2026 Jakob Kastelic
 */

#include "clock.h"
#include "board.h"
#include "debug.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx.h"
#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_rcc.h"
#include "stm32mp13xx_hal_rcc_ex.h"
#include <stdint.h>

/* Per-PLL divider/multiplier set. PLLRGE is only meaningful for PLL3/PLL4. */
struct pll_params {
   uint32_t m, n, p, q, r, fracv, mode, rge;
};

/* Source + dividers for all four PLLs off one reference clock. The HSI and
 * HSE tables produce identical outputs, so switching between them is glitch-
 * free downstream. */
struct pll_ref {
   uint32_t pll12_src; /* RCC_PLL12SOURCE_xxx (PLL1 and PLL2) */
   uint32_t pll3_src;  /* RCC_PLL3SOURCE_xxx */
   uint32_t pll4_src;  /* RCC_PLL4SOURCE_xxx */
   struct pll_params pll1, pll2, pll3, pll4;
};

/* HSE-referenced PLL set (24 MHz reference): the production frequencies. */
static const struct pll_ref pll_ref_hse = {
    .pll12_src = RCC_PLL12SOURCE_HSE,
    .pll3_src  = RCC_PLL3SOURCE_HSE,
    .pll4_src  = RCC_PLL4SOURCE_HSE,
    .pll1      = {.m     = 2,
                  .n     = 83,
                  .p     = 1,
                  .q     = 2,
                  .r     = 2,
                  .fracv = 0xaaa,
                  .mode  = RCC_PLL_FRACTIONAL,
                  .rge   = 0                },
    .pll2      = {.m     = 3,
                  .n     = 66,
                  .p     = 2,
                  .q     = 2,
                  .r     = 1,
                  .fracv = 0x1400,
                  .mode  = RCC_PLL_FRACTIONAL,
                  .rge   = 0                },
    .pll3      = {.m     = 2,
                  .n     = 50,
                  .p     = 2,
                  .q     = 12,
                  .r     = 2,
                  .fracv = 0x1a04,
                  .mode  = RCC_PLL_FRACTIONAL,
                  .rge   = RCC_PLL3IFRANGE_1},
    .pll4      = {.m     = 2,
                  .n     = 50,
                  .p     = 12,
                  .q     = 25,
                  .r     = 6,
                  .fracv = 0,
                  .mode  = RCC_PLL_INTEGER,
                  .rge   = RCC_PLL4IFRANGE_1},
};

/* HSI-referenced PLL set: HSI/8 = 8 MHz into every PLL, with dividers chosen
 * so each VCO matches pll_ref_hse. PLL2 (DDR) is bit-identical at 533 MHz;
 * PLL1/PLL3/PLL4 match to within ~1 kHz. Used to bootstrap before the
 * external 24 MHz oscillator is running. */
static const struct pll_ref pll_ref_hsi = {
    .pll12_src = RCC_PLL12SOURCE_HSI,
    .pll3_src  = RCC_PLL3SOURCE_HSI,
    .pll4_src  = RCC_PLL4SOURCE_HSI,
    /* N=125 exceeds the integer-N range (25-100); use fractional mode with
     * FRACV=0 for the same 1000 MHz VCO. */
    .pll1 = {.m     = 8,
             .n     = 125,
             .p     = 1,
             .q     = 2,
             .r     = 2,
             .fracv = 0,
             .mode  = RCC_PLL_FRACTIONAL,
             .rge   = 0                },
    .pll2 = {.m     = 8,
             .n     = 66,
             .p     = 2,
             .q     = 2,
             .r     = 1,
             .fracv = 0x1400,
             .mode  = RCC_PLL_FRACTIONAL,
             .rge   = 0                },
    .pll3 = {.m     = 8,
             .n     = 76,
             .p     = 2,
             .q     = 12,
             .r     = 2,
             .fracv = 0x706,
             .mode  = RCC_PLL_FRACTIONAL,
             .rge   = RCC_PLL3IFRANGE_1},
    .pll4 = {.m     = 8,
             .n     = 75,
             .p     = 12,
             .q     = 25,
             .r     = 6,
             .fracv = 0,
             .mode  = RCC_PLL_INTEGER,
             .rge   = RCC_PLL4IFRANGE_1},
};

static void pll_program(RCC_OscInitTypeDef *osc, const struct pll_ref *ref)
{
   osc->PLL.PLLState  = RCC_PLL_ON;
   osc->PLL.PLLSource = ref->pll12_src;
   osc->PLL.PLLM      = ref->pll1.m;
   osc->PLL.PLLN      = ref->pll1.n;
   osc->PLL.PLLP      = ref->pll1.p;
   osc->PLL.PLLQ      = ref->pll1.q;
   osc->PLL.PLLR      = ref->pll1.r;
   osc->PLL.PLLFRACV  = ref->pll1.fracv;
   osc->PLL.PLLMODE   = ref->pll1.mode;

   osc->PLL2.PLLState  = RCC_PLL_ON;
   osc->PLL2.PLLSource = ref->pll12_src;
   osc->PLL2.PLLM      = ref->pll2.m;
   osc->PLL2.PLLN      = ref->pll2.n;
   osc->PLL2.PLLP      = ref->pll2.p;
   osc->PLL2.PLLQ      = ref->pll2.q;
   osc->PLL2.PLLR      = ref->pll2.r;
   osc->PLL2.PLLFRACV  = ref->pll2.fracv;
   osc->PLL2.PLLMODE   = ref->pll2.mode;

   osc->PLL3.PLLState  = RCC_PLL_ON;
   osc->PLL3.PLLSource = ref->pll3_src;
   osc->PLL3.PLLM      = ref->pll3.m;
   osc->PLL3.PLLN      = ref->pll3.n;
   osc->PLL3.PLLP      = ref->pll3.p;
   osc->PLL3.PLLQ      = ref->pll3.q;
   osc->PLL3.PLLR      = ref->pll3.r;
   osc->PLL3.PLLRGE    = ref->pll3.rge;
   osc->PLL3.PLLFRACV  = ref->pll3.fracv;
   osc->PLL3.PLLMODE   = ref->pll3.mode;

   osc->PLL4.PLLState  = RCC_PLL_ON;
   osc->PLL4.PLLSource = ref->pll4_src;
   osc->PLL4.PLLM      = ref->pll4.m;
   osc->PLL4.PLLN      = ref->pll4.n;
   osc->PLL4.PLLP      = ref->pll4.p;
   osc->PLL4.PLLQ      = ref->pll4.q;
   osc->PLL4.PLLR      = ref->pll4.r;
   osc->PLL4.PLLRGE    = ref->pll4.rge;
   osc->PLL4.PLLFRACV  = ref->pll4.fracv;
   osc->PLL4.PLLMODE   = ref->pll4.mode;
}

/* Route MPU, AXI and MLAHB (and the APB buses) to the given sources. */
static void clk_route(uint32_t mpu_src, uint32_t axi_src, uint32_t mlahb_src)
{
   RCC_ClkInitTypeDef clk = {0};

   clk.ClockType =
       (RCC_CLOCKTYPE_MPU | RCC_CLOCKTYPE_ACLK | RCC_CLOCKTYPE_HCLK |
        RCC_CLOCKTYPE_PCLK4 | RCC_CLOCKTYPE_PCLK5 | RCC_CLOCKTYPE_PCLK1 |
        RCC_CLOCKTYPE_PCLK6 | RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK3);

   clk.MPUInit.MPU_Clock     = mpu_src;
   clk.MPUInit.MPU_Div       = RCC_MPU_DIV2;
   clk.AXISSInit.AXI_Clock   = axi_src;
   clk.AXISSInit.AXI_Div     = RCC_AXI_DIV1;
   clk.MLAHBInit.MLAHB_Clock = mlahb_src;
   clk.MLAHBInit.MLAHB_Div   = RCC_MLAHB_DIV1;
   clk.APB1_Div              = RCC_APB1_DIV2;
   clk.APB2_Div              = RCC_APB2_DIV2;
   clk.APB3_Div              = RCC_APB3_DIV2;
   clk.APB4_Div              = RCC_APB4_DIV2;
   clk.APB5_Div              = RCC_APB5_DIV4;
   clk.APB6_Div              = RCC_APB6_DIV2;

   if (HAL_RCC_ClockConfig(&clk) != HAL_OK) {
      ERROR("HAL RCC Clk configuration error");
   }
}

void sysclk_init(void)
{
   HAL_RCC_DeInit();
   RCC_OscInitTypeDef osc = {0};

   /* Boot on HSI so HSE need not be present yet: the same path works whether
    * HSE comes from a crystal or an external oscillator. Run the PLLs
    * from HSI; sysclk_switch_hse() moves to HSE. */
   osc.OscillatorType      = (RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_CSI |
                         RCC_OSCILLATORTYPE_LSI);
   osc.HSIState            = RCC_HSI_ON;
   osc.CSIState            = RCC_CSI_ON;
   osc.LSIState            = RCC_LSI_ON;
   osc.HSICalibrationValue = 0x00;         // Default reset value
   osc.CSICalibrationValue = 0x10;         // Default reset value
   osc.HSIDivValue         = RCC_HSI_DIV1; // Default value

   /* PLL configuration (HSI-referenced; same outputs as the HSE table) */
   pll_program(&osc, &pll_ref_hsi);

   /* Enable access to RTC and backup registers */
   SET_BIT(PWR->CR1, PWR_CR1_DBP);

   if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
      ERROR("HAL RCC Osc configuration error");
   }

   /* Mark all RCC registers as non-secure */
   RCC->SECCFGR = 0x00000000;

   /* Select PLLx as MPU, AXI and MCU clock sources */
   clk_route(RCC_MPUSOURCE_PLL1, RCC_AXISSOURCE_PLL2, RCC_MLAHBSSOURCE_PLL3);

   /*
Note : The activation of the I/O Compensation Cell is recommended with
communication  interfaces (GPIO, SPI, FMC, QSPI ...)  when  operating at  high
frequencies(please refer to product datasheet) The I/O Compensation Cell
activation  procedure requires :
- The activation of the CSI clock
- The activation of the SYSCFG clock
- Enabling the I/O Compensation Cell : setting bit[0] of register SYSCFG_CCCSR

To do this please uncomment the following code
*/

   /*
      __HAL_RCC_CSI_ENABLE() ;
      __HAL_RCC_SYSCFG_CLK_ENABLE() ;
      HAL_EnableCompensationCell();
      */
}

void perclk_init(void)
{
   RCC_PeriphCLKInitTypeDef pclk = {0};

   pclk.PeriphClockSelection = RCC_PERIPHCLK_CKPER;
   pclk.CkperClockSelection  = RCC_CKPERCLKSOURCE_HSE;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("CKPER");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_ETH1;
   pclk.Eth1ClockSelection   = RCC_ETH1CLKSOURCE_PLL4;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("ETH1");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_ETH2;
   pclk.Eth2ClockSelection   = RCC_ETH2CLKSOURCE_PLL4;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("ETH2");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_SDMMC1;
   pclk.Sdmmc1ClockSelection = RCC_SDMMC1CLKSOURCE_PLL4;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("SDMMC1");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_SDMMC2;
   pclk.Sdmmc2ClockSelection = RCC_SDMMC2CLKSOURCE_PLL4;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("SDMMC2");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_STGEN;
   /* HSI during the HSI-boot phase; sysclk_switch_hse() moves it to HSE.
    * HAL_GetTick() reads STGENCKSELR and rescales automatically. */
   pclk.StgenClockSelection = RCC_STGENCLKSOURCE_HSI;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("STGEN");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_I2C4;
   pclk.I2c4ClockSelection   = RCC_I2C4CLKSOURCE_PCLK6;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("I2C4");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_I2C5;
   pclk.I2c5ClockSelection   = RCC_I2C5CLKSOURCE_PCLK6;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("I2C5");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_ADC2;
   pclk.Adc2ClockSelection   = RCC_ADC2CLKSOURCE_PER;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("ADC2");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_I2C12;
   pclk.I2c12ClockSelection  = RCC_I2C12CLKSOURCE_PCLK1;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("I2C12");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_USART2;
   pclk.Usart2ClockSelection = RCC_USART2CLKSOURCE_PCLK6;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("USART2");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_UART4;
   pclk.Uart4ClockSelection  = RCC_UART4CLKSOURCE_PCLK1;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("UART4");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_SAES;
   pclk.SaesClockSelection   = RCC_SAESCLKSOURCE_ACLK;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("SAES");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_LPTIM3;
   pclk.Lptim3ClockSelection = RCC_LPTIM3CLKSOURCE_PCLK3;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("LPTIM3");
   }

   pclk.PeriphClockSelection = RCC_PERIPHCLK_FMC;
   pclk.FmcClockSelection    = RCC_FMCCLKSOURCE_ACLK;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      ERROR("FMC");
   }
}

void sysclk_switch_hse(void)
{
   RCC_OscInitTypeDef osc      = {0};
   RCC_PeriphCLKInitTypeDef pc = {0};

   /* 1. Bring up HSE (crystal or bypass, per board.h) and wait for it. */
   if (HAL_RCC_HSEConfig(BOARD_HSE_MODE) != HAL_OK) {
      ERROR("HSE failed to start");
   }

   /* 2. Park MPU/AXI/MLAHB on HSI so PLL1-3 are no longer in use and may be
    *    reprogrammed (the HAL skips reconfiguring a PLL that feeds a running
    *    clock). PLL4 has no such guard. */
   clk_route(RCC_MPUSOURCE_HSI, RCC_AXISSOURCE_HSI, RCC_MLAHBSSOURCE_HSI);

   /* 3. Re-base the PLLs onto HSE. Outputs are identical to the HSI table, so
    *    downstream clocks do not change. OscillatorType NONE: touch only the
    *    PLLs, leaving HSI/CSI/LSI as they are. */
   osc.OscillatorType = RCC_OSCILLATORTYPE_NONE;
   pll_program(&osc, &pll_ref_hse);
   if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
      ERROR("HAL RCC Osc reconfiguration error");
   }

   /* 4. Route MPU/AXI/MLAHB back onto the (now HSE-fed) PLLs. */
   clk_route(RCC_MPUSOURCE_PLL1, RCC_AXISSOURCE_PLL2, RCC_MLAHBSSOURCE_PLL3);

   /* 5. Move the system tick source (STGEN) onto HSE. HAL_GetTick() reads
    *    STGENCKSELR and rescales automatically, so no further fix-up. */
   pc.PeriphClockSelection = RCC_PERIPHCLK_STGEN;
   pc.StgenClockSelection  = RCC_STGENCLKSOURCE_HSE;
   if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) {
      ERROR("STGEN");
   }

   /* 6. Nothing runs on HSI any more -- drop it. */
   __HAL_RCC_HSI_DISABLE();
}

void lse_init(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   uint32_t tickstart = 0U;
   uint32_t bdcr      = 0U;

   my_printf("lse_init: starting\r\n");

   /* ------------------------------------------------------------------ */
   /* 1. Enable PWR clock and unlock backup domain                        */
   /* ------------------------------------------------------------------ */
   SET_BIT(PWR->CR1, PWR_CR1_DBP);

   tickstart = HAL_GetTick();
   while (!READ_BIT(PWR->CR1, PWR_CR1_DBP)) {
      if ((HAL_GetTick() - tickstart) > DBP_TIMEOUT_VALUE) {
         my_printf("lse_init: ERROR - backup domain unlock timed out\r\n");
         return;
      }
   }
   my_printf("lse_init: backup domain unlocked\r\n");

   /* ------------------------------------------------------------------ */
   /* 2. Dump initial BDCR state                                          */
   /* ------------------------------------------------------------------ */
   bdcr = RCC->BDCR;
   my_printf("lse_init: BDCR initial = 0x%08lX\r\n", (unsigned long)bdcr);
   my_printf("lse_init:   LSEON    = %lu\r\n",
             (unsigned long)((bdcr >> 0U) & 1U));
   my_printf("lse_init:   LSERDY   = %lu\r\n",
             (unsigned long)((bdcr >> 2U) & 1U));
   my_printf("lse_init:   LSEBYP   = %lu\r\n",
             (unsigned long)((bdcr >> 3U) & 1U));
   my_printf("lse_init:   LSEDRV   = %lu\r\n",
             (unsigned long)((bdcr >> 4U) & 3U));
   my_printf("lse_init:   RTCSRC   = %lu\r\n",
             (unsigned long)((bdcr >> 16U) & 3U));
   my_printf("lse_init:   RTCCKEN  = %lu\r\n",
             (unsigned long)((bdcr >> 20U) & 1U));

   /* ------------------------------------------------------------------ */
   /* 3. If RTCSRC already set to LSE (01) and LSERDY up, nothing to do   */
   /* ------------------------------------------------------------------ */
   if (((bdcr >> 16U) & 3U) == 1U && READ_BIT(bdcr, RCC_BDCR_LSERDY)) {
      my_printf(
          "lse_init: LSE already running and selected, ensuring gate on\r\n");
      SET_BIT(RCC->BDCR, RCC_BDCR_RTCCKEN);
      my_printf("lse_init: done (was already configured)\r\n");
      return;
   }

   /* ------------------------------------------------------------------ */
   /* 4. If RTCSRC is non-zero but not LSE, we must reset backup domain   */
   /*    to change it -- this wipes RTC registers, warn loudly             */
   /* ------------------------------------------------------------------ */
   if (((bdcr >> 16U) & 3U) != 0U && ((bdcr >> 16U) & 3U) != 1U) {
      my_printf("lse_init: WARNING - RTCSRC = %lu (not LSE), resetting backup "
                "domain\r\n",
                (unsigned long)((bdcr >> 16U) & 3U));
      my_printf("lse_init: WARNING - RTC registers will be lost!\r\n");

      SET_BIT(RCC->BDCR, RCC_BDCR_VSWRST);
      tickstart = HAL_GetTick();
      while (!READ_BIT(RCC->BDCR, RCC_BDCR_VSWRST)) {
         if ((HAL_GetTick() - tickstart) > 10U) {
            my_printf("lse_init: ERROR - backup domain reset failed\r\n");
            return;
         }
      }
      CLEAR_BIT(RCC->BDCR, RCC_BDCR_VSWRST);
      my_printf("lse_init: backup domain reset done, BDCR = 0x%08lX\r\n",
                (unsigned long)RCC->BDCR);
   }

   /* ------------------------------------------------------------------ */
   /* 5. Set LSE drive strength before enabling (medium-high is safe      */
   /*    default; tune down later if power matters)                       */
   /* ------------------------------------------------------------------ */
   MODIFY_REG(RCC->BDCR, RCC_BDCR_LSEDRV, (2U << RCC_BDCR_LSEDRV_Pos));
   my_printf("lse_init: LSEDRV set to medium-high (2)\r\n");

   /* ------------------------------------------------------------------ */
   /* 6. Start LSE                                                        */
   /* ------------------------------------------------------------------ */
   SET_BIT(RCC->BDCR, RCC_BDCR_LSEON);
   my_printf("lse_init: LSEON set, waiting for LSERDY...\r\n");

   tickstart = HAL_GetTick();
   while (!READ_BIT(RCC->BDCR, RCC_BDCR_LSERDY)) {
      if ((HAL_GetTick() - tickstart) > LSE_TIMEOUT_VALUE) {
         my_printf("lse_init: ERROR - LSE failed to start after %lu ms\r\n",
                   (unsigned long)(HAL_GetTick() - tickstart));
         my_printf("lse_init: BDCR at timeout = 0x%08lX\r\n",
                   (unsigned long)RCC->BDCR);
         my_printf("lse_init: check crystal, load caps, PCB layout\r\n");
         return;
      }
   }
   my_printf("lse_init: LSERDY after %lu ms\r\n",
             (unsigned long)(HAL_GetTick() - tickstart));

   /* ------------------------------------------------------------------ */
   /* 7. Select LSE as RTC clock source (write-once, so guard it)        */
   /* ------------------------------------------------------------------ */
   if (READ_BIT(RCC->BDCR, RCC_BDCR_RTCSRC) == 0U) {
      MODIFY_REG(RCC->BDCR, RCC_BDCR_RTCSRC, (1U << RCC_BDCR_RTCSRC_Pos));
      my_printf("lse_init: RTCSRC set to LSE (01)\r\n");
   } else {
      my_printf("lse_init: RTCSRC already = %lu, leaving alone\r\n",
                (unsigned long)((RCC->BDCR >> 16U) & 3U));
   }

   /* ------------------------------------------------------------------ */
   /* 8. Enable RTC clock gate                                            */
   /* ------------------------------------------------------------------ */
   SET_BIT(RCC->BDCR, RCC_BDCR_RTCCKEN);
   my_printf("lse_init: RTCCKEN set\r\n");

   /* ------------------------------------------------------------------ */
   /* 9. Final state dump                                                 */
   /* ------------------------------------------------------------------ */
   bdcr = RCC->BDCR;
   my_printf("lse_init: BDCR final  = 0x%08lX\r\n", (unsigned long)bdcr);
   my_printf("lse_init:   LSEON    = %lu\r\n",
             (unsigned long)((bdcr >> 0U) & 1U));
   my_printf("lse_init:   LSERDY   = %lu\r\n",
             (unsigned long)((bdcr >> 2U) & 1U));
   my_printf("lse_init:   LSEDRV   = %lu\r\n",
             (unsigned long)((bdcr >> 4U) & 3U));
   my_printf("lse_init:   RTCSRC   = %lu\r\n",
             (unsigned long)((bdcr >> 16U) & 3U));
   my_printf("lse_init:   RTCCKEN  = %lu\r\n",
             (unsigned long)((bdcr >> 20U) & 1U));

   if (((bdcr >> 16U) & 3U) == 1U && READ_BIT(bdcr, RCC_BDCR_LSERDY) &&
       READ_BIT(bdcr, RCC_BDCR_RTCCKEN)) {
      my_printf("lse_init: SUCCESS - penguin should be happy\r\n");
   } else {
      my_printf("lse_init: ERROR - something is still wrong, check above\r\n");
   }
}

// end file clock.c
