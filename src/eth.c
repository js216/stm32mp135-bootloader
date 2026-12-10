// SPDX-License-Identifier: MIT

/**
 * @file eth.h
 * @brief Ethernet test
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#include "eth.h"

#include "board.h"

#if ETHERNET

#include <stdint.h>

#include "irq.h"
#include "irq_ctrl.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal.h"
#include "stm32mp13xx_hal_def.h"
#include "stm32mp13xx_hal_eth.h"
#include "stm32mp13xx_hal_gpio.h"
#include "stm32mp13xx_hal_rcc.h"
#include <inttypes.h>
#include <string.h>

#if USE_MCP23x17
#include "mcp.h"
#endif

#define ETH_MAC_ADDR0  0x00U
#define ETH_MAC_ADDR1  0x19U
#define ETH_MAC_ADDR2  0xB3U
#define ETH_MAC_ADDR3  0x12U
#define ETH_MAC_ADDR4  0x00U
#define ETH_MAC_ADDR5  0x00U
#define ETH_TIMEOUT_MS 1000U

#define ETH_MAC_BASE_ADDR 0x5800A000U
#define ETH_MMC_BASE_ADDR (ETH_MAC_BASE_ADDR + 0x700U)
#define ETH_REG(off)      (*(volatile uint32_t *)(ETH_MAC_BASE_ADDR + (off)))
#define MMC_REG(off)      (*(volatile uint32_t *)(ETH_MMC_BASE_ADDR + (off)))

#define LAN8742_ADDR              ((uint16_t)0x0000U)
#define LAN8742_BCR               ((uint16_t)0x0000U)
#define LAN8742_BSR               ((uint16_t)0x0001U)
#define LAN8742_PHYI1R            ((uint16_t)0x0002U)
#define LAN8742_PHYI2R            ((uint16_t)0x0003U)
#define LAN8742_PHYSMR            ((uint16_t)0x0012U)
#define LAN8742_PHYSCSR           ((uint16_t)0x001FU)
#define LAN8742_PHYSECR           ((uint16_t)0x001AU)
#define LAN8742_PHYSCSIR          ((uint16_t)0x001BU)
#define LAN8742_PHYISFR           ((uint16_t)0x001DU)
#define LAN8742_BCR_SOFT_RESET    ((uint16_t)0x8000U)
#define LAN8742_BCR_AUTONEGO_EN   ((uint16_t)0x1000U)
#define LAN8742_BSR_LINK_STATUS   ((uint16_t)0x0004U)
#define LAN8742_BSR_AUTONEGO_CPLT ((uint16_t)0x0020U)
#define LAN8742_PHYSCSR_10BT_HD   ((uint16_t)0x0004U)
#define LAN8742_PHYSCSR_10BT_FD   ((uint16_t)0x0014U)
#define LAN8742_PHYSCSR_100BTX_HD ((uint16_t)0x0008U)
#define LAN8742_PHYSCSR_100BTX_FD ((uint16_t)0x0018U)
#define LAN8742_PHYID1_EXPECT     ((uint16_t)0x0007U)
#define LAN8742_PHYID2_EXPECT     ((uint16_t)0xC131U)

// global variables
static ETH_HandleTypeDef eth_handle;
static ETH_TxPacketConfigTypeDef tx_conf;

// descriptors
__attribute__((
    aligned(32))) static ETH_DMADescTypeDef rx_dma_desc[ETH_RX_DESC_CNT];
__attribute__((
    aligned(32))) static ETH_DMADescTypeDef tx_dma_desc[ETH_TX_DESC_CNT];
__attribute__((aligned(32))) static uint8_t tx_buf[1536];
__attribute__((aligned(32))) static ETH_BufferTypeDef tx_buf_desc;

static void eth_pin_init(void)
{
   GPIO_InitTypeDef init = {0};
   init.Speed            = GPIO_SPEED_FREQ_HIGH;
   init.Mode             = GPIO_MODE_AF_PP;
   init.Pull             = GPIO_NOPULL;

#ifdef ETH_RX_CLK_PORT
   init.Pin       = ETH_RX_CLK_PIN;
   init.Alternate = ETH_RX_CLK_AF;
   HAL_GPIO_Init(ETH_RX_CLK_PORT, &init);
#endif

#ifdef ETH_CLK_PORT
   init.Pin       = ETH_CLK_PIN;
   init.Alternate = ETH_CLK_AF;
   HAL_GPIO_Init(ETH_CLK_PORT, &init);
#endif

   init.Pin       = ETH_MDIO_PIN;
   init.Alternate = ETH_MDIO_AF;
   HAL_GPIO_Init(ETH_MDIO_PORT, &init);

   init.Pin       = ETH_TX_EN_PIN;
   init.Alternate = ETH_TX_EN_AF;
   HAL_GPIO_Init(ETH_TX_EN_PORT, &init);

   init.Pin       = ETH_CRS_DV_PIN;
   init.Alternate = ETH_CRS_DV_AF;
   HAL_GPIO_Init(ETH_CRS_DV_PORT, &init);

   init.Pin       = ETH_RXD0_PIN;
   init.Alternate = ETH_RXD0_AF;
   HAL_GPIO_Init(ETH_RXD0_PORT, &init);

   init.Pin       = ETH_RXD1_PIN;
   init.Alternate = ETH_RXD1_AF;
   HAL_GPIO_Init(ETH_RXD1_PORT, &init);

   init.Pin       = ETH_MDC_PIN;
   init.Alternate = ETH_MDC_AF;
   HAL_GPIO_Init(ETH_MDC_PORT, &init);

   init.Pin       = ETH_TXD0_PIN;
   init.Alternate = ETH_TXD0_AF;
   HAL_GPIO_Init(ETH_TXD0_PORT, &init);

   init.Pin       = ETH_TXD1_PIN;
   init.Alternate = ETH_TXD1_AF;
   HAL_GPIO_Init(ETH_TXD1_PORT, &init);

#if USE_MCP23x17
   mcp_init();
   mcp_set_pin_mode(ETH_NRST_PIN, true);
   mcp_pin_write(ETH_NRST_PIN, true);
#else
   init.Speed = GPIO_SPEED_FREQ_LOW;
   init.Mode  = GPIO_MODE_OUTPUT_PP;
   init.Pin   = ETH_NRST_PIN;
   HAL_GPIO_Init(ETH_NRST_PORT, &init);
   HAL_GPIO_WritePin(ETH_NRST_PORT, ETH_NRST_PIN, GPIO_PIN_SET);
#endif
}

/**
 * @brief Initialize LAN8742 PHY over MDIO.
 *
 * Performs a software reset, enables auto-negotiation, and verifies
 * that the PHY responds over MDIO. Does not wait for link-up,
 * so can be called with no cable connected.
 *
 * @retval 0  PHY responded over MDIO, initialization complete.
 * @retval -1 MDIO access failed.
 */
static int eth_phy_init(void)
{
   uint32_t v   = 0;
   uint32_t id1 = 0;
   uint32_t id2 = 0;
   uint32_t t0  = 0;

   HAL_ETH_SetMDIOClockRange(&eth_handle);

   /* Reset PHY */
   if (HAL_ETH_WritePHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BCR,
                                LAN8742_BCR_SOFT_RESET) != HAL_OK) {
      my_printf("PHY reset write failed\r\n");
      return -1;
   }

   /* Wait for reset to complete (typically a few ms) */
   t0 = HAL_GetTick();
   do {
      if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BCR, &v) !=
          HAL_OK) {
         my_printf("PHY BCR read failed\r\n");
         return -1;
      }
      if ((HAL_GetTick() - t0) > ETH_TIMEOUT_MS) {
         my_printf("PHY reset timeout\r\n");
         return -1;
      }
   } while (v & LAN8742_BCR_SOFT_RESET);

   /* Enable auto-negotiation */
   v |= LAN8742_BCR_AUTONEGO_EN;
   if (HAL_ETH_WritePHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BCR, v) !=
       HAL_OK) {
      my_printf("Enable auto-negotiation failed\r\n");
      return -1;
   }

   /* Optional: read PHY ID to verify MDIO communication */
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYI1R,
                               &id1) != HAL_OK ||
       HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYI2R,
                               &id2) != HAL_OK) {
      my_printf("PHY ID read failed\r\n");
      return -1;
   }

   // Check ID of the PHY is correct
   if ((id1 != LAN8742_PHYID1_EXPECT) || (id2 != LAN8742_PHYID2_EXPECT)) {
      my_printf("Unexpected PHY ID: 0x%04" PRIX32 " 0x%04" PRIX32 "\r\n", id1,
                id2);
      return -1;
   }

   return 0;
}

static void eth_desc_init(void)
{
   static uint8_t mac[6] = {
       ETH_MAC_ADDR0, ETH_MAC_ADDR1, ETH_MAC_ADDR2,
       ETH_MAC_ADDR3, ETH_MAC_ADDR4, ETH_MAC_ADDR5,
   };

   memset(&tx_conf, 0, sizeof(ETH_TxPacketConfigTypeDef));
   tx_conf.Attributes =
       ETH_TX_PACKETS_FEATURES_CSUM | ETH_TX_PACKETS_FEATURES_CRCPAD;
   tx_conf.ChecksumCtrl = ETH_CHECKSUM_IPHDR_PAYLOAD_INSERT_PHDR_CALC;
   tx_conf.CRCPadCtrl   = ETH_CRC_PAD_INSERT;

   memset(&tx_buf_desc, 0, sizeof(tx_buf_desc));
   tx_buf_desc.buffer = tx_buf;
   tx_buf_desc.next   = NULL;
   tx_conf.TxBuffer   = &tx_buf_desc;

   eth_handle.Instance            = ETH;
   eth_handle.Init.MACAddr        = &mac[0];
   eth_handle.Init.MediaInterface = HAL_ETH_RMII_MODE;
   eth_handle.Init.TxDesc         = tx_dma_desc;
   eth_handle.Init.RxDesc         = rx_dma_desc;
   eth_handle.Init.RxBuffLen      = 1536;
   eth_handle.Init.ClockSelection = ETH_CLK_SRC;
}

void eth_init(void)
{
   eth_pin_init();

   __HAL_RCC_ETH1CK_CLK_ENABLE();
   __HAL_RCC_ETH1MAC_CLK_ENABLE();
   __HAL_RCC_ETH1TX_CLK_ENABLE();
   __HAL_RCC_ETH1RX_CLK_ENABLE();

   eth_desc_init();

   if (HAL_ETH_Init(&eth_handle) != HAL_OK) {
      my_printf("HAL_ETH_Init(&eth_handle) != HAL_OK\r\n");
      return;
   }

   IRQ_SetPriority(ETH1_IRQn, PRIO_ETH);
   IRQ_Enable(ETH1_IRQn);

   if (eth_phy_init() != 0) {
      my_printf("eth_phy_init() != 0\r\n");
      return;
   }

   HAL_ETH_Start(&eth_handle);
}

void eth_status(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   // Read Basic Control Register
   uint32_t bcr = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BCR, &bcr) !=
       HAL_OK) {
      my_printf("PHY BCR read failed\r\n");
      return;
   }

   // Read Basic Status Register
   uint32_t v = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BSR, &v) !=
       HAL_OK) {
      my_printf("PHY BSR read failed\r\n");
      return;
   }

   // Read Special Control/Status Register
   uint32_t phy_status = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYSCSR,
                               &phy_status) != HAL_OK) {
      my_printf("PHY PHYSCSR read failed\r\n");
      return;
   }

   // Read Interrupt Source Flag Register
   uint32_t isfr = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYISFR,
                               &isfr) != HAL_OK) {
      my_printf("PHY PHYISFR read failed\r\n");
      return;
   }

   // Read Special Modes Register
   uint32_t smr = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYSMR,
                               &smr) != HAL_OK) {
      my_printf("PHY PHYSMR read failed\r\n");
      return;
   }

   // Read Symbol Error Counter Register
   uint32_t secr = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYSCSR,
                               &secr) != HAL_OK) {
      my_printf("PHY PHYSECR read failed\r\n");
      return;
   }

   // Read Special Control/Status Indications Register
   uint32_t scsir = 0;
   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_PHYSCSR,
                               &scsir) != HAL_OK) {
      my_printf("PHY PHYSCSIR read failed\r\n");
      return;
   }

   if ((v & LAN8742_BSR_LINK_STATUS) == 0U) {
      my_printf("Link is down (no cable or remote inactive)\r\n");
      my_printf("  BCR = 0x%04" PRIX32 "\r\n", bcr);
      my_printf("  BSR = 0x%04" PRIX32 ", PHYSCSR = 0x%04" PRIX32 ", ", v,
                phy_status);
      my_printf("ISFR = 0x%04" PRIX32 ", ", isfr);
      my_printf("SMR = 0x%04" PRIX32 "\r\n", smr);
      my_printf("  SECR = 0x%04" PRIX32 ", ", secr);
      my_printf("SCSIR = 0x%04" PRIX32 ", ", scsir);
      my_printf("SYSCFG_PMCSETR = 0x%04" PRIX32 "\r\n", SYSCFG->PMCSETR);
      return;
   }

   // Determine speed
   const int speed_100 = (phy_status & (uint32_t)(LAN8742_PHYSCSR_100BTX_FD |
                                                  LAN8742_PHYSCSR_100BTX_HD))
                             ? 1
                             : 0;

   // Determine duplex
   const int full_duplex = (phy_status & (uint32_t)(LAN8742_PHYSCSR_10BT_FD |
                                                    LAN8742_PHYSCSR_100BTX_FD))
                               ? 1
                               : 0;

   // Print full status to user
   my_printf("Ethernet link is up\r\n");
   my_printf("  Speed: %s Mbps\r\n", speed_100 ? "100" : "10");
   my_printf("  Duplex: %s\r\n", full_duplex ? "full" : "half");

   my_printf("  BCR = 0x%04" PRIX32 "\r\n", bcr);
   my_printf("  BSR = 0x%04" PRIX32 ", PHYSCSR = 0x%04" PRIX32 ", ", v,
             phy_status);
   my_printf("ISFR = 0x%04" PRIX32 ", ", isfr);
   my_printf("SMR = 0x%04" PRIX32 "\r\n", smr);
   my_printf("  SECR = 0x%04" PRIX32 ", ", secr);
   my_printf("SCSIR = 0x%04" PRIX32 ", ", scsir);
   my_printf("SYSCFG_PMCSETR = 0x%04" PRIX32 "\r\n", SYSCFG->PMCSETR);
}

static uint16_t build_test_frame(uint8_t *buf)
{
   uint32_t i = 0;

   // Destination MAC: broadcast
   const uint8_t dst[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
   memcpy(&buf[i], dst, sizeof(dst));
   i += sizeof(dst);

   // Source MAC: our MAC
   const uint8_t src[6] = {ETH_MAC_ADDR0, ETH_MAC_ADDR1, ETH_MAC_ADDR2,
                           ETH_MAC_ADDR3, ETH_MAC_ADDR4, ETH_MAC_ADDR5};
   memcpy(&buf[i], src, sizeof(src));
   i += sizeof(src);

   // Ethertype
   const uint16_t ethertype = 0x88B5;
   buf[i++]                 = (uint8_t)(ethertype >> 8U);
   buf[i++]                 = (uint8_t)(ethertype & 0xFFU);

   // Payload
   const char msg[] = "STM32MP135 RAW ETH TEST";
   memcpy(&buf[i], msg, sizeof(msg) - 1);
   i += sizeof(msg) - 1;

   // Pad to minimum Ethernet frame length (60 bytes)
   while (i < 60) {
      buf[i++] = 0;
   }

   return (uint16_t)i;
}

/**
 * @brief Count frames arriving at the MAC over a sampling window.
 *
 * Reads the MMC counters, which see frames off the RMII interface before the
 * DMA engine, so no buffers are involved.  Feed the board broadcast traffic
 * while it samples: nonzero frames means RMII receive works, only crc/align
 * means arriving but sampled wrong, all zero means nothing reaches the MAC.
 */

/**
 * @brief "eth_clk_sel <set> <clear>": poke the SYSCFG RMII clock mux.
 *
 * PMCSETR is set-only and PMCCLRR clear-only, so both are needed to move a
 * bit either way.  Bit 16 ETH1_CLK_SEL, bit 17 ETH1_REF_CLK_SEL, bits 23:21
 * ETH1_SEL (0b100 = RMII here).
 */
void eth_clk_sel(int argc, uint32_t set, uint32_t clr, uint32_t arg3)
{
   (void)arg3;
   if (argc >= 2 && clr != 0U)
      SYSCFG->PMCCLRR = clr;
   if (argc >= 1 && set != 0U)
      SYSCFG->PMCSETR = set;

   const uint32_t v = SYSCFG->PMCSETR;
   my_printf("PMCSETR = 0x%08" PRIX32 "  ETH1_SEL=%lu REF_CLK_SEL=%lu "
             "CLK_SEL=%lu\r\n",
             v, (unsigned long)((v >> 21) & 7U),
             (unsigned long)((v >> 17) & 1U), (unsigned long)((v >> 16) & 1U));
}

/**
 * @brief Renegotiate at 10 Mbps, to give RMII sampling more margin.
 *
 * RMII keeps the 50 MHz reference at both speeds, repeating each di-bit ten
 * times at 10 Mbps, so a marginal sampling failure should clear up here.
 * PHY and MAC must agree, hence the MACCR write as well as the BCR write.
 */
void eth_speed10(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;
   uint32_t v = 0;

   /* Restrict the advertisement to 10BASE-T and renegotiate, rather than
    * forcing BCR with autoneg off, which makes the switch drop the link
    * instead of parallel-detecting, which invalidates any measurement.
    * ANAR: selector 00001 (802.3) + 10BT (bit5) + 10BT-FD (bit6) = 0x0061. */
   if (HAL_ETH_WritePHYRegister(&eth_handle, LAN8742_ADDR, 4U, 0x0061U) !=
       HAL_OK) {
      my_printf("eth_speed10: ANAR write failed\r\n");
      return;
   }
   if (HAL_ETH_WritePHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BCR,
                                0x1200U) != HAL_OK) { /* aneg enable+restart */
      my_printf("eth_speed10: BCR write failed\r\n");
      return;
   }

   /* wait for autoneg complete (BSR bit 5) and link up (bit 2) */
   uint32_t t0 = HAL_GetTick();
   int ok      = 0;
   while ((HAL_GetTick() - t0) < 6000U) {
      if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, LAN8742_BSR, &v) ==
              HAL_OK &&
          ((v & 0x0024U) == 0x0024U)) {
         ok = 1;
         break;
      }
   }
   my_printf("BSR = 0x%04" PRIX32 " (%s)\r\n", v,
             ok ? "link up, aneg complete" : "NOT settled");

   /* PHYSCSR (reg 31) bits [4:2]: 001=10HD 101=10FD 010=100HD 110=100FD */
   HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, 31U, &v);
   const uint32_t sp = (v >> 2) & 7U;
   const int is10    = (sp == 1U) || (sp == 5U);
   my_printf("PHYSCSR = 0x%04" PRIX32 " -> %s %s\r\n", v,
             is10 ? "10 Mbps" : "100 Mbps",
             (sp == 5U || sp == 6U) ? "full" : "half");

   /* MAC must agree: FES (bit 14) 0 = 10 Mbps, 1 = 100 Mbps. */
   uint32_t maccr = ETH_REG(0x0000U);
   if (is10)
      maccr &= ~(1U << 14);
   else
      maccr |= (1U << 14);
   maccr |= (1U << 13); /* PS: MII/RMII */
   ETH_REG(0x0000U) = maccr;
   my_printf("MACCR = 0x%08" PRIX32 " (FES=%lu)\r\n", ETH_REG(0x0000U),
             (unsigned long)((ETH_REG(0x0000U) >> 14) & 1U));
}

/**
 * @brief Sample RXD0/RXD1/CRS_DV as GPIO inputs.
 *
 * Bypasses the MAC: if the signals reach the pins at all they must toggle
 * while traffic is present, separating "nothing arriving" from "arriving but
 * not decoded".  Sampling is far below 50 MHz, which is enough to see that a
 * pin is not stuck.  Restores the alternate-function mux afterwards.
 */
void eth_rx_probe(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   uint32_t ms =
       ((argc >= 1) && (arg1 > 0U) && (arg1 <= 20000U)) ? arg1 : 3000U;
   GPIO_InitTypeDef g = {0};

   g.Mode  = GPIO_MODE_INPUT;
   g.Pull  = GPIO_NOPULL;
   g.Speed = GPIO_SPEED_FREQ_HIGH;
   g.Pin   = ETH_CRS_DV_PIN;
   HAL_GPIO_Init(ETH_CRS_DV_PORT, &g);
   g.Pin = ETH_RXD0_PIN;
   HAL_GPIO_Init(ETH_RXD0_PORT, &g);
   g.Pin = ETH_RXD1_PIN;
   HAL_GPIO_Init(ETH_RXD1_PORT, &g);

   uint32_t n0 = 0, n1 = 0, nc = 0; /* transitions */
   uint32_t h0 = 0, h1 = 0, hc = 0; /* samples seen high */
   uint32_t samples = 0;
   uint32_t s0 = 2, s1 = 2, sc = 2; /* 2 = "no previous sample" */

   const uint32_t t0 = HAL_GetTick();
   while ((HAL_GetTick() - t0) < ms) {
      samples++;
      uint32_t v0 =
          (HAL_GPIO_ReadPin(ETH_RXD0_PORT, ETH_RXD0_PIN) == GPIO_PIN_SET);
      uint32_t v1 =
          (HAL_GPIO_ReadPin(ETH_RXD1_PORT, ETH_RXD1_PIN) == GPIO_PIN_SET);
      uint32_t vc =
          (HAL_GPIO_ReadPin(ETH_CRS_DV_PORT, ETH_CRS_DV_PIN) == GPIO_PIN_SET);
      if (s0 != 2U && v0 != s0)
         n0++;
      if (s1 != 2U && v1 != s1)
         n1++;
      if (sc != 2U && vc != sc)
         nc++;
      s0 = v0;
      s1 = v1;
      sc = vc;
      h0 += v0;
      h1 += v1;
      hc += vc;
   }

   /* Duty cycle in tenths of a percent, computed without floating point.
    * A pin carrying real RMII traffic sits low most of the time but moves;
    * a stuck pin reads ~0.0% or ~100.0% with almost no transitions. */
   const uint32_t d0 = (samples ? (h0 / (samples / 1000U + 1U)) : 0U);
   const uint32_t d1 = (samples ? (h1 / (samples / 1000U + 1U)) : 0U);
   const uint32_t dc = (samples ? (hc / (samples / 1000U + 1U)) : 0U);

   my_printf("probed %lu ms, %lu samples:\r\n", (unsigned long)ms,
             (unsigned long)samples);
   my_printf("  RXD0   (PC4): transitions=%-8lu high=%lu.%lu%%\r\n",
             (unsigned long)n0, (unsigned long)(d0 / 10U),
             (unsigned long)(d0 % 10U));
   my_printf("  RXD1   (PC5): transitions=%-8lu high=%lu.%lu%%\r\n",
             (unsigned long)n1, (unsigned long)(d1 / 10U),
             (unsigned long)(d1 % 10U));
   my_printf("  CRS_DV (PA7): transitions=%-8lu high=%lu.%lu%%\r\n",
             (unsigned long)nc, (unsigned long)(dc / 10U),
             (unsigned long)(dc % 10U));

   /* restore AF11 so the MAC owns the pins again */
   g.Mode      = GPIO_MODE_AF_PP;
   g.Alternate = ETH_CRS_DV_AF;
   g.Pin       = ETH_CRS_DV_PIN;
   HAL_GPIO_Init(ETH_CRS_DV_PORT, &g);
   g.Pin       = ETH_RXD0_PIN;
   g.Alternate = ETH_RXD0_AF;
   HAL_GPIO_Init(ETH_RXD0_PORT, &g);
   g.Pin       = ETH_RXD1_PIN;
   g.Alternate = ETH_RXD1_AF;
   HAL_GPIO_Init(ETH_RXD1_PORT, &g);
   my_printf("pins restored to AF\r\n");
}

void eth_rx_test(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)arg2;
   (void)arg3;
   uint32_t secs = ((argc >= 1) && (arg1 > 0U) && (arg1 <= 60U)) ? arg1 : 5U;

   const uint32_t maccr = ETH_REG(0x0000U);
   my_printf("MACCR = 0x%08" PRIX32 "  (RE=%lu TE=%lu)\r\n", maccr,
             (unsigned long)(maccr & 1U), (unsigned long)((maccr >> 1U) & 1U));

   MMC_REG(0x00U) |= 0x1U; /* MMC_CNTRL: counter reset (self-clearing) */
   my_printf("counters cleared, listening for %lu s ...\r\n",
             (unsigned long)secs);
   HAL_Delay(secs * 1000U);

   my_printf("  rx frames (good+bad) : %lu\r\n", (unsigned long)MMC_REG(0x80U));
   my_printf("  rx octets (good+bad) : %lu\r\n", (unsigned long)MMC_REG(0x84U));
   my_printf("  rx octets (good)     : %lu\r\n", (unsigned long)MMC_REG(0x88U));
   my_printf("  rx broadcast (good)  : %lu\r\n", (unsigned long)MMC_REG(0x8CU));
   my_printf("  rx CRC errors        : %lu\r\n", (unsigned long)MMC_REG(0x94U));
   my_printf("  rx alignment errors  : %lu\r\n", (unsigned long)MMC_REG(0x98U));
}

void eth_send_test_frame(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   // Build frame in TX buffer
   const uint16_t len = build_test_frame(tx_buf);

   // Set up buffer descriptor
   tx_buf_desc.buffer = tx_buf;
   tx_buf_desc.len    = len;
   tx_buf_desc.next   = NULL;
   tx_conf.TxBuffer   = &tx_buf_desc;
   tx_conf.Length     = len;

   // Transmit
   if (HAL_ETH_Transmit(&eth_handle, &tx_conf, ETH_TIMEOUT_MS) != HAL_OK) {
      my_printf("HAL_ETH_Transmit failed\r\n");
      return;
   }

   my_printf("Test Ethernet frame sent\r\n");
}

/**
 * @brief "eth_mdio <reg> [val]": read, or write then read back, a PHY register.
 *
 * With one argument this reads, with two it writes and reads back.  Needed to
 * drive the PHY into loopback, the only way to exercise the RMII receive pins
 * without depending on the link partner.
 */
void eth_mdio(int argc, uint32_t reg, uint32_t val, uint32_t arg3)
{
   uint32_t v = 0;

   (void)arg3;

   if (argc < 1) {
      my_printf("usage: eth_mdio <reg> [val]\r\n");
      return;
   }

   if (argc >= 2) {
      if (HAL_ETH_WritePHYRegister(&eth_handle, LAN8742_ADDR, (uint32_t)reg,
                                   (uint32_t)val) != HAL_OK) {
         my_printf("eth_mdio: write of reg %u failed\r\n", (unsigned)reg);
         return;
      }
   }

   if (HAL_ETH_ReadPHYRegister(&eth_handle, LAN8742_ADDR, (uint32_t)reg, &v) !=
       HAL_OK) {
      my_printf("eth_mdio: read of reg %u failed\r\n", (unsigned)reg);
      return;
   }

   my_printf("eth_mdio: reg %u (0x%02X) = 0x%04X\r\n", (unsigned)reg,
             (unsigned)reg, (unsigned)v);
}

#else // ETHERNET

void eth_init(void)
{
}

#endif // ETHERNET

// end file eth.c
