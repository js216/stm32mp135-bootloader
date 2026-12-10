// SPDX-License-Identifier: MIT

/**
 * @file lmk.c
 * @brief Driver for the external SPI-controlled LMK5B12204 oscillator
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#include "lmk.h"
#include "board.h"

#if LMK5B12204_ENABLED

#include "printf.h"
#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_rcc.h"
#include "stm32mp13xx_hal_rcc_ex.h"
#include "stm32mp13xx_hal_spi.h"
#include <stdint.h>

/* 24-bit frame, MSB first:
 *   bit 23      1 = read, 0 = write
 *   bits 22..8  register address
 *   bits 7..0   data
 */
#define LMK_FRAME_LEN 3U
#define LMK_RW_READ   0x80U /* set in the first byte */

/* SPI mode: CPOL=0/CPHA=0, confirmed working against the part. */
#define LMK_CLK_POLARITY SPI_POLARITY_LOW
#define LMK_CLK_PHASE    SPI_PHASE_1EDGE

/* PLL4P is 50 MHz on both the HSE and HSI clock tables; /8 gives 6.25 MHz,
 * comfortably inside anything this part is likely to accept. */
#define LMK_BAUD_PRESCALER SPI_BAUDRATEPRESCALER_8

#define LMK_VNDRID_EXPECT 0x100BU
#define LMK_PRODID_EXPECT 0x35U

static SPI_HandleTypeDef hspi_lmk;
static int lmk_ready;

static void lmk_pins_init(void)
{
   GPIO_InitTypeDef g = {0};

   /* ~PD: high runs, low is hard reset (SNAS810C Table 9-1), and the net
    * may have no external pullup.  Drive the output register high before
    * switching the pin to an output, so configuring it cannot glitch the part
    * into power-down; the internal pullup holds the level if the output stage
    * is ever disabled. */
   HAL_GPIO_WritePin(LMK_PD_PORT, LMK_PD_PIN, GPIO_PIN_SET);
   g.Pin   = LMK_PD_PIN;
   g.Mode  = GPIO_MODE_OUTPUT_PP;
   g.Pull  = GPIO_PULLUP;
   g.Speed = GPIO_SPEED_FREQ_LOW;
   HAL_GPIO_Init(LMK_PD_PORT, &g);

   /* SPI1: SCK, NSS, MOSI, MISO, all AF5. */
   g.Mode      = GPIO_MODE_AF_PP;
   g.Pull      = GPIO_NOPULL;
   g.Speed     = GPIO_SPEED_FREQ_HIGH;
   g.Alternate = LMK_SPI_AF;

   g.Pin = LMK_SCK_PIN;
   HAL_GPIO_Init(LMK_SCK_PORT, &g);
   g.Pin = LMK_NSS_PIN;
   HAL_GPIO_Init(LMK_NSS_PORT, &g);
   g.Pin = LMK_MOSI_PIN;
   HAL_GPIO_Init(LMK_MOSI_PORT, &g);

   /* MISO is an input; pull it up so a missing/idle device reads as 0xFF
    * rather than floating garbage. */
   g.Pull = GPIO_PULLUP;
   g.Pin  = LMK_MISO_PIN;
   HAL_GPIO_Init(LMK_MISO_PORT, &g);
}

/* Momentary hard reset via PDN.  The low pulse must exceed 200 ns (SNAS810C
 * 9.1.2); the rising edge starts a POR that reloads the register space from
 * EEPROM, so wait for that before using the serial interface again. */
static void lmk_reset(void)
{
   HAL_GPIO_WritePin(LMK_PD_PORT, LMK_PD_PIN, GPIO_PIN_RESET);
   HAL_Delay(1);
   HAL_GPIO_WritePin(LMK_PD_PORT, LMK_PD_PIN, GPIO_PIN_SET);
   HAL_Delay(10);
}

static int lmk_spi_init(void)
{
   RCC_PeriphCLKInitTypeDef pclk = {0};
   pclk.PeriphClockSelection     = RCC_PERIPHCLK_SPI1;
   pclk.Spi1ClockSelection       = RCC_SPI1CLKSOURCE_PLL4;
   if (HAL_RCCEx_PeriphCLKConfig(&pclk) != HAL_OK) {
      my_printf("lmk: SPI1 kernel clock config failed\r\n");
      return -1;
   }

   __HAL_RCC_SPI1_CLK_ENABLE();
   __HAL_RCC_SPI1_FORCE_RESET();
   __HAL_RCC_SPI1_RELEASE_RESET();

   hspi_lmk.Instance               = LMK_SPI;
   hspi_lmk.Init.Mode              = SPI_MODE_MASTER;
   hspi_lmk.Init.Direction         = SPI_DIRECTION_2LINES;
   hspi_lmk.Init.DataSize          = SPI_DATASIZE_8BIT;
   hspi_lmk.Init.CLKPolarity       = LMK_CLK_POLARITY;
   hspi_lmk.Init.CLKPhase          = LMK_CLK_PHASE;
   hspi_lmk.Init.NSS               = SPI_NSS_HARD_OUTPUT;
   hspi_lmk.Init.NSSPMode          = SPI_NSS_PULSE_DISABLE;
   hspi_lmk.Init.NSSPolarity       = SPI_NSS_POLARITY_LOW;
   hspi_lmk.Init.BaudRatePrescaler = LMK_BAUD_PRESCALER;
   hspi_lmk.Init.FirstBit          = SPI_FIRSTBIT_MSB;
   hspi_lmk.Init.TIMode            = SPI_TIMODE_DISABLE;
   hspi_lmk.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
   hspi_lmk.Init.CRCPolynomial     = 7;
   hspi_lmk.Init.FifoThreshold     = SPI_FIFO_THRESHOLD_01DATA;
   hspi_lmk.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;

   if (HAL_SPI_Init(&hspi_lmk) != HAL_OK) {
      my_printf("lmk: HAL_SPI_Init failed\r\n");
      return -1;
   }
   return 0;
}

/* One full-duplex frame.  tx and rx are both LMK_FRAME_LEN bytes. */
static int lmk_xfer(const uint8_t *tx, uint8_t *rx)
{
   if (!lmk_ready)
      return -1;
   if (HAL_SPI_TransmitReceive(&hspi_lmk, (uint8_t *)tx, rx, LMK_FRAME_LEN,
                               100U) != HAL_OK)
      return -1;
   return 0;
}

int lmk_reg_read(uint16_t addr, uint8_t *val)
{
   uint8_t tx[LMK_FRAME_LEN];
   uint8_t rx[LMK_FRAME_LEN] = {0};

   tx[0] = (uint8_t)(LMK_RW_READ | (((unsigned)addr >> 8U) & 0x7FU));
   tx[1] = (uint8_t)(addr & 0xFFU);
   tx[2] = 0x00U; /* clocked out while the device drives the data byte */

   if (lmk_xfer(tx, rx) != 0)
      return -1;

   if (val)
      *val = rx[2];
   return 0;
}

int lmk_reg_write(uint16_t addr, uint8_t val)
{
   uint8_t tx[LMK_FRAME_LEN];
   uint8_t rx[LMK_FRAME_LEN] = {0};

   tx[0] = (uint8_t)(((unsigned)addr >> 8U) & 0x7FU); /* R/W = 0 */
   tx[1] = (uint8_t)(addr & 0xFFU);
   tx[2] = val;

   return lmk_xfer(tx, rx);
}

/* Raw-visible read: prints the whole frame so a wrong framing assumption is
 * obvious rather than silently plausible. */
static int lmk_read_verbose(uint16_t addr, const char *name, uint8_t *val)
{
   uint8_t tx[LMK_FRAME_LEN];
   uint8_t rx[LMK_FRAME_LEN] = {0};

   tx[0] = (uint8_t)(LMK_RW_READ | (((unsigned)addr >> 8U) & 0x7FU));
   tx[1] = (uint8_t)(addr & 0xFFU);
   tx[2] = 0x00U;

   if (lmk_xfer(tx, rx) != 0) {
      my_printf("lmk: %s (R%u): transfer failed\r\n", name, (unsigned)addr);
      return -1;
   }

   my_printf("lmk: %-10s R%-3u  tx %02X %02X %02X  rx %02X %02X %02X\r\n", name,
             (unsigned)addr, tx[0], tx[1], tx[2], rx[0], rx[1], rx[2]);

   if (val)
      *val = rx[2];
   return 0;
}

static int lmk_id(void)
{
   uint8_t hi   = 0;
   uint8_t lo   = 0;
   uint8_t prod = 0;

   if (lmk_read_verbose(LMK_REG_VNDRID_HI, "VNDRID_HI", &hi) != 0 ||
       lmk_read_verbose(LMK_REG_VNDRID_LO, "VNDRID_LO", &lo) != 0 ||
       lmk_read_verbose(LMK_REG_PRODID, "PRODID", &prod) != 0)
      return -1;

   uint16_t vndr = (uint16_t)(((unsigned)hi << 8U) | (unsigned)lo);
   my_printf("lmk: VNDRID 0x%04X (expect 0x%04X), PRODID 0x%02X (expect "
             "0x%02X)\r\n",
             vndr, LMK_VNDRID_EXPECT, prod, LMK_PRODID_EXPECT);

   if (vndr == LMK_VNDRID_EXPECT && prod == LMK_PRODID_EXPECT) {
      my_printf("lmk: device identified OK\r\n");
      return 0;
   }

   if ((hi == 0x00U && lo == 0x00U && prod == 0x00U) ||
       (hi == 0xFFU && lo == 0xFFU && prod == 0xFFU)) {
      my_printf("lmk: MISO stuck %s, no response (check ~PD, ~CS, wiring, "
                "or the frame format above)\r\n",
                (hi == 0U) ? "low" : "high");
   } else {
      my_printf("lmk: unexpected ID; device answers but the frame format is "
                "probably wrong\r\n");
   }
   return -1;
}

void lmk_cmd_init(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;

   lmk_ready = 0;
   lmk_pins_init();

   if (lmk_spi_init() != 0)
      return;
   lmk_ready = 1;

   /* Re-running this command must not silently destroy the device's
    * configuration, so the hard reset is opt-in: "lmk_init 1". */
   if (argc >= 1 && arg1 != 0U) {
      my_printf("lmk: hard reset via PDN\r\n");
      lmk_reset();
   }

   (void)lmk_id();

   /* Does not configure the outputs; they come up disabled by design.  That
    * is a separate step (at boot, lmk_init() loads the board's register
    * set). */
}

void lmk_hard_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   my_printf("lmk: PDN low >200 ns, then POR + EEPROM reload\r\n");
   lmk_reset();
   (void)lmk_id();
}

void lmk_soft_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   uint8_t v = 0;

   if (lmk_reg_read(LMK_REG_RESET_SW, &v) != 0) {
      my_printf("lmk: soft reset: read of R12 failed\r\n");
      return;
   }
   /* RESET_SW is not self-clearing: it must be toggled 0 -> 1 -> 0.  The user
    * register configuration is explicitly preserved across it, so this
    * recalibrates the APLLs without discarding a register set just loaded. */
   if (lmk_reg_write(LMK_REG_RESET_SW, (uint8_t)(v | 0x80U)) != 0 ||
       lmk_reg_write(LMK_REG_RESET_SW, (uint8_t)(v & ~0x80U)) != 0) {
      my_printf("lmk: soft reset: write failed\r\n");
      return;
   }
   HAL_Delay(20);
   if (lmk_reg_read(LMK_REG_STATUS, &v) == 0)
      my_printf(
          "lmk: soft reset done, R13 = 0x%02X (LOL_PLL1=%u LOL_PLL2=%u)\r\n", v,
          ((unsigned)v >> 2U) & 1U, ((unsigned)v >> 3U) & 1U);
}

void lmk_read_reg(int argc, uint32_t addr, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   uint8_t val = 0;

   if (argc < 1) {
      my_printf("usage: lmk_read_reg <addr>\r\n");
      return;
   }
   if (addr > 0x7FFFU) {
      my_printf("lmk: address 0x%lX out of range (max 0x7FFF)\r\n",
                (unsigned long)addr);
      return;
   }
   if (lmk_reg_read((uint16_t)addr, &val) != 0) {
      my_printf("lmk: read of R%lu failed (run lmk_init first?)\r\n",
                (unsigned long)addr);
      return;
   }
   my_printf("lmk: R%lu (0x%04lX) = 0x%02X\r\n", (unsigned long)addr,
             (unsigned long)addr, val);
}

void lmk_write_reg(int argc, uint32_t addr, uint32_t val, uint32_t arg3)
{
   (void)arg3;
   uint8_t rb = 0;

   if (argc < 2) {
      my_printf("usage: lmk_write_reg <addr> <val>\r\n");
      return;
   }
   if (addr > 0x7FFFU || val > 0xFFU) {
      my_printf("lmk: addr must be <= 0x7FFF and val <= 0xFF\r\n");
      return;
   }
   if (lmk_reg_write((uint16_t)addr, (uint8_t)val) != 0) {
      my_printf("lmk: write of R%lu failed (run lmk_init first?)\r\n",
                (unsigned long)addr);
      return;
   }
   my_printf("lmk: R%lu (0x%04lX) <- 0x%02X\r\n", (unsigned long)addr,
             (unsigned long)addr, (unsigned)val);

   /* Read back so the caller can see whether it stuck. */
   if (lmk_reg_read((uint16_t)addr, &rb) == 0)
      my_printf("lmk: readback 0x%02X%s\r\n", rb,
                (rb == (uint8_t)val) ? "" : "  (differs from written value)");
}

int lmk_wait_lock(void)
{
   uint8_t v         = 0;
   int locked        = 0;
   const uint32_t t0 = HAL_GetTick();

   /* PLLSTRTMODE is cascaded, so APLL1 settles after APLL2; waiting on only
    * one of them hands out an output whose upstream PLL has not yet
    * converged. */
   while ((HAL_GetTick() - t0) < 500U) {
      if (lmk_reg_read(LMK_REG_STATUS, &v) == 0 && (v & 0x0CU) == 0U) {
         locked = 1;
         break;
      }
   }
   my_printf("lmk: APLL1+APLL2 %s (R13 = 0x%02X)\r\n",
             locked ? "locked" : "DID NOT LOCK", v);
   return locked ? 0 : -1;
}

/* Load the board's register set from a clean POR.  Returns 0 only if both
 * APLLs are locked, so the caller can decide whether it is safe to move the
 * system clock onto HSE. */
static int lmk_configure(void)
{
   if (!lmk_ready) {
      my_printf("lmk: configure: SPI link not up\r\n");
      return -1;
   }

   /* Full POR first: the register set is a complete image, so starting from
    * the EEPROM defaults makes the result independent of whatever a previous
    * run (or a half-finished manual session) left in the part. */
   lmk_reset();
   if (lmk_id() != 0)
      return -1;
   if (lmk_board_load() != 0)
      return -1;

   /* Recalibrate both APLLs against the new plan (registers are preserved). */
   lmk_soft_reset(0, 0, 0, 0);
   return lmk_wait_lock();
}

/**
 * @brief Bring the LMK up far enough to drive OSC_IN: SPI, then the board's
 *        register set.
 */
void lmk_init(void)
{
   lmk_cmd_init(0, 0, 0, 0);
   (void)lmk_configure();
}

#else // LMK5B12204_ENABLED

void lmk_init(void)
{
}

#endif // LMK5B12204_ENABLED

// end file lmk.c
