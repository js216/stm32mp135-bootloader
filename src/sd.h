// SPDX-License-Identifier: MIT

/**
 * @file sd.h
 * @brief SD card management
 * @author Jakob Kastelic
 * @copyright 2025 Stanford Research Systems, Inc.
 */

#ifndef SD_H
#define SD_H

#include "board.h"
#include "stm32mp13xx_hal_sd.h"

extern SD_HandleTypeDef sd_handle;

void sd_init(void);

#if !NAND_FLASH
void load_sd_cmd(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
int sd_read_blocks(uint32_t lba, uint8_t *buf, uint32_t num_blocks);
int sd_write_blocks(uint32_t lba, const uint8_t *buf, uint32_t num_blocks);
uint32_t sd_block_count(void);
void sd_print_mbr(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void sd_load_mbr(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
int sd_is_kernel_loaded(void);
#endif

#endif // SD_H

// end file sd.h
