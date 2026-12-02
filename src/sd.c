// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file sd.c
 * @brief SD card management
 * @author Jakob Kastelic
 * @copyright 2025 Jakob Kastelic
 */

#include "sd.h"
#include "board.h"
#include "irq.h"

void SDMMC1_IRQHandler(void)
{
   HAL_SD_IRQHandler(&sd_handle);
}

// global variables
SD_HandleTypeDef sd_handle;

#if !NAND_FLASH

#include "cmsis_gcc.h"
#include "core_ca.h"
#include "debug.h"
#include "defaults.h"
#include "irq_ctrl.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_gpio_ex.h"
#include "stm32mp13xx_hal_rcc.h"
#include "stm32mp13xx_hal_sd.h"
#include "stm32mp13xx_ll_sdmmc.h"
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#define BLOCK_SIZE 512U
#define DDR_SIZE   0x20000000U // 512 MB

struct mbr_partition {
   uint8_t boot_flag;
   uint8_t type;
   uint32_t lba_start;
   uint32_t num_sectors;
};

void sd_init(void)
{
   /* Enable and reset SDMMC Peripheral Clock */
   __HAL_RCC_SDMMC1_CLK_ENABLE();
   __HAL_RCC_SDMMC1_FORCE_RESET();
   __HAL_RCC_SDMMC1_RELEASE_RESET();

   /* Enable GPIOs clock */
   __HAL_RCC_GPIOC_CLK_ENABLE();
   __HAL_RCC_GPIOD_CLK_ENABLE();

   /* Common GPIO configuration */
   GPIO_InitTypeDef gpioi;
   gpioi.Mode  = GPIO_MODE_AF_PP;
   gpioi.Speed = GPIO_SPEED_FREQ_HIGH;

   /* D0 D1 D2 D3 CK on PC8 PC9 PC10 PC11 PC12 - AF12 PULLUP */
   gpioi.Pull      = GPIO_PULLUP;
   gpioi.Alternate = GPIO_AF12_SDIO1;
   gpioi.Pin =
       GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12;
   HAL_GPIO_Init(GPIOC, &gpioi);

   /* CMD on PD2 - AF12 PULLUP */
   gpioi.Pull      = GPIO_PULLUP;
   gpioi.Alternate = GPIO_AF12_SDIO1;
   gpioi.Pin       = GPIO_PIN_2;
   HAL_GPIO_Init(GPIOD, &gpioi);

   // SD interrupts
   IRQ_SetPriority(SDMMC1_IRQn, PRIO_SD);
   IRQ_Enable(SDMMC1_IRQn);

   // initialize SDMMC1
   sd_handle.Instance = SDMMC1;
   HAL_SD_DeInit(&sd_handle);

   // SDMMC IP setup
   sd_handle.Init.ClockEdge           = SDMMC_CLOCK_EDGE_RISING;
   sd_handle.Init.ClockPowerSave      = SDMMC_CLOCK_POWER_SAVE_DISABLE;
   sd_handle.Init.BusWide             = SDMMC_BUS_WIDE_4B;
   sd_handle.Init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_DISABLE;
   sd_handle.Init.ClockDiv            = 2;

   if (HAL_SD_Init(&sd_handle) != HAL_OK) {
      ERROR("HAL_SD_Init");
   }

   while (HAL_SD_GetCardState(&sd_handle) != HAL_SD_CARD_TRANSFER)
      ;
}

static void sd_read(uint32_t lba, uint32_t num_blocks, uint32_t dest_addr)
{
   if (num_blocks == 0)
      num_blocks = 1;

   // starting address sanity check
   if (dest_addr < DRAM_MEM_BASE) {
      my_printf("Note: Adjusting DDR addr from 0x%" PRIX32 " to 0x%" PRIX32
                "\r\n",
                dest_addr, (uint32_t)DRAM_MEM_BASE);
      dest_addr = DRAM_MEM_BASE;
   }

   // check for overflow / underflow
   const uint64_t end_addr =
       (uint64_t)dest_addr + ((uint64_t)num_blocks * BLOCK_SIZE);
   const bool overfl  = end_addr > (uint64_t)DRAM_MEM_BASE + DDR_SIZE;
   const bool underfl = end_addr < DRAM_MEM_BASE;
   if (overfl || underfl) {
      my_printf("ERROR: SD read would overflow DDR!\r\n");
      return;
   }

   my_printf("Copying %" PRIu32 " blocks from LBA %" PRIu32
             " to DDR addr 0x%" PRIX32 " ...\r\n",
             num_blocks, lba, dest_addr);

   L1C_CleanInvalidateDCacheAll();
   __disable_irq();

   if (HAL_SD_ReadBlocks(&sd_handle, (uint8_t *)dest_addr, lba, num_blocks,
                         10000) != HAL_OK) {
      ERROR("Error in HAL_SD_ReadBlocks()");
   }

   while (sd_handle.State != HAL_SD_STATE_READY)
      ; // wait

   while (HAL_SD_GetCardState(&sd_handle) != HAL_SD_CARD_TRANSFER)
      ; // wait

   __enable_irq();
   L1C_CleanInvalidateDCacheAll();
}

int sd_read_blocks(uint32_t lba, uint8_t *buf, uint32_t num_blocks)
{
   if (num_blocks == 0U)
      return 0;

   L1C_CleanInvalidateDCacheAll();
   if (HAL_SD_ReadBlocks(&sd_handle, buf, lba, num_blocks, 10000) != HAL_OK)
      return -1;
   while (sd_handle.State != HAL_SD_STATE_READY)
      ;
   while (HAL_SD_GetCardState(&sd_handle) != HAL_SD_CARD_TRANSFER)
      ;
   L1C_CleanInvalidateDCacheAll();
   return 0;
}

int sd_write_blocks(uint32_t lba, const uint8_t *buf, uint32_t num_blocks)
{
   if (num_blocks == 0U)
      return 0;

   L1C_CleanDCacheAll();
   if (HAL_SD_WriteBlocks(&sd_handle, (uint8_t *)buf, lba, num_blocks, 10000) !=
       HAL_OK)
      return -1;
   while (sd_handle.State != HAL_SD_STATE_READY)
      ;
   while (HAL_SD_GetCardState(&sd_handle) != HAL_SD_CARD_TRANSFER)
      ;
   return 0;
}

uint32_t sd_block_count(void)
{
   HAL_SD_CardInfoTypeDef info;
   if (HAL_SD_GetCardInfo(&sd_handle, &info) != HAL_OK)
      return 0U;
   return info.LogBlockNbr;
}

static void parse_mbr_entry(uint8_t *buffer, struct mbr_partition *p)
{
   p->boot_flag = buffer[0];
   p->type      = buffer[4];
   // Cast to uint32_t pointer to read 4 bytes at once
   // Note: This assumes your CPU supports unaligned access (common on ARM/x86)
   p->lba_start   = *(uint32_t *)&buffer[8];
   p->num_sectors = *(uint32_t *)&buffer[12];
}

static int get_mbr_table(struct mbr_partition *table)
{
   uint8_t *sector = (uint8_t *)DRAM_MEM_BASE;
   sd_read(0, 1, DRAM_MEM_BASE);

   if (sector[510] != 0x55 || sector[511] != 0xAA) {
      my_printf("No valid MBR signature!\r\n");
      return 0;
   }

   for (int i = 0; i < 4; i++) {
      parse_mbr_entry(&sector[446 + (i * 16)], &table[i]);
   }
   return 1;
}

void sd_print_mbr(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   struct mbr_partition table[4];
   if (!get_mbr_table(table))
      return;

   my_printf("\r\nIdx  Boot  Type   Start LBA   Blocks\r\n");
   for (int i = 0; i < 4; i++) {
      my_printf("%-4d %-5s 0x%02X   %-11" PRIu32 " %-8" PRIu32 "\r\n", i + 1,
                (table[i].boot_flag == 0x80) ? "Yes" : "No", table[i].type,
                table[i].lba_start, table[i].num_sectors);
   }
}

void sd_load_mbr(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   struct mbr_partition table[4];

   if (!get_mbr_table(table)) {
      my_printf("No MBR found: nothing to copy.");
      return;
   }

   if (table[0].type != 0)
      sd_read(table[0].lba_start, table[0].num_sectors, DEF_LINUX_ADDR);

   if (table[1].type != 0)
      sd_read(table[1].lba_start, table[1].num_sectors, DEF_DTB_ADDR);
}

void load_sd_cmd(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   uint32_t n   = DEF_LINUX_LEN;
   uint32_t lba = DEF_LINUX_BLK;

   my_printf("load_sd_cmd() called.\r\n");

   if (argc >= 1)
      n = arg1;

   if (argc >= 2)
      lba = arg2;

   sd_read(lba, n, arg3);
}

#else // NAND_FLASH

void sd_init(void)
{
}

#endif // NAND_FLASH

// end file sd.c
