// SPDX-License-Identifier: MIT

/**
 * @file boot.c
 * @brief Bootloading procedures
 * @author Jakob Kastelic
 * @copyright 2025 Stanford Research Systems, Inc.
 */

#include "boot.h"
#include "board.h"
#include "defaults.h"
#include "dtb.h"
#if NAND_FLASH
#include "fmc.h"
#else
#include "sd.h"
#endif
#include "printf.h"
#include "setup.h"
#include "stm32mp135fxx_ca7.h"
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>

extern void handoff_jump(void (*app_entry)(void));

static void gic_clear(void)
{
   const int num_reg = 5;
   for (uint32_t n = 0; n <= num_reg; n++) {
      // disable interrupts
      GICDistributor->ICENABLER[n] = 0xffffffff;

      // make interrupts non-pending
      GICDistributor->ICPENDR[n] = 0xffffffff;

      // all interrupts should be Group 1 (non-secure)
      GICDistributor->IGROUPR[n] = 0xffffffff;
   }
}

void boot_jump(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)(arg2);
   (void)(arg3);
   uint32_t addr = DEF_LINUX_ADDR;

   if ((argc == 1) && (arg1 >= DRAM_MEM_BASE))
      addr = arg1;

#if NAND_FLASH
   const int loaded = fmc_is_kernel_loaded();
#else
   const int loaded = sd_is_kernel_loaded();
#endif
   if (!loaded) {
      my_printf("jump: no kernel loaded\r\n");
      return;
   }

   char cause[40];
   const int n = snprintf_(cause, sizeof(cause), "reset_cause=%s,0x%08" PRIX32,
                           reset_cause(), reset_flags);
   if (n < 0 || (size_t)n >= sizeof(cause)) {
      my_printf(
          "jump: the reset cause does not fit the kernel command line\r\n");
      return;
   }
   dtb_append_bootarg(cause);

   my_printf("Jumping to address 0x%" PRIX32 "...\r\n", addr);

   // Disable IRQ and FIQ
   __asm volatile("cpsid if\n" ::: "memory");

   MMU_InvalidateTLB();
   MMU_Disable();
   L1C_CleanDCacheAll();
   L1C_InvalidateICacheAll();
   L1C_DisableCaches();

   gic_clear();

   void (*app_entry)(void) = (void (*)(void))(addr);
   handoff_jump(app_entry);
}
