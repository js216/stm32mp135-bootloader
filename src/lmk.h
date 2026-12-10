// SPDX-License-Identifier: MIT

/**
 * @file lmk.h
 * @brief Driver for the external SPI-controlled LMK5B12204 oscillator
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef LMK_H
#define LMK_H

#include <stdint.h>

/* Register offsets (LMK5B12204 Programmer's Guide, SNAU256B). */
#define LMK_REG_VNDRID_HI 0x0000U /* expect 0x10 */
#define LMK_REG_VNDRID_LO 0x0001U /* expect 0x0B */
#define LMK_REG_PRODID    0x0002U /* expect 0x35 */

#define LMK_REG_RESET_SW    0x000CU /* R12  bit7 RESET_SW (soft reset)      */
#define LMK_REG_STATUS      0x000DU /* R13  bit3 LOL_PLL2, bit2 LOL_PLL1    */
#define LMK_REG_DPLL_STATUS 0x000EU /* R14  bit7 LOPL bit6 LOFL bit4 HLDOVR */
#define LMK_REG_REF_PRTY    0x00F9U /* R249 SECREF/PRIREF auto priorities    */
#define LMK_REG_REF_DPLL_EN 0x00BFU /* R191 bit0 REF_DPLL_EN, bit1 doubler */
#define LMK_REG_CH1_MUX     0x0036U /* R54  CH1_MUX/OUT1_SEL/MODE1/MODE2    */
#define LMK_REG_OUT1_DIV    0x0038U /* R56  OUT1_DIV (divider = field + 1)  */
#define LMK_REG_PLL2_RDIV   0x0064U /* R100 RDIV_SEC/RDIV_PRE/PLL2_PDN      */
#define LMK_REG_PLL2_POST   0x0066U /* R102 PLL2_P2[6:4] / PLL2_P1[2:0]     */
#define LMK_REG_PLL2_NDIV   0x0087U /* R135 PLL2_NDIV[7:0]                  */
#define LMK_REG_PLL2_NUM2   0x0088U /* R136 PLL2_NUM[23:16]                 */
#define LMK_REG_PLL2_NUM1   0x0089U /* R137 PLL2_NUM[15:8]                  */
#define LMK_REG_PLL2_NUM0   0x008AU /* R138 PLL2_NUM[7:0]                   */

void lmk_init(void);
void lmk_cmd_init(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void lmk_hard_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void lmk_soft_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void lmk_read_reg(int argc, uint32_t addr, uint32_t arg2, uint32_t arg3);
void lmk_write_reg(int argc, uint32_t addr, uint32_t val, uint32_t arg3);

/* Register access over SPI; 0 on success, -1 before lmk_cmd_init(). */
int lmk_reg_read(uint16_t addr, uint8_t *val);
int lmk_reg_write(uint16_t addr, uint8_t val);

/* Polls R13 for 500 ms; 0 once both APLLs report lock. */
int lmk_wait_lock(void);

/* Provided by the board: writes its register set after the POR that
 * lmk_init() starts with; 0 on success.  lmk_init() then soft-resets the
 * part and waits for lock. */
int lmk_board_load(void);

#endif // LMK_H

// end file lmk.h
