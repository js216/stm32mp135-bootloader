// SPDX-License-Identifier: MIT

/**
 * @file setup.c
 * @brief Driver and board low-level setup
 * @author Jakob Kastelic
 * @copyright 2025 Stanford Research Systems, Inc.
 */

#include "setup.h"
#include "board.h"
#include "console.h"
#include "debug.h"
#include "irq.h"
#include "irq_ctrl.h"
#include "mmu_stm32mp13xx.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_gpio_ex.h"
#include "stm32mp13xx_hal_rcc.h"
#include "stm32mp13xx_hal_uart.h"
#include "stm32mp13xx_hal_uart_ex.h"
#include "stm32mp13xx_ll_etzpc.h"
#include "usb_msc.h"
#include <stddef.h>
#include <stdint.h>

#if STPMIC1_ENABLED
#include "stm32mp13xx_disco_stpmic1.h"
#include "stm32mp13xx_hal.h"
#endif

// global variables
UART_HandleTypeDef huart4;
uint32_t reset_flags;

/* The reset's cause, tested in the order of TF-A's print_reset_reason():
 * by RM0475 Table 51 most resets set PADRSTF too, a power-on also VCPURSTF
 * and VCORERSTF, and the low-power exits count only without PADRSTF. */
const char *reset_cause(void)
{
   static const struct {
      uint32_t flag;
      const char *name;
   } causes[] = {
       {RCC_MP_RSTSCLRR_STDBYRSTF,  "STANDBY" },
       {RCC_MP_RSTSCLRR_STP2RSTF,   "STOP2"   },
       {RCC_MP_RSTSCLRR_CSTDBYRSTF, "CSTANDBY"},
       {RCC_MP_RSTSCLRR_PORRSTF,    "POR"     },
       {RCC_MP_RSTSCLRR_BORRSTF,    "BOR"     },
       {RCC_MP_RSTSCLRR_MPSYSRSTF,  "MPSYS"   },
       {RCC_MP_RSTSCLRR_HCSSRSTF,   "HSECSS"  },
       {RCC_MP_RSTSCLRR_IWDG1RSTF,  "IWDG1"   },
       {RCC_MP_RSTSCLRR_IWDG2RSTF,  "IWDG2"   },
       {RCC_MP_RSTSCLRR_MPUP0RSTF,  "MPUP0"   },
       {RCC_MP_RSTSCLRR_VCORERSTF,  "VCORE"   },
       {RCC_MP_RSTSCLRR_VCPURSTF,   "VCPU"    },
       {RCC_MP_RSTSCLRR_PADRSTF,    "PAD"     },
   };

   uint32_t f = reset_flags;

   if (f & RCC_MP_RSTSCLRR_PADRSTF)
      f &= ~(RCC_MP_RSTSCLRR_STDBYRSTF | RCC_MP_RSTSCLRR_STP2RSTF |
             RCC_MP_RSTSCLRR_CSTDBYRSTF);
   for (size_t i = 0; i < sizeof(causes) / sizeof(causes[0]); i++)
      if (f & causes[i].flag)
         return causes[i].name;
   return "none";
}

void UART4_IRQHandler(void)
{
   uint32_t isr = huart4.Instance->ISR;
   uint32_t cr1 = huart4.Instance->CR1;

   // take character out, if any
   if ((isr & (USART_ISR_RXNE_RXFNE)) && (cr1 & USART_CR1_RXNEIE)) {
      char byte = (char)(huart4.Instance->RDR & 0xFFU);
      console_push(byte);
   }

   // clear other interrupt flags
   uint32_t error_mask =
       (USART_ISR_ORE | USART_ISR_NE | USART_ISR_FE | USART_ISR_PE);
   if (isr & error_mask) {
      huart4.Instance->ICR =
          (USART_ICR_ORECF | USART_ICR_NECF | USART_ICR_FECF | USART_ICR_PECF);
   }

   // handle IDLE line, if used
   if (isr & USART_ISR_IDLE) {
      huart4.Instance->ICR = USART_ICR_IDLECF;
   }
}

static void uart_write_char(char ch)
{
   /* Wait until TXE (Transmit Data Register Empty) flag is set */
   while (!(UART4->ISR & USART_ISR_TXE)) {
      /* busy wait */
   }

   /* Write character to Transmit Data Register */
   UART4->TDR = (uint8_t)ch;

   /* Wait until transmission complete */
   while (!(UART4->ISR & USART_ISR_TC)) {
      /* busy wait */
   }
}

#if STPMIC1_ENABLED

void pmic_init(void)
{
   if (BSP_PMIC_Init())
      return;

   BSP_PMIC_InitRegulators();

   STPMU1_Regulator_Voltage_Set(STPMU1_BUCK2, 1350);
   STPMU1_Regulator_Enable(STPMU1_BUCK2);
   HAL_Delay(1);
   STPMU1_Regulator_Enable(STPMU1_VREFDDR);
   HAL_Delay(1);
}

#else // STPMIC1_ENABLED

void pmic_init(void)
{
}

#endif // STPMIC1_ENABLED

void etzpc_init(void)
{
   __HAL_RCC_ETZPC_CLK_ENABLE();

   // unsecure SYSRAM
   LL_ETZPC_SetSecureSysRamSize(ETZPC, 0);

   // unsecure peripherals
   LL_ETZPC_Set_All_PeriphProtection(
       ETZPC, LL_ETZPC_PERIPH_PROTECTION_READ_WRITE_NONSECURE);
}

void gpio_init(void)
{
   /* Enable all GPIO clocks */
   __HAL_RCC_GPIOA_CLK_ENABLE();
   __HAL_RCC_GPIOB_CLK_ENABLE();
   __HAL_RCC_GPIOC_CLK_ENABLE();
   __HAL_RCC_GPIOD_CLK_ENABLE();
   __HAL_RCC_GPIOE_CLK_ENABLE();
   __HAL_RCC_GPIOF_CLK_ENABLE();
   __HAL_RCC_GPIOG_CLK_ENABLE();
   __HAL_RCC_GPIOH_CLK_ENABLE();
   __HAL_RCC_GPIOI_CLK_ENABLE();

   /* Mark all GPIO pins as non-secure */
   GPIOA->SECCFGR = 0x00000000;
   GPIOB->SECCFGR = 0x00000000;
   GPIOC->SECCFGR = 0x00000000;
   GPIOD->SECCFGR = 0x00000000;
   GPIOE->SECCFGR = 0x00000000;
   GPIOF->SECCFGR = 0x00000000;
   GPIOG->SECCFGR = 0x00000000;
   GPIOH->SECCFGR = 0x00000000;
   GPIOI->SECCFGR = 0x00000000;
}

void uart4_init(void)
{
   __HAL_RCC_UART4_CLK_ENABLE();
   __HAL_RCC_UART4_FORCE_RESET();
   __HAL_RCC_UART4_RELEASE_RESET();
   __HAL_RCC_GPIOD_CLK_ENABLE();

   GPIO_InitTypeDef gpioi;
   gpioi.Pin       = GPIO_PIN_6;
   gpioi.Mode      = GPIO_MODE_AF_PP;
   gpioi.Pull      = GPIO_PULLUP;
   gpioi.Speed     = GPIO_SPEED_FREQ_HIGH;
   gpioi.Alternate = GPIO_AF8_UART4;
   HAL_GPIO_Init(GPIOD, &gpioi);

   gpioi.Pin       = GPIO_PIN_8;
   gpioi.Mode      = GPIO_MODE_AF_PP;
   gpioi.Pull      = GPIO_PULLUP;
   gpioi.Speed     = GPIO_SPEED_FREQ_HIGH;
   gpioi.Alternate = GPIO_AF8_UART4;
   HAL_GPIO_Init(GPIOD, &gpioi);

   IRQ_SetPriority(UART4_IRQn, PRIO_UART);
   IRQ_Enable(UART4_IRQn);

   huart4.Instance                    = UART4;
   huart4.Init.BaudRate               = 115200;
   huart4.Init.WordLength             = UART_WORDLENGTH_8B;
   huart4.Init.StopBits               = UART_STOPBITS_1;
   huart4.Init.Parity                 = UART_PARITY_NONE;
   huart4.Init.Mode                   = UART_MODE_TX_RX;
   huart4.Init.HwFlowCtl              = UART_HWCONTROL_NONE;
   huart4.Init.OverSampling           = UART_OVERSAMPLING_8;
   huart4.Init.OneBitSampling         = UART_ONE_BIT_SAMPLE_DISABLE;
   huart4.Init.ClockPrescaler         = UART_PRESCALER_DIV1;
   huart4.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;

   if (HAL_UART_Init(&huart4) != HAL_OK)
      ERROR("UART4");
   if (HAL_UARTEx_SetTxFifoThreshold(&huart4, UART_TXFIFO_THRESHOLD_1_8) !=
       HAL_OK)
      ERROR("FIFO TX Threshold");
   if (HAL_UARTEx_SetRxFifoThreshold(&huart4, UART_RXFIFO_THRESHOLD_1_8) !=
       HAL_OK)
      ERROR("FIFO RX Threshold");
   if (HAL_UARTEx_DisableFifoMode(&huart4) != HAL_OK)
      ERROR("Disable FIFO");

   __HAL_UART_ENABLE_IT(&huart4, UART_IT_RXNE);

   printf_set_output(uart_write_char);
}

int uart4_rx_held_low(uint32_t ms)
{
   /* The input data register follows the pin in alternate-function mode. */
   const uint32_t started = HAL_GetTick();
   while ((HAL_GetTick() - started) < ms) {
      if (HAL_GPIO_ReadPin(GPIOD, GPIO_PIN_8) == GPIO_PIN_SET)
         return 0;
   }
   return 1;
}

void usb_init(void)
{
   if (__HAL_RCC_GET_FLAG(RCC_FLAG_HSERDY) == 0U) {
      my_printf("usb: HSE not ready -- USB not started\r\n");
      return;
   }
   if (__HAL_RCC_GET_PLL12_SOURCE() != RCC_PLL12SOURCE_HSE) {
      my_printf("usb: PLL1/2 not sourced from HSE -- USB not started\r\n");
      return;
   }

#if NAND_FLASH
   my_printf("usb: HSE valid, starting MSC (backed by DDR buffer)\r\n");
#else
   my_printf("usb: HSE valid, starting MSC (backed by SD card)\r\n");
#endif
   usb_msc_init();
}

void gic_init(void)
{
   // enable Group 0 and 1 interrupts
   GICDistributor->CTLR |= 0x03U;
   GICInterface->CTLR |= 0x03U;
   GICInterface->PMR = 0xFFU;
}

void mmu_init(void)
{
#ifdef MMU_USE
   /* Create Translation Table */
   MMU_CreateTranslationTable();

   /* Enable MMU */
   MMU_Enable();
#endif

   /* Enable Caches */
#ifdef CACHE_USE
   L1C_EnableCaches();
#endif
   L1C_EnableBTAC();
}

// end file setup.c
