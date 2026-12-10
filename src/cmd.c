// SPDX-License-Identifier: MIT

/**
 * @file cmd.c
 * @brief Command line interface
 * @author Jakob Kastelic
 * @copyright 2025-2026 Stanford Research Systems, Inc.
 */

#include "cmd.h"
#include "board.h"
#include "boot.h"
#include "console.h"
#include "ddr.h"
#include "defaults.h"
#if BRINGUP_CMDS
#include "clock.h"
#endif
#if CTP_ENABLED
#include "ctp.h"
#endif
#if DIAG_TESTS
#include "diag.h"
#endif
#if ETHERNET
#include "eth.h"
#endif
#if NAND_FLASH
#include "fmc.h"
#endif
#include "printf.h"
#include "setup.h"
#include "splash.h"
#include "stm32mp135fxx_ca7.h"
#include "stm32mp13xx_hal.h"
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if !NAND_FLASH
#include "sd.h"
#endif

#if LCD_DISPLAY && BRINGUP_CMDS
#include "lcd.h"
#endif

#if LMK5B12204_ENABLED
#include "lmk.h"
#endif

#define CMD_MAX_LEN  32
#define HISTORY_SIZE 8

struct cmd_defaults {
   const char *label;   /* logical item name, e.g. "linux", "dtb" */
   uint32_t len_blocks; /* length in SD-card blocks */
   uint32_t sd_block;   /* starting SD-card block */
   uint32_t dest_addr;  /* destination memory address */
};

struct cmd {
   const char *name;
   const char *syntax;
   const char *summary;
   const struct cmd_defaults *defaults;
   size_t num_defaults;
   void (*handler)(int argc, uint32_t, uint32_t, uint32_t);
};

static void cmd_help(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);
static void cmd_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3);

#if MEM_ACCESS
/**
 * @brief "peek <addr>": read one 32-bit word from anywhere in the memory map.
 */
static void cmd_peek(int argc, uint32_t addr, uint32_t a2, uint32_t a3)
{
   (void)a2;
   (void)a3;
   if (argc < 1) {
      my_printf("usage: peek <addr>\r\n");
      return;
   }
   addr &= ~3U;
   my_printf("[0x%08X] = 0x%08X\r\n", (unsigned)addr,
             (unsigned)(*(volatile uint32_t *)addr));
}

/**
 * @brief "poke <addr> <val>": write one 32-bit word, then read it back.
 *
 * Deliberately unguarded: this is a bring-up bootloader and the point is to
 * reach peripheral registers that no dedicated command covers.
 */
static void cmd_poke(int argc, uint32_t addr, uint32_t val, uint32_t a3)
{
   (void)a3;
   if (argc < 2) {
      my_printf("usage: poke <addr> <val>\r\n");
      return;
   }
   addr &= ~3U;
   *(volatile uint32_t *)addr = val;
   my_printf("[0x%08X] <- 0x%08X, reads 0x%08X\r\n", (unsigned)addr,
             (unsigned)val, (unsigned)(*(volatile uint32_t *)addr));
}
#endif

static const struct cmd cmd_list[] = {
    {
     .name         = "help",
     .syntax       = "",
     .summary      = "Display this help message",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = cmd_help,
     },

    {
     .name         = "reset",
     .syntax       = "",
     .summary      = "Reset the system",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = cmd_reset,
     },

#if MEM_ACCESS
    {
     .name    = "print_ddr",
     .syntax  = "[length_blocks [start_addr]]",
     .summary = "Print words from DDR memory",
     .defaults =
            (const struct cmd_defaults[]){
                {"ddr", DEF_PRINT_LEN, 0, DEF_LINUX_ADDR},
            },                                          .num_defaults = 1,
     .handler      = ddr_print_cmd,
     },
#endif

#if !NAND_FLASH
    {
     .name    = "load_sd",
     .syntax  = "[length_blocks [sd_block [dest_addr]]]",
     .summary = "Load blocks from SD card into DDR memory",
     .defaults =
            (const struct cmd_defaults[]){
                {"image", DEF_LINUX_LEN, DEF_LINUX_BLK, DEF_LINUX_ADDR},
            },       .num_defaults = 1,
     .handler      = load_sd_cmd,
     },
#endif

    {
     .name    = "jump",
     .syntax  = "[target_addr]",
     .summary = "Jump to a DDR memory address",
     .defaults =
            (const struct cmd_defaults[]){
                {"target", 0, 0, DEF_LINUX_ADDR},
            },                             .num_defaults = 1,
     .handler      = boot_jump,
     },

#if DIAG_TESTS
    {
     .name         = "diag",
     .syntax       = "",
     .summary      = "Run all diagnostic tests",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = diag_all,
     },
#endif

#if !NAND_FLASH && BRINGUP_CMDS
    {
     .name    = "two",
     .syntax  = "",
     .summary = "Load DTB and kernel from SD card",
     .defaults =
            (const struct cmd_defaults[]){
                {"linux", DEF_LINUX_LEN, DEF_LINUX_BLK, DEF_LINUX_ADDR},
                {"dtb", DEF_DTB_LEN, DEF_DTB_BLK, DEF_DTB_ADDR},
            },                                          .num_defaults = 2,
     .handler      = sd_load_mbr,
     },
#endif

#if DIAG_TESTS
    {
     .name         = "align_test",
     .syntax       = "",
     .summary      = "Run DDR aligned read/write tests",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = ddr_align_test,
     },
#endif

#if LCD_DISPLAY && BRINGUP_CMDS
    {
     .name         = "backlight",
     .syntax       = "",
     .summary      = "Set LCD backlight (0 to 100)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lcd_backlight,
     },

    {
     .name         = "color",
     .syntax       = "",
     .summary      = "Set LCD color (r, g, b)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lcd_color,
     },
#endif

#if LMK5B12204_ENABLED
    {
     .name     = "lmk_init",
     .syntax   = "[hard_reset]",
     .summary  = "Init LMK5B12204 SPI link, print ID (arg 1 = PDN reset)",
     .defaults = NULL,
     .num_defaults = 0,
     .handler      = lmk_cmd_init,
     },

    {
     .name         = "lmk_reset",
     .syntax       = "",
     .summary      = "LMK hard reset via PDN (reloads EEPROM defaults)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lmk_hard_reset,
     },

    {
     .name         = "lmk_soft_reset",
     .syntax       = "",
     .summary      = "LMK soft reset (RESET_SW); registers preserved",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lmk_soft_reset,
     },

    {
     .name         = "lmk_read_reg",
     .syntax       = "<addr>",
     .summary      = "Read one LMK register",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lmk_read_reg,
     },

    {
     .name         = "lmk_write_reg",
     .syntax       = "<addr> <val>",
     .summary      = "Write one LMK register, then read it back",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lmk_write_reg,
     },
#endif

#if MEM_ACCESS
    {
     .name         = "peek",
     .syntax       = "<addr>",
     .summary      = "Read a 32-bit word from any address",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = cmd_peek,
     },

    {
     .name         = "poke",
     .syntax       = "<addr> <val>",
     .summary      = "Write a 32-bit word to any address",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = cmd_poke,
     },
#endif

#if ETHERNET
    {
     .name         = "eth_status",
     .syntax       = "",
     .summary      = "Check Ethernet status",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_status,
     },

    {
     .name         = "eth_clk_sel",
     .syntax       = "<set> <clr>",
     .summary      = "Poke SYSCFG RMII clock mux bits",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_clk_sel,
     },

    {
     .name         = "eth_speed10",
     .syntax       = "",
     .summary      = "Force PHY+MAC to 10 Mbps (RMII timing margin test)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_speed10,
     },

    {
     .name         = "eth_mdio",
     .syntax       = "<reg> [val]",
     .summary      = "Read (or write then read back) a PHY register",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_mdio,
     },

    {
     .name         = "eth_rx_probe",
     .syntax       = "[ms]",
     .summary      = "Sample RXD0/RXD1/CRS_DV as GPIO inputs",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_rx_probe,
     },

    {
     .name         = "eth_rx_test",
     .syntax       = "[seconds]",
     .summary      = "Count frames arriving at the MAC (no buffers used)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_rx_test,
     },

    {
     .name         = "send_frame",
     .syntax       = "",
     .summary      = "Send an Ethernet frame",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = eth_send_test_frame,
     },
#endif

#if !NAND_FLASH
    {
     .name         = "mbr_load",
     .syntax       = "",
     .summary      = "Print the SD card's MBR partition table",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = sd_print_mbr,
     },
#endif

#if BRINGUP_CMDS
    {
     .name     = "hse_switch",
     .syntax   = "",
     .summary  = "Re-base system clocks onto HSE (non-fatal if it fails)",
     .defaults = NULL,
     .num_defaults = 0,
     .handler      = hse_switch,
     },

    {
     .name         = "lse_init",
     .syntax       = "",
     .summary      = "Setup LSE clock (32.768 kHz)",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = lse_init,
     },
#endif

#if NAND_FLASH
    {
     .name     = "fmc_erase",
     .syntax   = "[n_blocks]",
     .summary  = "Erase NAND from block 0 (default: all below calibration)",
     .defaults = NULL,
     .num_defaults = 0,
     .handler      = fmc_erase_all,
     },

    {
     .name         = "fmc_erase_range",
     .syntax       = "first end",
     .summary      = "Erase NAND blocks first..end-1, calibration included",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_erase_range,
     },

    {
     .name         = "fmc_scan",
     .syntax       = "",
     .summary      = "Scan NAND OOB and refresh bad block table",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_scan,
     },

    {
     .name     = "fmc_flush",
     .syntax   = "[n_blocks]",
     .summary  = "Write DDR buffer to NAND (erase before write; USB blocked "
                    "during operation)",                                                                      .defaults = NULL,
     .num_defaults = 0,
     .handler      = fmc_flush,
     },

    {
     .name         = "fmc_load",
     .syntax       = "[n_blocks]",
     .summary      = "Read NAND into DDR buffer",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_load,
     },

    {
     .name         = "relocate_initrd",
     .syntax       = "",
     .summary      = "Copy 32 MiB from USB DDR buffer to DEF_INITRD_ADDR",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = ddr_relocate_initrd,
     },

    {
     .name         = "fmc_bload",
     .syntax       = "",
     .summary      = "Load kernel (and DTB if present) from NAND into DDR",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_bload,
     },

#if NAND_TESTS
    {
     .name         = "fmc_test_boot",
     .syntax       = "",
     .summary      = "Check NAND boot image",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_test_boot,
     },

    {
     .name         = "fmc_test_write",
     .syntax       = "",
     .summary      = "Write PRBS below calibration (run fmc_erase first).",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_test_write,
     },

    {
     .name         = "fmc_test_read",
     .syntax       = "",
     .summary      = "Check PRBS below calibration.",
     .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_test_read,
     },

    {
     .name         = "fmc_inject_pgm_fail",
     .syntax       = "blk=N",
     .summary      = "Arm a one-shot program-fail injection at block N "
                        "(consumed by next fmc_test_write blk=N)",                                      .defaults     = NULL,
     .num_defaults = 0,
     .handler      = fmc_inject_pgm_fail,
     },

    {
     .name     = "fmc_corrupt_pt",
     .syntax   = "",
     .summary  = "Wipe primary PT block (4) with 0x55 to force PT mirror "
                    "fall-back on next fmc_bload",                                                                      .defaults = NULL,
     .num_defaults = 0,
     .handler      = fmc_corrupt_pt,
     },

    {
     .name     = "fmc_corrupt_dtb",
     .syntax   = "",
     .summary  = "Wipe primary DTB block (5) with 0x55 to force DTB mirror "
                    "fall-back on next fmc_bload",                                                      .defaults = NULL,
     .num_defaults = 0,
     .handler      = fmc_corrupt_dtb,
     },
#endif

#endif

    BOARD_COMMANDS
};

// cmd buffer
static char line_buf[CMD_MAX_LEN];
static size_t line_len = 0;

// command ring buffer
static char history[HISTORY_SIZE][CMD_MAX_LEN];
static int history_head  = 0;
static int history_count = 0;
static int history_index = -1;

static void cmd_prompt(void)
{
   line_len = 0;
   memset(line_buf, 0, CMD_MAX_LEN);
   my_printf("> ");
}

void cmd_init(void)
{
   /* Print chip UID + derived MSC iSerial so bench operators can
    * pin per-board USB descriptors without lsusb access. */
   uint32_t w0 = HAL_GetUIDw0();
   uint32_t w1 = HAL_GetUIDw1();
   uint32_t w2 = HAL_GetUIDw2();
   my_printf("\r\nUID %08lX %08lX %08lX MSC-iSerial %08lX%04lX"
             " reset %s (0x%08lX)\r\n",
             (unsigned long)w0, (unsigned long)w1, (unsigned long)w2,
             (unsigned long)w0, (unsigned long)(w1 & 0xFFFFU), reset_cause(),
             (unsigned long)reset_flags);
   cmd_prompt();
}

static void line_erase(void)
{
   my_printf("\x1B[2K\x1B[0G");
   cmd_prompt();
}

void cmd_autoboot(void)
{
#if (AUTOBOOT_SECONDS >= 0)
   if (uart4_rx_held_low(20U)) {
      static const char stopped[] = "Boot stopped: console RX held low";
      my_printf("\r\n%s\r\n", stopped);
      splash_status(stopped);
      cmd_prompt();
      return;
   }
#if (AUTOBOOT_SECONDS > 0)
   static char waiting[64] =
       "Press any key or touch the panel to stop autoload ";
   unsigned waiting_len = 0U;

   while (waiting[waiting_len] != '\0')
      waiting_len++;

   my_printf("%s", waiting);
   splash_status(waiting);

   const uint32_t total   = (uint32_t)AUTOBOOT_SECONDS * 1000U;
   const uint32_t started = HAL_GetTick();
   uint32_t dots          = 0U;

   while ((HAL_GetTick() - started) < total) {
      const uint32_t due = ((HAL_GetTick() - started) * 10U) / total;

      if ((due > dots) && (waiting_len < (sizeof(waiting) - 1U))) {
         dots = due;
         my_printf(".");
         waiting[waiting_len++] = '.';
         waiting[waiting_len]   = '\0';
         splash_status(waiting);
      }

      cmd_poll();

      int stop = console_key_pressed();
#if CTP_ENABLED
      stop = stop || ctp_touched();
#endif
      if (stop) {
         my_printf("\n");
         line_erase();
         splash_status("Autoboot stopped");
         return;
      }
   }

   my_printf("\n");
#endif
   splash_status("Loading kernel");
#if NAND_FLASH
   fmc_bload(0, 0, 0, 0);
#else
   sd_load_mbr(0, 0, 0, 0);
#endif
   splash_status("Starting kernel");
   boot_jump(1, DEF_LINUX_ADDR, 0, 0);
#endif // AUTOBOOT_SECONDS >= 0
}

static void line_load(const char *src)
{
   line_erase();
   strncpy(line_buf, src, CMD_MAX_LEN);
   line_buf[CMD_MAX_LEN - 1] = '\0';
   line_len                  = strlen(line_buf);
   my_printf("%s", line_buf);
}

static void history_add(const char *line)
{
   line_buf[line_len] = '\0';

   if (line[0] == '\0') {
      return;
   }

   strncpy(history[history_head], line, CMD_MAX_LEN);
   history[history_head][CMD_MAX_LEN - 1] = '\0';

   history_head = (history_head + 1) % HISTORY_SIZE;

   if (history_count < HISTORY_SIZE) {
      history_count++;
   }

   history_index = -1;
}

static void history_prev(void)
{
   if (history_count == 0) {
      return;
   }

   if (history_index < 0) {
      history_index = (history_head - 1 + HISTORY_SIZE) % HISTORY_SIZE;
   } else {
      int oldest = (history_head - history_count + HISTORY_SIZE) % HISTORY_SIZE;
      if (history_index != oldest) {
         history_index = (history_index - 1 + HISTORY_SIZE) % HISTORY_SIZE;
      }
   }

   line_load(history[history_index]);
}

static void history_next(void)
{
   if (history_index < 0) {
      return;
   }

   history_index = (history_index + 1) % HISTORY_SIZE;

   if (history_index == history_head) {
      history_index = -1;
      line_load("");
   } else {
      line_load(history[history_index]);
   }
}

static inline int my_isspace(int c)
{
   return c == ' ' || c == '\f' || c == '\n' || c == '\r' || c == '\t' ||
          c == '\v';
}

/* An unsigned integer as strtoul reads one with base 0 (0x hex, a leading 0
 * octal, else decimal), saturating at UINT32_MAX; *end is where it stopped,
 * s itself if there were no digits.  The C library's own reports overflow
 * through errno, which musl reaches through the thread pointer, and there is
 * none here. */
static uint32_t parse_uint(char *s, char **end)
{
   char *p       = s;
   uint32_t base = 10U;

   if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
      base = 16U;
      p += 2;
   } else if (p[0] == '0') {
      base = 8U;
   }

   const char *const first = p;
   uint32_t v              = 0U;
   int over                = 0;

   for (;; p++) {
      uint32_t d = 0U;
      if (*p >= '0' && *p <= '9')
         d = (uint32_t)(*p - '0');
      else if (*p >= 'a' && *p <= 'f')
         d = (uint32_t)(*p - 'a') + 10U;
      else if (*p >= 'A' && *p <= 'F')
         d = (uint32_t)(*p - 'A') + 10U;
      else
         break;
      if (d >= base)
         break;
      if (v > (UINT32_MAX - d) / base)
         over = 1;
      else
         v = (v * base) + d;
   }

   /* "0x" with no hex digit after it is the number 0 and then an 'x'. */
   if (p == first)
      p = (base == 16U) ? (s + 1) : s;
   *end = p;
   return over ? UINT32_MAX : v;
}

static int parse_args_uint32(uint32_t *arg1, uint32_t *arg2, uint32_t *arg3)
{
   uint32_t *args[3] = {arg1, arg2, arg3};
   char *p           = line_buf;
   char *end         = NULL;
   int count         = 0;

   // skip command
   while (*p && !my_isspace((unsigned char)*p))
      p++;
   while (*p && my_isspace((unsigned char)*p))
      p++;

   for (int i = 0; i < 3; i++) {
      if (!*p)
         break;

      /* Accept a "name=" prefix and parse only the integer that follows,
       * so callers can write e.g. "fmc_test_write blk=1500".  The prefix
       * must be a non-empty run of [A-Za-z_] followed by '='; otherwise
       * we treat the token as a bare integer and let parse_uint handle it
       * (preserving compatibility with existing numeric-only callers). */
      char *q = p;
      while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') || *q == '_')
         q++;
      if (q != p && *q == '=')
         p = q + 1;

      *args[i] = parse_uint(p, &end);
      if (end == p)
         break;

      count++;
      p = end;

      while (*p && my_isspace((unsigned char)*p))
         p++;
   }

   return count;
}

static void execute_command(void)
{
   if (line_len == 0) {
      cmd_prompt();
      return;
   }

   line_buf[line_len] = '\0';

   // find first space to separate command from arguments
   const char *space = strchr(line_buf, ' ');
   size_t cmd_len    = space ? (size_t)(space - line_buf) : line_len;

   size_t found            = 0;
   const struct cmd *match = NULL;

   for (size_t i = 0; i < sizeof(cmd_list) / sizeof(cmd_list[0]); i++) {
      if (strncmp(line_buf, cmd_list[i].name, cmd_len) == 0) {
         found++;
         match = &cmd_list[i];
      }
   }

   if (found == 0) {
      my_printf("Unknown command '%s'.\r\n", line_buf);
      cmd_help(0, 0, 0, 0);
      cmd_prompt();
      return;
   }

   if (found > 1) {
      my_printf("Ambiguous command '%.*s'.\r\n", (int)cmd_len, line_buf);
      cmd_prompt();
      return;
   }

   // parse up to 3 uint32_t args
   uint32_t arg1 = 0;
   uint32_t arg2 = 0;
   uint32_t arg3 = 0;
   int argc      = parse_args_uint32(&arg1, &arg2, &arg3);

   // call command function
   match->handler(argc, arg1, arg2, arg3);
   cmd_prompt();
}

static void cmd_tab_completion(void)
{
   size_t matches    = 0;
   const char *match = NULL;

   for (size_t i = 0; i < sizeof(cmd_list) / sizeof(cmd_list[0]); i++) {
      if (strncmp(line_buf, cmd_list[i].name, line_len) == 0) {
         matches++;
         match = cmd_list[i].name;
      }
   }

   if (matches == 1) {
      // unique match: complete the rest of the command
      size_t len = strlen(match);
      while (line_len < len) {
         char c               = match[line_len];
         line_buf[line_len++] = c;
         my_printf("%c", c);
      }
   } else if (matches > 1) {
      // multiple matches: list options
      my_printf("\r\n");
      for (size_t i = 0; i < sizeof(cmd_list) / sizeof(cmd_list[0]); i++) {
         if (strncmp(line_buf, cmd_list[i].name, line_len) == 0)
            my_printf("%s  ", cmd_list[i].name);
      }
      my_printf("\r\n> %s", line_buf); // reprint prompt + current input
   }
}

static int try_handle_escape(char byte)
{
   static int esc_state = 0;

   if (esc_state == 1) {
      if (byte == '[') {
         esc_state = 2;
         return 1;
      }
      esc_state = 0;
      return 1;
   }

   if (esc_state == 2) {
      if (byte == 'A') /* Up arrow */
         history_prev();
      else if (byte == 'B') /* Down arrow */
         history_next();
      esc_state = 0;
      return 1;
   }

   if (byte == 0x1B) { /* ESC */
      esc_state = 1;
      return 1;
   }

   return 0;
}

void cmd_poll(void)
{
   // process all pending chars from ring buffer
   while (!console_rx_empty()) {
      char byte = console_rx_get();

      if (try_handle_escape(byte))
         continue;

      if (byte == '\r' || byte == '\n') {
         my_printf("\r\n");
         history_add(line_buf);
         execute_command();
      }

      else if ((byte == '\b' || byte == 0x7F)) {
         if (line_len > 0) {
            line_len--;
            line_buf[line_len] = '\0';
            my_printf("\b \b");
         }
      }

      else if (byte >= 0x20 && byte <= 0x7E) {
         if (line_len < CMD_MAX_LEN - 1) {
            line_buf[line_len++] = byte;
            my_printf("%c", byte);
         }
      }

      else if (byte == '\t') {
         cmd_tab_completion();
      }

      else if (byte == 0x0C) { // Ctrl-L
         my_printf("%c", byte);
         cmd_prompt();
      }

      else if (byte < 0x20 || byte > 0x7E) {
         my_printf("^%c",
                   (uint8_t)byte ^ 0x40U); // Ctrl codes displayed as ^A..^Z
      }

      else {
         // all other characters ignored
      }
   }

   // Ctrl-C at the prompt: clear the flag and re-prompt
   if (console_interrupted()) {
      cmd_prompt();
   }
}

static void cmd_help(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   /* Print chip-unique identifiers first so a script can run
    * `help` and verify the freshly DFU-loaded bootloader is the one
    * speaking on this UART (and not a stale prior image). */
   uint32_t w0 = HAL_GetUIDw0();
   uint32_t w1 = HAL_GetUIDw1();
   uint32_t w2 = HAL_GetUIDw2();
   my_printf("UID %08lX %08lX %08lX\r\n", (unsigned long)w0, (unsigned long)w1,
             (unsigned long)w2);
   my_printf("MSC-iSerial %08lX%04lX\r\n", (unsigned long)w0,
             (unsigned long)(w1 & 0xFFFFU));
   my_printf("Board %s\r\n", BOARD_NAME);
   my_printf("\r\n");

   my_printf("Available commands:\r\n\r\n");

   for (size_t i = 0; i < sizeof(cmd_list) / sizeof(cmd_list[0]); i++) {
      const struct cmd *c = &cmd_list[i];

      my_printf("  %s %s\r\n", c->name, c->syntax);
      my_printf("    %s\r\n", c->summary);

      /* Defaults, if any */
      if (c->num_defaults > 0 && c->defaults != NULL) {
         my_printf("    defaults:\r\n");
         for (size_t j = 0; j < c->num_defaults; j++) {
            const struct cmd_defaults *d = &c->defaults[j];
            my_printf("      %s:", d->label);

            /* Only print nonzero fields */
            if (d->len_blocks != 0)
               my_printf(" len_blocks=%" PRIu32, d->len_blocks);
            if (d->sd_block != 0)
               my_printf(" sd_block=%" PRIu32, d->sd_block);
            if (d->dest_addr != 0)
               my_printf(" dest_addr=0x%08" PRIX32, d->dest_addr);

            my_printf("\r\n");
         }
      }

      my_printf("\r\n");
   }
}

static void cmd_reset(int argc, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
   (void)argc;
   (void)arg1;
   (void)arg2;
   (void)arg3;

   my_printf("System reset requested...\r\n");

   /* Ensure previous writes complete */
   __asm__ volatile("dsb sy"); // data synchronization barrier

   /* Trigger a reset: set SYSRESETREQ via RCC MP_GRSTCSETR */
   RCC->MP_GRSTCSETR = RCC_MP_GRSTCSETR_MPSYSRST; // reset entire system

   /* Wait indefinitely for reset to occur */
   while (1) {
      __asm__ volatile("wfe"); // wait for event (low-power idle)
   }
}

// end file cmd.c
