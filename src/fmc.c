// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file fmc.c
 * @brief FMC NAND management
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#include "fmc.h"

#include "board.h"

#if NAND_FLASH

#include <stdint.h>

#include "console.h"
#include "defaults.h"
#include "dtb.h"
#include "irq_ctrl.h"
#include "nand_map.h"
#include "nand_pt.h"
#include "printf.h"
#include "prng.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_gpio_ex.h"
#include "stm32mp13xx_hal_mdma.h"
#include "stm32mp13xx_hal_nand.h"
#include "stm32mp13xx_hal_rcc.h"
#include "stm32mp13xx_ll_fmc.h"
#include <stddef.h>
#include <string.h>

/* Sectors per page = PAGE/SECTOR = 4096/512 = 8; BCH-8 needs 5 words each. */
#define ECC_BUF_WORDS ((FMC_PAGE_SIZE_BYTES / FMC_SECTOR_SIZE) * 5U)
#define BCH_STRENGTH  8U /* bit errors BCH-8 corrects in a sector */

#define BLOCK_BYTES (FMC_BLOCK_SIZE_PAGES * FMC_PAGE_SIZE_BYTES)
#define BUF_A_ADDR  (FMC_SCRATCH_ADDR)
#define BUF_B_ADDR  (FMC_SCRATCH_ADDR + BLOCK_BYTES)
#define TEST_SEED   0xCAFEBABEDEADBEEFULL

static NAND_HandleTypeDef hnand;
static int nand_ready        = 0;
static int fmc_kernel_loaded = 0;

#if BLOAD_KERNEL_HASH_CHECK
/* SHA-256 (FIPS 180-4) implementation, used by fmc_bload to verify the
 * kernel partition against the on-flash `kernel_sha256[32]` digest. On a
 * digest miss fmc_bload logs `kernel: hash mismatch` and refuses to mark
 * the kernel loaded. The whole block is stripped by the preprocessor
 * while BLOAD_KERNEL_HASH_CHECK stays at 0, so the production binary
 * md5 is unchanged.
 *
 * Round-constant table K[] (first 32 bits of the fractional parts of
 * the cube roots of the first 64 primes) and the H(0) initial hash
 * values (first 32 bits of the fractional parts of the square roots of
 * the first 8 primes) are taken verbatim from FIPS 180-4 sec. 4.2.2 /
 * sec. 5.3.3.
 */
static const uint32_t bload_sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU,
    0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U,
    0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U,
    0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U,
    0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
    0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U,
    0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U, 0x1e376c08U,
    0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU,
    0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

static const uint32_t bload_sha256_h0[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
};

#define BLOAD_SHA256_ROR(x, n) (((x) >> (n)) | ((x) << (32U - (n))))

static void bload_sha256_compress(uint32_t state[8], const uint8_t blk[64])
{
   uint32_t w[64];
   for (uint32_t i = 0; i < 16U; i++) {
      w[i] = ((uint32_t)blk[(i * 4U) + 0U] << 24U) |
             ((uint32_t)blk[(i * 4U) + 1U] << 16U) |
             ((uint32_t)blk[(i * 4U) + 2U] << 8U) |
             ((uint32_t)blk[(i * 4U) + 3U]);
   }
   for (uint32_t i = 16; i < 64U; i++) {
      const uint32_t s0 = BLOAD_SHA256_ROR(w[i - 15], 7U) ^
                          BLOAD_SHA256_ROR(w[i - 15], 18U) ^ (w[i - 15] >> 3U);
      const uint32_t s1 = BLOAD_SHA256_ROR(w[i - 2], 17U) ^
                          BLOAD_SHA256_ROR(w[i - 2], 19U) ^ (w[i - 2] >> 10U);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
   }
   uint32_t a = state[0];
   uint32_t b = state[1];
   uint32_t c = state[2];
   uint32_t d = state[3];
   uint32_t e = state[4];
   uint32_t f = state[5];
   uint32_t g = state[6];
   uint32_t h = state[7];
   for (uint32_t i = 0; i < 64U; i++) {
      const uint32_t sum1 = BLOAD_SHA256_ROR(e, 6U) ^ BLOAD_SHA256_ROR(e, 11U) ^
                            BLOAD_SHA256_ROR(e, 25U);
      const uint32_t ch   = (e & f) ^ ((~e) & g);
      const uint32_t t1   = h + sum1 + ch + bload_sha256_k[i] + w[i];
      const uint32_t sum0 = BLOAD_SHA256_ROR(a, 2U) ^ BLOAD_SHA256_ROR(a, 13U) ^
                            BLOAD_SHA256_ROR(a, 22U);
      const uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = sum0 + mj;
      h                 = g;
      g                 = f;
      f                 = e;
      e                 = d + t1;
      d                 = c;
      c                 = b;
      b                 = a;
      a                 = t1 + t2;
   }
   state[0] += a;
   state[1] += b;
   state[2] += c;
   state[3] += d;
   state[4] += e;
   state[5] += f;
   state[6] += g;
   state[7] += h;
}

static void bload_kernel_sha256_compute(const uint8_t *data, uint32_t len,
                                        uint8_t out[32])
{
   uint32_t state[8];
   uint8_t buf[64];
   uint32_t buf_len    = 0;
   uint64_t total_bits = (uint64_t)len * 8U;

   for (uint32_t i = 0; i < 8U; i++)
      state[i] = bload_sha256_h0[i];

   uint32_t off = 0;
   while ((len - off) >= 64U) {
      bload_sha256_compress(state, &data[off]);
      off += 64U;
   }
   while (off < len) {
      buf[buf_len++] = data[off++];
   }
   buf[buf_len++] = 0x80U;
   if (buf_len > 56U) {
      while (buf_len < 64U)
         buf[buf_len++] = 0x00U;
      bload_sha256_compress(state, buf);
      buf_len = 0;
   }
   while (buf_len < 56U)
      buf[buf_len++] = 0x00U;
   for (uint32_t s = 0U; s < 8U; s++)
      buf[buf_len++] = (uint8_t)((total_bits >> ((7U - s) * 8U)) & 0xFFU);
   bload_sha256_compress(state, buf);

   for (uint32_t i = 0; i < 8U; i++) {
      out[(i * 4U) + 0U] = (uint8_t)((state[i] >> 24U) & 0xFFU);
      out[(i * 4U) + 1U] = (uint8_t)((state[i] >> 16U) & 0xFFU);
      out[(i * 4U) + 2U] = (uint8_t)((state[i] >> 8U) & 0xFFU);
      out[(i * 4U) + 3U] = (uint8_t)(state[i] & 0xFFU);
   }
}

/* SHA-256 on the HASH block.  Returns 0 on success. */
#define BLOAD_HASH_SPIN 100000000U

static int bload_sha256_hw(const uint8_t *data, uint32_t len, uint8_t out[32])
{
   const uint32_t words = len / 4U;
   const uint32_t tail  = len % 4U;
   const uint32_t *w    = (const uint32_t *)(uintptr_t)data;
   uint32_t spin        = 0U;

   __HAL_RCC_HASH1_CLK_ENABLE();
   (void)RCC->MP_AHB5ENSETR;

   /* SHA-256, 8-bit data so the block swaps bytes, and start a new digest. */
   HASH->CR =
       HASH_CR_ALGO_0 | HASH_CR_ALGO_1 | HASH_CR_DATATYPE_1 | HASH_CR_INIT;

   for (uint32_t i = 0U; i < words; i++)
      HASH->DIN = w[i];

   if (tail != 0U) {
      uint32_t last = 0U;
      memcpy(&last, data + (words * 4U), tail);
      HASH->DIN = last;
   }

   /* NBLW: valid bits in the last word, then run the padding and rounds. */
   HASH->STR = tail * 8U;
   HASH->STR = (tail * 8U) | HASH_STR_DCAL;

   while ((HASH->SR & HASH_SR_DCIS) == 0U) {
      if (++spin > BLOAD_HASH_SPIN)
         return -1;
   }

   /* The eight words are HASH_HR0..4 here and HASH_HR5..7 in the digest
    * block at 0x310, which is indexed by the absolute word number. */
   for (uint32_t i = 0U; i < 8U; i++) {
      const uint32_t h   = (i < 5U) ? HASH->HR[i] : HASH_DIGEST->HR[i];
      out[(i * 4U) + 0U] = (uint8_t)(h >> 24U);
      out[(i * 4U) + 1U] = (uint8_t)(h >> 16U);
      out[(i * 4U) + 2U] = (uint8_t)(h >> 8U);
      out[(i * 4U) + 3U] = (uint8_t)h;
   }
   return 0;
}

#endif /* BLOAD_KERNEL_HASH_CHECK */

int fmc_is_kernel_loaded(void)
{
   return fmc_kernel_loaded;
}

/* MDMA channels for the FMC sequencer. */
static MDMA_HandleTypeDef hmdma_rd;  /* NAND -> DDR  (data)   */
static MDMA_HandleTypeDef hmdma_wr;  /* DDR  -> NAND (data)   */
static MDMA_HandleTypeDef hmdma_ecc; /* BCH DSR registers -> DDR (ECC read) */
static uint32_t ecc_buf[ECC_BUF_WORDS];

/* Two DDR scratch buffers, each one full NAND block (256 KB). */
static uint8_t *const buf_a = (uint8_t *)BUF_A_ADDR;
static uint8_t *const buf_b = (uint8_t *)BUF_B_ADDR;

/* Bad block table: 1 = bad, 0 = good.  Populated by fmc_init OOB scan. */
static uint8_t bad[FMC_PLANE_NBR * FMC_PLANE_SIZE_BLOCKS];

/* One-shot program-fail injection state, used by fmc_test_write to simulate
 * a NAND_CMD_STATUS FAIL on a specific block without needing real flash
 * wear-out.  Armed by fmc_inject_pgm_fail blk=N; consumed (cleared) when the
 * next matching write is attempted. */
static int inject_pgm_fail_armed    = 0;
static uint32_t inject_pgm_fail_blk = 0;

volatile int fmc_flush_active = 0;

/* High-water mark of USB MSC writes (in 512-byte sectors).  Updated by
 * fmc_note_usb_write(); reset to zero at the end of fmc_flush so that writes
 * for the next operation (e.g. a recovery initrd) are counted independently. */
static uint32_t usb_written_end_lba = 0U;

void fmc_note_usb_write(uint32_t blk_addr, uint16_t blk_len)
{
   const uint32_t end = blk_addr + (uint32_t)blk_len;
   if (end > usb_written_end_lba)
      usb_written_end_lba = end;
}

static uint32_t fmc_usb_written_bytes(void)
{
   return usb_written_end_lba * FMC_SECTOR_SIZE;
}

/* Override the weak MspInit to configure the three MDMA channels needed by
 * the FMC NAND sequencer.
 *
 * HdmaRead  (MDMA_Channel0): FMC NAND data FIFO -> DDR, one sector per trigger.
 * HdmaWrite (MDMA_Channel1): DDR -> FMC NAND data FIFO, one sector per trigger.
 * HdmaEcc   (MDMA_Channel2): FMC BCH DSR registers -> DDR ECC buffer.
 *   Each FMC_ERROR trigger fires when one sector's BCH ECC is ready.
 *   We read 5 words (BCHDSR0..4), then SourceBlockAddressOffset resets the
 *   source pointer back to BCHDSR0 for the next sector. */
HAL_StatusTypeDef HAL_NAND_Sequencer_MspInit(NAND_HandleTypeDef *hnand_arg)
{
   (void)hnand_arg;

   /* Common read/write data channel config; only Inc direction differs. */
   MDMA_InitTypeDef d = {
       .Request                  = MDMA_REQUEST_FMC_DATA,
       .TransferTriggerMode      = MDMA_BLOCK_TRANSFER,
       .Priority                 = MDMA_PRIORITY_HIGH,
       .SecureMode               = MDMA_SECURE_MODE_DISABLE,
       .Endianness               = MDMA_LITTLE_ENDIANNESS_PRESERVE,
       .SourceDataSize           = MDMA_SRC_DATASIZE_WORD,
       .DestDataSize             = MDMA_DEST_DATASIZE_WORD,
       .DataAlignment            = MDMA_DATAALIGN_PACKENABLE,
       .BufferTransferLength     = 128,
       .SourceBurst              = MDMA_SOURCE_BURST_SINGLE,
       .DestBurst                = MDMA_DEST_BURST_SINGLE,
       .SourceBlockAddressOffset = 0,
       .DestBlockAddressOffset   = 0,
   };

   /* Read: FMC FIFO (fixed) -> DDR (incrementing) */
   d.SourceInc       = MDMA_SRC_INC_DISABLE;
   d.DestinationInc  = MDMA_DEST_INC_WORD;
   hmdma_rd.Instance = MDMA_Channel0;
   hmdma_rd.Init     = d;
   if (HAL_MDMA_Init(&hmdma_rd) != HAL_OK)
      return HAL_ERROR;

   /* Write: DDR (incrementing) -> FMC FIFO (fixed) */
   d.SourceInc       = MDMA_SRC_INC_WORD;
   d.DestinationInc  = MDMA_DEST_INC_DISABLE;
   hmdma_wr.Instance = MDMA_Channel1;
   hmdma_wr.Init     = d;
   if (HAL_MDMA_Init(&hmdma_wr) != HAL_OK)
      return HAL_ERROR;

   /* ECC: BCH DSRs (BCHDSR0..4, incrementing within sector, reset between) */
   hmdma_ecc.Instance                      = MDMA_Channel2;
   hmdma_ecc.Init.Request                  = MDMA_REQUEST_FMC_ERROR;
   hmdma_ecc.Init.TransferTriggerMode      = MDMA_BLOCK_TRANSFER;
   hmdma_ecc.Init.Priority                 = MDMA_PRIORITY_HIGH;
   hmdma_ecc.Init.SecureMode               = MDMA_SECURE_MODE_DISABLE;
   hmdma_ecc.Init.Endianness               = MDMA_LITTLE_ENDIANNESS_PRESERVE;
   hmdma_ecc.Init.SourceInc                = MDMA_SRC_INC_WORD;
   hmdma_ecc.Init.DestinationInc           = MDMA_DEST_INC_WORD;
   hmdma_ecc.Init.SourceDataSize           = MDMA_SRC_DATASIZE_WORD;
   hmdma_ecc.Init.DestDataSize             = MDMA_DEST_DATASIZE_WORD;
   hmdma_ecc.Init.DataAlignment            = MDMA_DATAALIGN_RIGHT;
   hmdma_ecc.Init.BufferTransferLength     = 4;
   hmdma_ecc.Init.SourceBurst              = MDMA_SOURCE_BURST_SINGLE;
   hmdma_ecc.Init.DestBurst                = MDMA_DEST_BURST_SINGLE;
   hmdma_ecc.Init.SourceBlockAddressOffset = -(int32_t)(5U * sizeof(uint32_t));
   hmdma_ecc.Init.DestBlockAddressOffset   = 0;
   return HAL_MDMA_Init(&hmdma_ecc);
}

static inline void setupgpio(GPIO_TypeDef *gpio, GPIO_InitTypeDef *init,
                             uint32_t pin)
{
   init->Pin = pin;
   HAL_GPIO_Init(gpio, init);
}

static inline NAND_AddressTypeDef page_addr(uint32_t blk, uint32_t pg)
{
   NAND_AddressTypeDef a;
   a.Page  = (uint16_t)pg;
   a.Block = (uint16_t)(blk % hnand.Config.PlaneSize);
   a.Plane = (uint16_t)(blk / hnand.Config.PlaneSize);
   return a;
}

static inline uint32_t popcount8(uint8_t x)
{
   uint32_t v = (uint32_t)x;
   v          = v - ((v >> 1U) & 0x55U);
   v          = (v & 0x33U) + ((v >> 2U) & 0x33U);
   return (v + (v >> 4U)) & 0x0FU;
}

/* Zero bits in the n bytes at p. */
static uint32_t zero_bits(const uint8_t *p, uint32_t n)
{
   uint32_t z = 0U;
   for (uint32_t i = 0U; i < n; i++)
      z += 8U - popcount8(p[i]);
   return z;
}

/* The BCH decoder cannot correct an erased sector, whose ECC bytes read
 * 0xFF like its data, so it fails every page that was erased and never
 * written.  A sector it fails counts as erased, as Linux counts it, when
 * the sector and its ECC bytes hold at most BCH_STRENGTH zero bits, and
 * then reads as 0xFF.  Returns how many failed sectors are not erased. */
static uint32_t unerased_failures(NAND_AddressTypeDef *a, uint8_t *buf)
{
   uint8_t oob[FMC_OOB_SIZE_BYTES];
   if (HAL_NAND_Read_SpareArea_8b(&hnand, a, oob, 1) != HAL_OK)
      return 1U;
   const uint32_t size = hnand.EccState.SectorSize;
   const uint32_t len  = hnand.EccState.EccSize;
   uint32_t failed     = 0U;
   for (uint32_t s = 0U; s < hnand.EccState.SectorCount; s++) {
      if ((ecc_buf[s * 5U] & FMC_BCHDSR0_DUE) == 0U)
         continue;
      uint8_t *const d       = buf + (s * size);
      const uint8_t *const e = oob + hnand.EccConfig.Offset + (s * len);
      if (zero_bits(d, size) + zero_bits(e, len) <= BCH_STRENGTH)
         memset(d, 0xFF, size);
      else
         failed++;
   }
   L1C_CleanDCacheAll();
   return failed;
}

static HAL_StatusTypeDef read_page(uint32_t blk, uint32_t pg, uint8_t *buf)
{
   NAND_AddressTypeDef a = page_addr(blk, pg);
   /* Clean + invalidate before DMA so no dirty lines can be written back over
    * the incoming data, and the CPU sees fresh DDR after the transfer. */
   L1C_CleanInvalidateDCacheAll();
   if (HAL_NAND_Sequencer_ECC_Read_Page_8b(&hnand, &a, buf) != HAL_OK)
      return HAL_ERROR;
   HAL_StatusTypeDef r = HAL_NAND_Sequencer_WaitCompletion(
       &hnand, HAL_NAND_DEFAULT_SEQUENCER_TIMEOUT);
   /* Invalidate again: MDMA has written buf and ecc_buf to DDR; discard any
    * stale cache lines so the CPU reads the DMA-written data. */
   L1C_CleanInvalidateDCacheAll();
   NAND_EccStatisticsTypeDef stats;
   HAL_NAND_ECC_GetStatistics(&hnand, &stats);
   if (stats.BadSectorCount > 0 && unerased_failures(&a, buf) > 0U) {
      my_printf("fmc: ECC unrecoverable\n");
      return HAL_ERROR;
   }
   return r;
}

static HAL_StatusTypeDef write_page(uint32_t blk, uint32_t pg,
                                    const uint8_t *buf)
{
   /* Flush buf to DDR before MDMA reads it -- avoids writing stale cache
    * contents (i.e. whatever was in DDR before the CPU filled the buffer). */
   L1C_CleanDCacheAll();
   NAND_AddressTypeDef a = page_addr(blk, pg);
   /* Cast: sequencer takes void*; write path does not modify the buffer. */
   if (HAL_NAND_Sequencer_ECC_Write_Page_8b(&hnand, &a, (uint8_t *)buf) !=
       HAL_OK)
      return HAL_ERROR;
   return HAL_NAND_Sequencer_WaitCompletion(&hnand,
                                            HAL_NAND_DEFAULT_SEQUENCER_TIMEOUT);
}

static HAL_StatusTypeDef erase_block(uint32_t blk)
{
   NAND_AddressTypeDef a = page_addr(blk, 0);
   return HAL_NAND_Erase_Block(&hnand, &a);
}

static int is_bad_oob(uint32_t blk)
{
   uint8_t oob[FMC_OOB_SIZE_BYTES];
   NAND_AddressTypeDef a = page_addr(blk, 0);
   if (HAL_NAND_Read_SpareArea_8b(&hnand, &a, oob, 1) != HAL_OK)
      return 1;
   if (oob[0] != 0xFFU)
      return 1;
   a = page_addr(blk, 1);
   if (HAL_NAND_Read_SpareArea_8b(&hnand, &a, oob, 1) != HAL_OK)
      return 1;
   return oob[0] != 0xFFU;
}

static uint32_t scanned;

static uint32_t nand_total_blocks(void)
{
   return hnand.Config.PlaneNbr * hnand.Config.PlaneSize;
}

static void scan_upto(uint32_t end)
{
   const uint32_t total = nand_total_blocks();
   if (end > total)
      end = total;
   for (; scanned < end; scanned++)
      bad[scanned] = (uint8_t)is_bad_oob(scanned);
}

/* bad[] carries a verdict only below `scanned`. */
static int block_is_bad(uint32_t blk)
{
   scan_upto(blk + 1U);
   return bad[blk] != 0U;
}

static void mark_bad_oob(uint32_t blk)
{
   uint8_t oob[FMC_OOB_SIZE_BYTES];
   memset(oob, 0xFFU, sizeof(oob));
   oob[0]                = 0x00U;
   NAND_AddressTypeDef a = page_addr(blk, 0);
   HAL_NAND_Write_SpareArea_8b(&hnand, &a, oob, 1);
   a = page_addr(blk, 1);
   HAL_NAND_Write_SpareArea_8b(&hnand, &a, oob, 1);
}

int fmc_read_pages(uint32_t blk, uint32_t first, uint32_t count, uint8_t *dst)
{
   for (uint32_t i = 0U; i < count; i++)
      if (read_page(blk + ((first + i) / FMC_BLOCK_SIZE_PAGES),
                    (first + i) % FMC_BLOCK_SIZE_PAGES,
                    dst + (i * FMC_PAGE_SIZE_BYTES)) != HAL_OK)
         return -1;

   return 0;
}

static HAL_StatusTypeDef read_block(uint32_t blk, uint8_t *buf)
{
   for (uint32_t pg = 0; pg < hnand.Config.BlockSize; pg++)
      if (read_page(blk, pg, buf + (pg * hnand.Config.PageSize)) != HAL_OK)
         return HAL_ERROR;
   return HAL_OK;
}

static HAL_StatusTypeDef write_block(uint32_t blk, const uint8_t *buf)
{
   for (uint32_t pg = 0; pg < hnand.Config.BlockSize; pg++)
      if (write_page(blk, pg, buf + (pg * hnand.Config.PageSize)) != HAL_OK)
         return HAL_ERROR;
   return HAL_OK;
}

static inline uint32_t le32(const uint8_t *p, uint32_t o)
{
   return (uint32_t)p[o] | ((uint32_t)p[o + 1] << 8U) |
          ((uint32_t)p[o + 2] << 16U) | ((uint32_t)p[o + 3] << 24U);
}

static void print_mbs(uint32_t bytes, uint32_t elapsed_ms)
{
   if (elapsed_ms == 0U)
      return;
   const uint32_t x10 = (uint32_t)(((uint64_t)bytes * 10000ULL) /
                                   ((uint64_t)elapsed_ms * 1048576ULL));
   my_printf("%lu.%lu MB/s", (unsigned long)(x10 / 10U),
             (unsigned long)(x10 % 10U));
}

void fmc_init(void)
{
   __HAL_RCC_FMC_CLK_ENABLE();
   __HAL_RCC_FMC_FORCE_RESET();
   __HAL_RCC_FMC_RELEASE_RESET();
   __HAL_RCC_MDMA_CLK_ENABLE();

   __HAL_RCC_GPIOA_CLK_ENABLE();
   __HAL_RCC_GPIOB_CLK_ENABLE();
   __HAL_RCC_GPIOD_CLK_ENABLE();
   __HAL_RCC_GPIOE_CLK_ENABLE();
   __HAL_RCC_GPIOG_CLK_ENABLE();

   GPIO_InitTypeDef g = {
       .Mode      = GPIO_MODE_AF_PP,
       .Pull      = GPIO_PULLUP,
       .Speed     = GPIO_SPEED_FREQ_VERY_HIGH,
       .Alternate = GPIO_AF10_FMC,
   };
   setupgpio(GPIOA, &g, GPIO_PIN_9); /* FMC_NWAIT */
   g.Alternate = GPIO_AF12_FMC;
   setupgpio(GPIOG, &g, GPIO_PIN_9);  /* FMC_NCE  */
   setupgpio(GPIOD, &g, GPIO_PIN_4);  /* FMC_NOE  */
   setupgpio(GPIOD, &g, GPIO_PIN_5);  /* FMC_NWE  */
   setupgpio(GPIOD, &g, GPIO_PIN_12); /* FMC_ALE  */
   setupgpio(GPIOD, &g, GPIO_PIN_11); /* FMC_CLE  */
   setupgpio(GPIOD, &g, GPIO_PIN_14); /* FMC_D0   */
   setupgpio(GPIOD, &g, GPIO_PIN_15); /* FMC_D1   */
   setupgpio(GPIOD, &g, GPIO_PIN_0);  /* FMC_D2   */
   setupgpio(GPIOD, &g, GPIO_PIN_1);  /* FMC_D3   */
   setupgpio(GPIOE, &g, GPIO_PIN_7);  /* FMC_D4   */
   setupgpio(GPIOE, &g, GPIO_PIN_8);  /* FMC_D5   */
   setupgpio(GPIOE, &g, GPIO_PIN_9);  /* FMC_D6   */
   setupgpio(GPIOE, &g, GPIO_PIN_10); /* FMC_D7   */

   IRQ_SetPriority(FMC_IRQn, 0x0F);
   IRQ_Enable(FMC_IRQn);

   hnand.Instance                  = FMC_NAND_DEVICE;
   hnand.Init.NandBank             = FMC_NAND_BANK3;
   hnand.Init.Waitfeature          = FMC_NAND_WAIT_FEATURE_ENABLE;
   hnand.Init.MemoryDataWidth      = FMC_NAND_MEM_BUS_WIDTH_8;
   hnand.Init.EccComputation       = FMC_NAND_ECC_DISABLE;
   hnand.Init.EccAlgorithm         = FMC_NAND_ECC_ALGO_BCH;
   hnand.Init.BCHMode              = FMC_NAND_BCH_8BIT;
   hnand.Init.EccSectorSize        = FMC_NAND_ECC_SECTOR_SIZE_512BYTE;
   hnand.Init.TCLRSetupTime        = 2;
   hnand.Init.TARSetupTime         = 2;
   hnand.Config.PageSize           = FMC_PAGE_SIZE_BYTES;
   hnand.Config.SpareAreaSize      = FMC_OOB_SIZE_BYTES;
   hnand.Config.BlockSize          = FMC_BLOCK_SIZE_PAGES;
   hnand.Config.BlockNbr           = FMC_PLANE_NBR * FMC_PLANE_SIZE_BLOCKS;
   hnand.Config.PlaneSize          = FMC_PLANE_SIZE_BLOCKS;
   hnand.Config.PlaneNbr           = FMC_PLANE_NBR;
   hnand.Config.ExtraCommandEnable = 1;

   FMC_NAND_PCC_TimingTypeDef com = {
       .SetupTime     = 0x01,
       .WaitSetupTime = 0x07,
       .HoldSetupTime = 0x02,
       .HiZSetupTime  = 0x01,
   };
   FMC_NAND_PCC_TimingTypeDef att = {
       .SetupTime     = 0x1A,
       .WaitSetupTime = 0x07,
       .HoldSetupTime = 0x6A,
       .HiZSetupTime  = 0x01,
   };

   if (HAL_NAND_Init(&hnand, &com, &att) != HAL_OK) {
      my_printf("HAL_NAND_Init failed\r\n");
      return;
   }

   NAND_EccConfigTypeDef ecc = {.Offset = 2};
   if (HAL_NAND_ECC_Init(&hnand, &ecc) != HAL_OK) {
      my_printf("HAL_NAND_ECC_Init failed\r\n");
      return;
   }

   NAND_SequencerConfigTypeDef seq = {
       .HdmaRead    = &hmdma_rd,
       .HdmaWrite   = &hmdma_wr,
       .HdmaReadEcc = &hmdma_ecc,
       .EccBuffer   = ecc_buf,
   };
   if (HAL_NAND_Sequencer_Init(&hnand, &seq) != HAL_OK) {
      my_printf("HAL_NAND_Sequencer_Init failed\r\n");
      return;
   }

   if (HAL_NAND_Reset(&hnand) != HAL_OK) {
      my_printf("HAL_NAND_Reset failed\r\n");
      return;
   }

   NAND_IDTypeDef id = {0};
   if (HAL_NAND_Read_ID(&hnand, &id) != HAL_OK) {
      my_printf("HAL_NAND_Read_ID failed\r\n");
      return;
   }

   if (id.Maker_Id != FMC_MAKER || id.Device_Id != FMC_DEV ||
       id.Third_Id != FMC_3RD || id.Fourth_Id != FMC_4TH) {
      my_printf("unexpected NAND ID: %02x %02x %02x %02x\r\n", id.Maker_Id,
                id.Device_Id, id.Third_Id, id.Fourth_Id);
      return;
   }

   nand_ready = 1;
   scanned    = 0;
}

static void erase_range(uint32_t first, uint32_t end)
{
   const uint32_t n  = end - first;
   uint32_t pre      = 0;
   uint32_t new_bad  = 0;
   const uint32_t t0 = HAL_GetTick();
   uint32_t t_print  = t0;

   my_printf("FMC: erasing blocks %lu..%lu\r\n", (unsigned long)first,
             (unsigned long)(end - 1U));
   for (uint32_t blk = first; blk < end; blk++) {
      if (block_is_bad(blk)) {
         my_printf("\rskip %lu (pre-marked bad)\r\n", (unsigned long)blk);
         pre++;
         continue;
      }
      if (erase_block(blk) != HAL_OK) {
         my_printf("\rnewly bad %lu (erase fail)\r\n", (unsigned long)blk);
         mark_bad_oob(blk);
         bad[blk] = 1;
         new_bad++;
      }
      const uint32_t now = HAL_GetTick();
      if ((now - t_print) >= 2000U) {
         const uint32_t done = blk - first + 1U;
         my_printf("\rblk %lu/%lu  (%lu pre-bad, %lu new-bad)  ",
                   (unsigned long)done, (unsigned long)n, (unsigned long)pre,
                   (unsigned long)new_bad);
         print_mbs(done * BLOCK_BYTES, now - t0);
         t_print = now;
         if (console_interrupted()) {
            my_printf("\r\ninterrupted\r\n");
            return;
         }
      }
   }
   const uint32_t elapsed = HAL_GetTick() - t0;
   my_printf("\r\ndone: %lu pre-marked bad, %lu newly bad, %lu s, avg ",
             (unsigned long)pre, (unsigned long)new_bad,
             (unsigned long)(elapsed / 1000U));
   print_mbs(n * BLOCK_BYTES, elapsed);
   my_printf("\r\n");
}

void fmc_erase_all(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   const uint32_t n =
       (argc >= 1 && arg1 > 0 && arg1 < NAND_BLOCK_CAL) ? arg1 : NAND_BLOCK_CAL;
   erase_range(0U, n);
}

/* `fmc_erase_range first end`: erase blocks first..end-1, calibration and
 * settings included; the only command that reaches them. */
void fmc_erase_range(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }
   const uint32_t total = hnand.Config.PlaneNbr * hnand.Config.PlaneSize;
   if (argc < 2 || arg1 >= arg2 || arg2 > total) {
      my_printf("usage: fmc_erase_range first end (end <= %lu)\r\n",
                (unsigned long)total);
      return;
   }
   erase_range(arg1, arg2);
}

static void check_boot_block(uint32_t blk)
{
   my_printf("boot check: block %lu\r\n", (unsigned long)blk);
   if (read_block(blk, buf_a) != HAL_OK) {
      my_printf("  read error\r\n");
      return;
   }

   const uint8_t *h = buf_a;
   if (h[0] != 'S' || h[1] != 'T' || h[2] != 'M' || h[3] != 0x32) {
      my_printf("  bad magic: %02x %02x %02x %02x\r\n", h[0], h[1], h[2], h[3]);
      return;
   }

   const uint32_t checksum  = le32(h, 0x44);
   const uint32_t ver_word  = le32(h, 0x48);
   const uint32_t image_len = le32(h, 0x4C);
   const uint32_t entry_pt  = le32(h, 0x50);
   const uint32_t load_addr = le32(h, 0x58);
   const uint8_t major      = (uint8_t)(ver_word >> 16U);
   const uint8_t minor      = (uint8_t)(ver_word >> 8U);

   my_printf("  version %u.%u  image_len %lu  entry 0x%08lx  load 0x%08lx\r\n",
             major, minor, (unsigned long)image_len, (unsigned long)entry_pt,
             (unsigned long)load_addr);

   if (image_len == 0) {
      my_printf("  zero image_len\r\n");
      return;
   }

   if (major == 2) {
      const uint8_t *e = h + 0x80;
      if (e[0] == 'S' && e[1] == 'T' && e[2] == 0xFF && e[3] == 0xFF)
         my_printf("  ext header: OK\r\n");
      else
         my_printf("  ext header: bad %02x %02x %02x %02x\r\n", e[0], e[1],
                   e[2], e[3]);
   }

   /* Checksum over image_len bytes starting at byte 512 (after header).
    * Reads block-by-block into buf_a; handles images spanning multiple blocks.
    */
   uint32_t computed  = 0;
   uint32_t remaining = image_len;
   uint32_t cur_blk   = blk;
   uint32_t byte_off  = 512U;

   while (remaining > 0) {
      if (cur_blk != blk && read_block(cur_blk, buf_a) != HAL_OK) {
         my_printf("  read error at block %lu\r\n", (unsigned long)cur_blk);
         return;
      }
      const uint32_t avail = BLOCK_BYTES - byte_off;
      const uint32_t use   = remaining < avail ? remaining : avail;
      for (uint32_t i = byte_off; i < byte_off + use; i++)
         computed += buf_a[i];
      remaining -= use;
      byte_off = 0;
      cur_blk++;
   }

   if (computed == checksum)
      my_printf("  checksum OK (0x%08lx)\r\n", (unsigned long)computed);
   else
      my_printf("  checksum MISMATCH computed 0x%08lx stored 0x%08lx\r\n",
                (unsigned long)computed, (unsigned long)checksum);
}

/* Byte sum of a partition table up to its checksum field. */
static uint32_t pt_sum(const struct nand_pt *pt)
{
   uint32_t sum     = 0;
   const uint8_t *b = (const uint8_t *)pt;
   for (uint32_t i = 0; i < (uint32_t)offsetof(struct nand_pt, checksum); i++)
      sum += b[i];
   return sum;
}

static void check_partition_table(void)
{
   my_printf("partition table: block %u\r\n", NAND_BLOCK_PT);
   if (read_block(NAND_BLOCK_PT, buf_a) != HAL_OK) {
      my_printf("  read error\r\n");
      return;
   }
   const struct nand_pt *pt = (const struct nand_pt *)buf_a;
   if (pt->magic != NAND_PT_MAGIC) {
      my_printf("  bad magic: 0x%08lx\r\n", (unsigned long)pt->magic);
      return;
   }
   if (pt->version != NAND_PT_VERSION) {
      my_printf("  unknown version: %lu\r\n", (unsigned long)pt->version);
      return;
   }
   const uint32_t sum = pt_sum(pt);
   if (sum != pt->checksum) {
      my_printf("  checksum MISMATCH computed 0x%08lx stored 0x%08lx\r\n",
                (unsigned long)sum, (unsigned long)pt->checksum);
      return;
   }
   my_printf("  checksum OK  total_blocks %lu  %lu partition(s)\r\n",
             (unsigned long)pt->total_blocks, (unsigned long)pt->num_parts);
   for (uint32_t i = 0; i < pt->num_parts && i < NAND_PT_MAX_PARTS; i++) {
      const struct nand_part *p = &pt->parts[i];
      my_printf("  [%lu] %-16s  block %lu  len %lu\r\n", (unsigned long)i,
                p->name, (unsigned long)p->start_block,
                (unsigned long)p->num_blocks);
   }
}

static void check_dtb(void)
{
   my_printf("DTB: block %u\r\n", NAND_BLOCK_DTB);
   if (read_block(NAND_BLOCK_DTB, buf_a) != HAL_OK) {
      my_printf("  read error\r\n");
      return;
   }
   /* FDT magic: 0xD00DFEED big-endian */
   const uint8_t *h     = buf_a;
   const uint32_t magic = ((uint32_t)h[0] << 24U) | ((uint32_t)h[1] << 16U) |
                          ((uint32_t)h[2] << 8U) | (uint32_t)h[3];
   if (magic != 0xD00DFEEDU) {
      my_printf("  bad FDT magic: 0x%08lx\r\n", (unsigned long)magic);
      return;
   }
   const uint32_t totalsize = ((uint32_t)h[4] << 24U) |
                              ((uint32_t)h[5] << 16U) | ((uint32_t)h[6] << 8U) |
                              (uint32_t)h[7];
   my_printf("  FDT magic OK  totalsize %lu bytes\r\n",
             (unsigned long)totalsize);
}

void fmc_test_boot(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }
   check_boot_block(0);
   check_boot_block(1);
   check_partition_table();
   check_dtb();
}

void fmc_test_write(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   /* If called with "blk=N" restrict the run to a single block.  This both
    * supports the targeted program-fail injection path and keeps the
    * runtime under the bench step's 10 s sentinel timeout.  Calibration
    * and settings lie past the range either way. */
   if (argc >= 1 && !nand_writable(arg1)) {
      my_printf("fmc_test_write: block %lu is kept\r\n", (unsigned long)arg1);
      return;
   }
   const int single_blk  = (argc >= 1);
   const uint32_t blk_lo = single_blk ? arg1 : 0U;
   const uint32_t blk_hi = single_blk ? (arg1 + 1U) : NAND_BLOCK_CAL;
   const uint32_t n      = blk_hi - blk_lo;

   uint64_t prng     = TEST_SEED;
   uint32_t errors   = 0;
   const uint32_t t0 = HAL_GetTick();
   uint32_t t_print  = t0;

   my_printf("FMC write: %lu blocks\r\n", (unsigned long)n);
   for (uint32_t blk = blk_lo; blk < blk_hi; blk++) {
      prng_fill(buf_a, BLOCK_BYTES, &prng);

      /* Check armed program-fail injection: simulate a NAND_CMD_STATUS FAIL
       * for this block, mark it bad in OOB and in the in-memory table, and
       * stop.  The injection is consumed regardless of HAL outcome so it
       * cannot leak into subsequent ops. */
      int sim_fail = 0;
      if (inject_pgm_fail_armed && inject_pgm_fail_blk == blk) {
         inject_pgm_fail_armed = 0;
         sim_fail              = 1;
      }

      HAL_StatusTypeDef wr = sim_fail ? HAL_ERROR : write_block(blk, buf_a);
      if (wr != HAL_OK) {
         errors++;
         my_printf("pgm: blk %lu status FAIL\r\n", (unsigned long)blk);
         mark_bad_oob(blk);
         bad[blk] = 1;
         my_printf("bad: blk %lu runtime-marked\r\n", (unsigned long)blk);
         if (single_blk)
            return;
      }
      const uint32_t now = HAL_GetTick();
      if ((now - t_print) >= 2000U) {
         my_printf("\rblk %lu/%lu  ", (unsigned long)blk + 1UL,
                   (unsigned long)n);
         print_mbs((blk - blk_lo + 1U) * BLOCK_BYTES, now - t0);
         my_printf("  (%lu errs)  ", (unsigned long)errors);
         t_print = now;
         if (console_interrupted()) {
            my_printf("\r\ninterrupted\r\n");
            return;
         }
      }
   }
   const uint32_t elapsed = HAL_GetTick() - t0;
   my_printf("\r\ndone: %lu errs, %lu s, avg ", (unsigned long)errors,
             (unsigned long)(elapsed / 1000U));
   print_mbs(n * BLOCK_BYTES, elapsed);
   my_printf("\r\n");
}

void fmc_inject_pgm_fail(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   if (argc < 1) {
      my_printf("usage: fmc_inject_pgm_fail blk=N\r\n");
      return;
   }
   inject_pgm_fail_armed = 1;
   inject_pgm_fail_blk   = arg1;
   my_printf("inject: blk %lu next-pgm FAIL\r\n", (unsigned long)arg1);
}

/* Helper for fmc_corrupt_pt / fmc_corrupt_dtb: erase one physical block,
 * then program a deterministic non-0xFF pattern (0x55) into every page.
 * Programming a single non-erased pattern over a freshly-erased block is
 * a small, contained primitive that the bench can call from the
 * bootloader prompt (no Linux trip required) to wipe the primary PT or
 * DTB copies while leaving the mirror slots (blocks 44/45) untouched.
 * Returns 0 on success, -1 on any HAL error.
 *
 * Note: we deliberately *do not* mark the block bad in OOB. The
 * mirror-fall-back path is exercised by content corruption, not by a
 * bad block, so the primary is still read and `dtb: bad magic` is what
 * catches it. */
static int corrupt_block_pattern(uint32_t blk, uint8_t pattern)
{
   if (erase_block(blk) != HAL_OK)
      return -1;
   memset(buf_a, (int)pattern, BLOCK_BYTES);
   if (write_block(blk, buf_a) != HAL_OK)
      return -1;
   return 0;
}

/* `fmc_corrupt_pt` -- overwrite the primary partition-table block
 * (NAND_BLOCK_PT) with a 0x55 fill so its magic no longer matches
 * `NAND_PT_MAGIC`; the mirror (NAND_BLOCK_PT_MIRROR) is left, so the next
 * `fmc_bload` takes `pt: primary checksum mismatch` and then
 * `pt: using mirror`. */
void fmc_corrupt_pt(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }
   if (corrupt_block_pattern(NAND_BLOCK_PT, 0x55U) != 0) {
      my_printf("corrupt: pt block %lu wipe FAILED\r\n",
                (unsigned long)NAND_BLOCK_PT);
      return;
   }
   my_printf("corrupt: pt block %lu wiped\r\n", (unsigned long)NAND_BLOCK_PT);
}

/* `fmc_corrupt_dtb` -- overwrite the primary DTB block (NAND_BLOCK_DTB)
 * with a 0x55 fill so the FDT magic no longer matches; the mirror
 * (NAND_BLOCK_DTB_MIRROR) is left, so the next `fmc_bload` takes
 * `dtb: bad magic` and then `dtb: using mirror`. */
void fmc_corrupt_dtb(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }
   if (corrupt_block_pattern(NAND_BLOCK_DTB, 0x55U) != 0) {
      my_printf("corrupt: dtb block %lu wipe FAILED\r\n",
                (unsigned long)NAND_BLOCK_DTB);
      return;
   }
   my_printf("corrupt: dtb block %lu wiped\r\n", (unsigned long)NAND_BLOCK_DTB);
}

void fmc_test_read(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   const uint32_t n  = NAND_BLOCK_CAL;
   uint64_t prng     = TEST_SEED;
   uint32_t bit_errs = 0;
   uint32_t rd_errs  = 0;
   const uint32_t t0 = HAL_GetTick();
   uint32_t t_print  = t0;

   my_printf("FMC read: %lu blocks\r\n", (unsigned long)n);
   for (uint32_t blk = 0; blk < n; blk++) {
      prng_fill(buf_a, BLOCK_BYTES, &prng);
      if (read_block(blk, buf_b) != HAL_OK) {
         rd_errs++;
         continue;
      }
      for (uint32_t i = 0; i < BLOCK_BYTES; i++) {
         const uint8_t diff = buf_b[i] ^ buf_a[i];
         if (diff)
            bit_errs += popcount8(diff);
      }
      const uint32_t now = HAL_GetTick();
      if ((now - t_print) >= 2000U) {
         my_printf("\rblk %lu/%lu  ", (unsigned long)blk + 1UL,
                   (unsigned long)n);
         print_mbs((blk + 1) * BLOCK_BYTES, now - t0);
         my_printf("  (%lu bit errs)  ", (unsigned long)bit_errs);
         t_print = now;
         if (console_interrupted()) {
            my_printf("\r\ninterrupted\r\n");
            return;
         }
      }
   }
   const uint32_t elapsed = HAL_GetTick() - t0;
   my_printf("\r\ndone: %lu rd errs, %lu bit errs (post-ECC), %lu s, avg ",
             (unsigned long)rd_errs, (unsigned long)bit_errs,
             (unsigned long)(elapsed / 1000U));
   print_mbs(n * BLOCK_BYTES, elapsed);
   my_printf("\r\n");
}

void fmc_scan(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   const uint32_t total = nand_total_blocks();
   uint32_t count       = 0;
   scanned              = 0;
   for (uint32_t blk = 0; blk < total; blk++) {
      const int b = is_bad_oob(blk);
      bad[blk]    = (uint8_t)b;
      scanned     = blk + 1U;
      if (b) {
         my_printf("bad: blk %lu\r\n", (unsigned long)blk);
         count++;
      }
   }
   my_printf("scan done: %lu bad / %lu total\r\n", (unsigned long)count,
             (unsigned long)total);
}

/* The entry named `name` of `pt`, or NULL. */
static const struct nand_part *pt_part(const struct nand_pt *pt,
                                       const char *name)
{
   for (uint32_t i = 0; i < pt->num_parts && i < NAND_PT_MAX_PARTS; i++)
      if (strncmp(pt->parts[i].name, name, sizeof(pt->parts[i].name)) == 0)
         return &pt->parts[i];
   return NULL;
}

/* The partition table in the DDR image, if this layout can flush it: a
 * valid table with every partition at its extent, each no larger than its
 * extent, and the image ending with the rootfs.  An image built for
 * another layout is refused rather than written over calibration or
 * settings. */
static const struct nand_pt *image_pt(void)
{
   static const struct {
      const char *name;
      uint32_t start;
      uint32_t max;
   } want[] = {
       {"bootloader", NAND_BLOCK_BOOT,   NAND_BLOCK_SPLASH - NAND_BLOCK_BOOT     },
       {"ptable",     NAND_BLOCK_PT,     1U                                      },
       {"dtb",        NAND_BLOCK_DTB,    1U                                      },
       {"kernel",     NAND_BLOCK_KERNEL, NAND_BLOCK_PT_MIRROR - NAND_BLOCK_KERNEL},
       {"rootfs",     NAND_BLOCK_ROOTFS, NAND_ROOTFS_BLOCKS                      },
       {"cal",        NAND_BLOCK_CAL,    NAND_CAL_BLOCKS                         },
       {"nvdata",     NAND_BLOCK_NVDATA, NAND_BLOCK_END - NAND_BLOCK_NVDATA      },
   };
   const struct nand_pt *const pt =
       (const struct nand_pt *)(FMC_DDR_BUF_ADDR +
                                (uint32_t)(NAND_BLOCK_PT * BLOCK_BYTES));
   if (pt->magic != NAND_PT_MAGIC || pt->version != NAND_PT_VERSION) {
      my_printf("image: no partition table\r\n");
      return NULL;
   }
   if (pt_sum(pt) != pt->checksum) {
      my_printf("image: partition table checksum mismatch\r\n");
      return NULL;
   }
   for (uint32_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
      const struct nand_part *e = pt_part(pt, want[i].name);
      if (e == NULL || e->start_block != want[i].start ||
          e->num_blocks > want[i].max) {
         my_printf("image: %s is not where this bootloader keeps it\r\n",
                   want[i].name);
         return NULL;
      }
   }
   const struct nand_part *splash = pt_part(pt, "splash");
   if (splash != NULL && (splash->start_block != NAND_BLOCK_SPLASH ||
                          splash->num_blocks > NAND_SPLASH_BLOCKS)) {
      my_printf("image: splash is not where this bootloader keeps it\r\n");
      return NULL;
   }
   if (pt->total_blocks !=
       NAND_BLOCK_ROOTFS + pt_part(pt, "rootfs")->num_blocks) {
      my_printf("image: total_blocks %lu does not end with the rootfs\r\n",
                (unsigned long)pt->total_blocks);
      return NULL;
   }
   return pt;
}

/* Flush one good physical block from DDR src to NAND phys.
 * Returns: 0 = written, -1 = newly bad. */
static int flush_one_block(uint32_t phys, const uint8_t *src, uint32_t ppb)
{
   if (erase_block(phys) != HAL_OK) {
      my_printf("\rnewly bad %lu (flush erase)\r\n", (unsigned long)phys);
      mark_bad_oob(phys);
      bad[phys] = 1;
      return -1;
   }

   for (uint32_t pg = 0; pg < ppb; pg++) {
      if (write_page(phys, pg, src + (pg * hnand.Config.PageSize)) != HAL_OK) {
         my_printf("\rnewly bad %lu (flush write)\r\n", (unsigned long)phys);
         mark_bad_oob(phys);
         bad[phys] = 1;
         return -1;
      }
   }
   return 0;
}

/* Erase the good blocks of a skipping extent after its first `used`
 * image blocks, so nothing of an earlier image is left in it. */
static void erase_rest(uint32_t start, uint32_t used, uint32_t end,
                       uint32_t *erased, uint32_t *bad_new)
{
   uint32_t phys = start;
   if (used > 0U) {
      phys = nand_map(start + used - 1U, block_is_bad);
      if (phys == NAND_NONE)
         return;
      phys++;
   }
   for (; phys < end && nand_writable(phys); phys++) {
      if (block_is_bad(phys))
         continue;
      if (erase_block(phys) == HAL_OK) {
         (*erased)++;
      } else {
         my_printf("\rnewly bad %lu (erase)\r\n", (unsigned long)phys);
         mark_bad_oob(phys);
         bad[phys] = 1;
         (*bad_new)++;
      }
   }
}

/* Whether image block `img` of a whole image carries data: a kernel or
 * rootfs block past its payload is left out, and erased instead. */
static int img_has_data(const struct nand_pt *pt, uint32_t img)
{
   if (img >= NAND_BLOCK_KERNEL && img < NAND_BLOCK_PT_MIRROR)
      return img < NAND_BLOCK_KERNEL + pt_part(pt, "kernel")->num_blocks;
   return 1;
}

/* Writes image block `img` from `src`, retiring blocks that fail to
 * program.  Returns 0 once written, 1 when its fixed block is bad and it is
 * skipped, -1 when the flush has to stop. */
static int flush_image_block(uint32_t img, const uint8_t *src, uint32_t ppb,
                             uint32_t *bad_new)
{
   for (;;) {
      const uint32_t phys = nand_map(img, block_is_bad);
      if (phys == NAND_NONE) {
         const struct nand_extent *e = nand_extent_of(img);
         if (e != NULL && e->kind == NAND_FIXED) {
            my_printf("\rblock %lu is bad: not written\r\n",
                      (unsigned long)img);
            return 1;
         }
         fmc_flush_active = 0;
         my_printf("\r\nfmc_flush: no good block left for image block "
                   "%lu; stopped\r\n",
                   (unsigned long)img);
         return -1;
      }
      if (!nand_writable(phys)) {
         fmc_flush_active = 0;
         my_printf("\r\nfmc_flush: BUG: block %lu is kept; stopped\r\n",
                   (unsigned long)phys);
         return -1;
      }
      if (flush_one_block(phys, src, ppb) == 0)
         return 0;
      (*bad_new)++;
   }
}

void fmc_flush(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   /* A whole image goes by its partition table; `fmc_flush n` writes the
    * first n image blocks the same way, as for a bootloader alone. */
   const uint32_t ppb       = hnand.Config.BlockSize;
   const struct nand_pt *pt = NULL;
   uint32_t n               = 0U;
   if (argc >= 1 && arg1 > 0) {
      if (arg1 > NAND_BLOCK_CAL) {
         my_printf("fmc_flush: at most %lu blocks\r\n",
                   (unsigned long)NAND_BLOCK_CAL);
         return;
      }
      n = arg1;
   } else {
      pt = image_pt();
      if (pt == NULL) {
         my_printf("fmc_flush: nothing written\r\n");
         return;
      }
      n = pt->total_blocks;
   }
   const uint8_t *const ddr = (const uint8_t *)FMC_DDR_BUF_ADDR;

   fmc_flush_active = 1;

   uint32_t written  = 0;
   uint32_t skipped  = 0;
   uint32_t bad_new  = 0;
   uint32_t erased   = 0;
   const uint32_t t0 = HAL_GetTick();
   uint32_t t_print  = t0;

   my_printf("FMC flush: %lu blocks\r\n", (unsigned long)n);

   for (uint32_t img = 0; img < n; img++) {
      if (pt != NULL && !img_has_data(pt, img))
         continue;
      const int r =
          flush_image_block(img, ddr + (img * BLOCK_BYTES), ppb, &bad_new);
      if (r < 0)
         return;
      if (r == 0)
         written++;
      else
         skipped++;

      const uint32_t now = HAL_GetTick();
      if ((now - t_print) >= 2000U) {
         my_printf("\rblk %lu/%lu  ", (unsigned long)img + 1UL,
                   (unsigned long)n);
         print_mbs((img + 1U) * BLOCK_BYTES, now - t0);
         my_printf("  (%lu written, %lu skipped)  ", (unsigned long)written,
                   (unsigned long)skipped);
         t_print = now;
         if (console_interrupted()) {
            fmc_flush_active = 0;
            my_printf("\r\ninterrupted\r\n");
            return;
         }
      }
   }

   if (pt != NULL) {
      my_printf("\r\nerasing the rest of the kernel and rootfs\r\n");
      erase_rest(NAND_BLOCK_KERNEL, pt_part(pt, "kernel")->num_blocks,
                 NAND_BLOCK_PT_MIRROR, &erased, &bad_new);
      erase_rest(NAND_BLOCK_ROOTFS, pt_part(pt, "rootfs")->num_blocks,
                 NAND_BLOCK_CAL, &erased, &bad_new);
   }

   fmc_flush_active       = 0;
   usb_written_end_lba    = 0U;
   const uint32_t elapsed = HAL_GetTick() - t0;
   my_printf("\r\ndone: %lu written, %lu skipped, %lu erased, "
             "%lu new-bad, %lu s, avg ",
             (unsigned long)written, (unsigned long)skipped,
             (unsigned long)erased, (unsigned long)bad_new,
             (unsigned long)(elapsed / 1000U));
   print_mbs(written * BLOCK_BYTES, elapsed);
   my_printf("\r\n");
}

/* Load all blocks of a NAND partition into DDR. Returns 0 on success. */
static int load_partition(const char *label, const struct nand_part *p,
                          uint8_t *dst)
{
   for (uint32_t i = 0; i < p->num_blocks; i++) {
      const uint32_t phys = nand_map(p->start_block + i, block_is_bad);
      if (phys == NAND_NONE) {
         my_printf("bload: %s block %lu missing\r\n", label, (unsigned long)i);
         return -1;
      }
      if (read_block(phys, dst + (i * BLOCK_BYTES)) != HAL_OK) {
         my_printf("bload: %s read error blk %lu\r\n", label, (unsigned long)i);
         return -1;
      }
   }
   return 0;
}

/* Check FDT magic (0xD00DFEED big-endian) at the supplied address. */
static int dtb_magic_ok(uint32_t addr)
{
   const uint8_t *h     = (const uint8_t *)addr;
   const uint32_t magic = ((uint32_t)h[0] << 24U) | ((uint32_t)h[1] << 16U) |
                          ((uint32_t)h[2] << 8U) | (uint32_t)h[3];
   return magic == 0xD00DFEEDU;
}

/* Load DTB partition and patch initrd addresses if present.  DTB is optional;
 * returns 0 if dtb_p is NULL (bare kernel boot).
 *
 * The DTB block can be corrupted independently of the PT (the mission's
 * dtb-corruption step uses `flash_erase` + random `nandwrite` on the dtb
 * MTD partition). If the primary copy does not have the FDT magic at
 * DEF_DTB_ADDR after loading, fall back to the DTB mirror at fixed
 * physical block NAND_BLOCK_DTB_MIRROR. We log `dtb: bad magic` on the
 * primary miss and `dtb: using mirror` once the mirror read produces a
 * valid header. The mirror is read directly by physical block (one
 * block; the on-flash DTB has always fit in one block). */
static int load_dtb(const struct nand_part *dtb_p, int have_initrd,
                    uint32_t initrd_end)
{
   if (!dtb_p) {
      my_printf("bload: no dtb partition -- booting without DTB\r\n");
      return 0;
   }
   my_printf("bload: DTB  blk %lu+%lu -> 0x%08lx\r\n",
             (unsigned long)dtb_p->start_block,
             (unsigned long)dtb_p->num_blocks, (unsigned long)DEF_DTB_ADDR);
   int primary_ok =
       (load_partition("DTB", dtb_p, (uint8_t *)DEF_DTB_ADDR) == 0) &&
       dtb_magic_ok(DEF_DTB_ADDR);
   if (!primary_ok) {
      my_printf("dtb: bad magic\r\n");
      if (read_block(NAND_BLOCK_DTB_MIRROR, (uint8_t *)DEF_DTB_ADDR) !=
          HAL_OK) {
         my_printf("bload: DTB mirror read error\r\n");
         return -1;
      }
      if (!dtb_magic_ok(DEF_DTB_ADDR)) {
         my_printf("bload: DTB mirror bad magic\r\n");
         return -1;
      }
      my_printf("dtb: using mirror\r\n");
   }
   if (have_initrd)
      return dtb_patch_initrd(DEF_INITRD_ADDR, initrd_end);
   return 0;
}

/* Moves a gzip initrd from the USB DDR buffer to DEF_INITRD_ADDR and
 * returns 1, or returns 0 when there is none.  `*initrd_end` is set when
 * the written size is known. */
static int bload_initrd(uint32_t *initrd_end)
{
   const uint8_t *h = (const uint8_t *)FMC_DDR_BUF_ADDR;
   if (h[0] != 0x1fU || h[1] != 0x8bU)
      return 0;
   const uint32_t written = fmc_usb_written_bytes();
   const uint32_t max     = DEF_INITRD_END - DEF_INITRD_ADDR;
   if (written > 0U && written <= max)
      *initrd_end = DEF_INITRD_ADDR + written;
   my_printf("bload: initrd at 0x%08lx -> 0x%08lx (%lu B)\r\n",
             (unsigned long)FMC_DDR_BUF_ADDR, (unsigned long)DEF_INITRD_ADDR,
             (unsigned long)(*initrd_end - DEF_INITRD_ADDR));
   memcpy((void *)DEF_INITRD_ADDR, (const void *)FMC_DDR_BUF_ADDR,
          *initrd_end - DEF_INITRD_ADDR);
   return 1;
}

/* Read partition table: direct physical reads on the fixed PT block and
 * its mirror slot. On any failure of the primary copy (read error, bad
 * magic, bad version, checksum mismatch) the bootloader prints
 * `pt: primary checksum mismatch` and falls through to the mirror copy; on
 * mirror success it prints `pt: using mirror`.  NULL when neither is
 * usable. */
static const struct nand_pt *bload_pt(void)
{
   if (read_block(NAND_BLOCK_PT, buf_a) == HAL_OK) {
      const struct nand_pt *cand = (const struct nand_pt *)buf_a;
      if (cand->magic == NAND_PT_MAGIC && cand->version == NAND_PT_VERSION &&
          pt_sum(cand) == cand->checksum)
         return cand;
   }

   my_printf("pt: primary checksum mismatch\r\n");
   if (read_block(NAND_BLOCK_PT_MIRROR, buf_a) != HAL_OK) {
      my_printf("bload: PT mirror read error\r\n");
      return NULL;
   }
   const struct nand_pt *cand = (const struct nand_pt *)buf_a;
   if (cand->magic != NAND_PT_MAGIC) {
      my_printf("bload: bad PT mirror magic 0x%08lx\r\n",
                (unsigned long)cand->magic);
      return NULL;
   }
   if (cand->version != NAND_PT_VERSION) {
      my_printf("bload: bad PT mirror version %lu\r\n",
                (unsigned long)cand->version);
      return NULL;
   }
   if (pt_sum(cand) != cand->checksum) {
      my_printf("bload: PT mirror checksum mismatch\r\n");
      return NULL;
   }
   my_printf("pt: using mirror\r\n");
   return cand;
}

void fmc_bload(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   fmc_kernel_loaded = 0;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   /* Relocate initrd from USB DDR buffer if present (gzip magic). */
   uint32_t initrd_end   = DEF_INITRD_END; /* updated if size is known */
   const int have_initrd = bload_initrd(&initrd_end);

   const struct nand_pt *pt = bload_pt();
   if (pt == NULL)
      return;

   /* Find kernel and dtb partitions. */
   const struct nand_part *kern_p = NULL;
   const struct nand_part *dtb_p  = NULL;
   for (uint32_t i = 0; i < pt->num_parts && i < NAND_PT_MAX_PARTS; i++) {
      if (strcmp(pt->parts[i].name, "kernel") == 0)
         kern_p = &pt->parts[i];
      else if (strcmp(pt->parts[i].name, "dtb") == 0)
         dtb_p = &pt->parts[i];
   }
   if (!kern_p) {
      my_printf("bload: no kernel partition\r\n");
      return;
   }
   if (load_dtb(dtb_p, have_initrd, initrd_end) != 0)
      return;

   /* Load kernel. */
   my_printf("bload: kernel blk %lu+%lu -> 0x%08lx\r\n",
             (unsigned long)kern_p->start_block,
             (unsigned long)kern_p->num_blocks, (unsigned long)DEF_LINUX_ADDR);
   if (load_partition("kernel", kern_p, (uint8_t *)DEF_LINUX_ADDR) != 0) {
      my_printf("bload: refused\r\n");
      return;
   }

   /* Kernel hash contract: when BLOAD_KERNEL_HASH_CHECK is 1 the digest
    * over the block-padded kernel image at DEF_LINUX_ADDR must match
    * pt->kernel_sha256, otherwise emit `kernel: hash mismatch` and
    * `bload: refused` and skip marking the kernel loaded. */
#if BLOAD_KERNEL_HASH_CHECK
   {
      uint8_t digest[32];
      const uint32_t hash_len = kern_p->num_blocks * BLOCK_BYTES;
      if (bload_sha256_hw((const uint8_t *)DEF_LINUX_ADDR, hash_len, digest) !=
          0) {
         my_printf(
             "kernel: HASH block did not answer, hashing in software\r\n");
         bload_kernel_sha256_compute((const uint8_t *)DEF_LINUX_ADDR, hash_len,
                                     digest);
      }
      if (memcmp(digest, pt->kernel_sha256, 32) != 0) {
         my_printf("kernel: hash mismatch\r\n");
         my_printf("bload: refused\r\n");
         return;
      }
   }
#endif

   fmc_kernel_loaded = 1;
   my_printf("bload: done\r\n");
}

void fmc_load(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   if (!nand_ready) {
      my_printf("FMC: not initialised\r\n");
      return;
   }

   /* The image back as fmc_flush lays it out: a bad fixed block reads as
    * erased. */
   const uint32_t n =
       (argc >= 1 && arg1 > 0 && arg1 < NAND_BLOCK_CAL) ? arg1 : NAND_BLOCK_CAL;
   uint8_t *const ddr = (uint8_t *)FMC_DDR_BUF_ADDR;

   fmc_flush_active = 1;

   uint32_t rd_errs  = 0;
   uint32_t missing  = 0;
   const uint32_t t0 = HAL_GetTick();
   uint32_t t_print  = t0;

   my_printf("FMC load: %lu blocks\r\n", (unsigned long)n);

   for (uint32_t img = 0; img < n; img++) {
      uint8_t *const dst  = ddr + (img * BLOCK_BYTES);
      const uint32_t phys = nand_map(img, block_is_bad);
      if (phys == NAND_NONE) {
         memset(dst, 0xFF, BLOCK_BYTES);
         missing++;
      } else if (read_block(phys, dst) != HAL_OK) {
         rd_errs++;
      }

      const uint32_t now = HAL_GetTick();
      if ((now - t_print) >= 2000U) {
         my_printf("\rblk %lu/%lu  ", (unsigned long)img + 1UL,
                   (unsigned long)n);
         print_mbs((img + 1U) * BLOCK_BYTES, now - t0);
         my_printf("  (%lu rd errs)  ", (unsigned long)rd_errs);
         t_print = now;
         if (console_interrupted()) {
            fmc_flush_active = 0;
            my_printf("\r\ninterrupted\r\n");
            return;
         }
      }
   }

   fmc_flush_active       = 0;
   const uint32_t elapsed = HAL_GetTick() - t0;
   my_printf("\r\ndone: %lu rd errs, %lu without a good block, %lu s, avg ",
             (unsigned long)rd_errs, (unsigned long)missing,
             (unsigned long)(elapsed / 1000U));
   print_mbs(n * BLOCK_BYTES, elapsed);
   my_printf("\r\n");
}

#else // NAND_FLASH

void fmc_init(void)
{
}

#endif // NAND_FLASH

// end file fmc.c
