// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file splash.c
 * @brief Boot logo and status line on the panel.
 * @author Jakob Kastelic
 * @copyright 2026 Jakob Kastelic
 */

#include "splash.h"

#include "board.h"

/* The blob lives in NAND, so a board that boots off SD has none. */
#if LCD_DISPLAY && NAND_FLASH

#include "defaults.h"
#include "fmc.h"
#include "nand_pt.h"
#include "printf.h"
#include "stm32mp135fxx_ca7.h"
#include <stddef.h>
#include <stdint.h>

/* Built by scripts/mksplash.py; the pixels are already in the panel's
 * format and at their final size, so drawing is a row copy.  The font is
 * the system's own status-bar face, kept as 8-bit coverage. */
struct splash_hdr {
   char magic[8];
   uint32_t version;
   uint32_t logo_w;
   uint32_t logo_h;
   uint32_t logo_off;
   uint32_t font_first;
   uint32_t font_count;
   uint32_t glyph_off;
   uint32_t alpha_off;
   uint32_t font_ascent;
   uint32_t font_height;
   uint32_t bg_rgb;
   uint32_t fg_rgb;
   uint32_t total_len;
   /* and a word mksplash.py leaves zero, unread */
};

struct splash_glyph {
   uint16_t w;
   uint16_t h;
   int16_t bx;
   int16_t by;
   uint16_t adv16; /* sixteenths of a pixel, so the spacing is the panel's */
   uint32_t off;   /* after the two bytes mksplash.py pads to it with */
};

/* The layouts mksplash.py writes: HDR_FMT and GLYPH_FMT. */
typedef char
    splash_hdr_layout[(offsetof(struct splash_hdr, total_len) == 56U) ? 1 : -1];
typedef char splash_glyph_layout[((offsetof(struct splash_glyph, off) == 12U) &&
                                  (sizeof(struct splash_glyph) == 16U))
                                     ? 1
                                     : -1];

#define SPLASH_VERSION 2U

#define SPLASH_BLOB_MAX                                                        \
   (NAND_SPLASH_BLOCKS * FMC_BLOCK_SIZE_PAGES * FMC_PAGE_SIZE_BYTES)

#if (SPLASH_BLOB_ADDR + SPLASH_BLOB_MAX) > DEF_LINUX_ADDR
#error "splash blob runs into the kernel load address"
#endif

/* The panel's status line: the annunciator bar is the bottom 29 rows and
 * its message sits 8 in from the top of it, 6 from the left.  Putting the
 * boot messages there leaves the rest of the screen to centre the logo in. */
#define STATUS_BAR_H 29U
#define TEXT_TOP     (LCD_HEIGHT - STATUS_BAR_H + 8U)
#define TEXT_X       6U
#define LOGO_AREA_H  (LCD_HEIGHT - STATUS_BAR_H)

static const struct splash_hdr *hdr;

static volatile uint16_t *fb(void)
{
   return (volatile uint16_t *)LCD_FB_ADDR;
}

static uint16_t rgb565(uint32_t rgb)
{
   return (uint16_t)((((rgb >> 16U) & 0xF8U) << 8U) |
                     (((rgb >> 8U) & 0xFCU) << 3U) | ((rgb & 0xFFU) >> 3U));
}

static void px(uint32_t x, uint32_t y, uint16_t v)
{
   if ((x >= LCD_WIDTH) || (y >= LCD_HEIGHT))
      return;

   fb()[(y * LCD_WIDTH) + x] = v;
}

static void fill(uint32_t y0, uint32_t y1, uint32_t rgb)
{
   const uint16_t v = rgb565(rgb);

   for (uint32_t y = y0; y < y1; y++)
      for (uint32_t x = 0; x < LCD_WIDTH; x++)
         px(x, y, v);
}

void splash_init(void)
{
   const struct splash_hdr *const h =
       (const struct splash_hdr *)SPLASH_BLOB_ADDR;

   if (fmc_read_pages(NAND_BLOCK_SPLASH, 0U, 1U, (uint8_t *)SPLASH_BLOB_ADDR) !=
       0) {
      my_printf("splash: NAND block %u unreadable\r\n", NAND_BLOCK_SPLASH);
      return;
   }

   for (unsigned i = 0U; i < 8U; i++)
      if (h->magic[i] != "BLSPLASH"[i]) {
         my_printf("splash: bad magic\r\n");
         return;
      }

   if (h->version != SPLASH_VERSION) {
      my_printf("splash: version %lu\r\n", (unsigned long)h->version);
      return;
   }

   const uint32_t pages =
       (h->total_len + (FMC_PAGE_SIZE_BYTES - 1U)) / FMC_PAGE_SIZE_BYTES;

   if (pages > 1U) {
      uint8_t *const rest = (uint8_t *)SPLASH_BLOB_ADDR + FMC_PAGE_SIZE_BYTES;

      if (fmc_read_pages(NAND_BLOCK_SPLASH, 1U, pages - 1U, rest) != 0) {
         my_printf("splash: short read\r\n");
         return;
      }
   }

   if ((h->font_ascent > h->font_height) ||
       (TEXT_TOP + h->font_height > LCD_HEIGHT)) {
      my_printf("splash: font of ascent %lu and line %lu does not fit the "
                "status bar\r\n",
                (unsigned long)h->font_ascent, (unsigned long)h->font_height);
      return;
   }

   if ((h->logo_w > LCD_WIDTH) || (h->logo_h > LOGO_AREA_H)) {
      my_printf("splash: logo %lux%lu does not fit the panel\r\n",
                (unsigned long)h->logo_w, (unsigned long)h->logo_h);
      return;
   }

   hdr = h;

   const uint8_t *const logo = (const uint8_t *)h + h->logo_off;
   const uint32_t x0         = (LCD_WIDTH - h->logo_w) / 2U;
   const uint32_t y0         = (LOGO_AREA_H - h->logo_h) / 2U;

   fill(0U, LCD_HEIGHT, h->bg_rgb);

   for (uint32_t y = 0U; y < h->logo_h; y++) {
      volatile uint16_t *const dst = &fb()[((y + y0) * LCD_WIDTH) + x0];
      const uint16_t *const src = (const uint16_t *)&logo[y * h->logo_w * 2U];

      for (uint32_t i = 0U; i < h->logo_w; i++)
         dst[i] = src[i];
   }

   L1C_CleanDCacheAll();
}

static const struct splash_glyph *glyph(const struct splash_hdr *h, char c)
{
   const uint32_t i = (uint32_t)(uint8_t)c - h->font_first;

   if (i >= h->font_count)
      return NULL;

   return &(
       (const struct splash_glyph *)((const uint8_t *)h + h->glyph_off))[i];
}

static uint16_t blend(uint32_t fg, uint32_t bg, uint32_t a)
{
   uint32_t out = 0U;

   for (unsigned sh = 0U; sh <= 16U; sh += 8U) {
      const uint32_t f = (fg >> sh) & 0xFFU;
      const uint32_t b = (bg >> sh) & 0xFFU;
      out |= (((f * a) + (b * (255U - a)) + 127U) / 255U) << sh;
   }

   return rgb565(out);
}

void splash_status(const char *s)
{
   if (hdr == NULL)
      return;

   uint32_t adv = 0U;

   for (unsigned i = 0U; s[i] != '\0'; i++) {
      const struct splash_glyph *const g = glyph(hdr, s[i]);

      if (g != NULL)
         adv += g->adv16;
   }

   fill(TEXT_TOP, TEXT_TOP + hdr->font_height, hdr->bg_rgb);

   if ((adv >> 4U) >= LCD_WIDTH)
      return;

   const uint8_t *const cov = (const uint8_t *)hdr + hdr->alpha_off;
   uint32_t pen             = TEXT_X << 4U;

   for (unsigned i = 0U; s[i] != '\0'; i++) {
      const struct splash_glyph *const g = glyph(hdr, s[i]);

      if (g == NULL)
         continue;

      for (uint32_t row = 0U; row < g->h; row++) {
         for (uint32_t col = 0U; col < g->w; col++) {
            const uint32_t a = cov[g->off + (row * g->w) + col];

            if (a != 0U)
               px((uint32_t)((int32_t)(pen >> 4U) + g->bx) + col,
                  (uint32_t)((int32_t)TEXT_TOP + g->by) + row,
                  blend(hdr->fg_rgb, hdr->bg_rgb, a));
         }
      }

      pen += g->adv16;
   }

   L1C_CleanDCacheAll();
}

#else // LCD_DISPLAY && NAND_FLASH

void splash_init(void)
{
}

void splash_status(const char *s)
{
   (void)s;
}

#endif // LCD_DISPLAY && NAND_FLASH

// end file splash.c
