// SPDX-License-Identifier: MIT

/**
 * @file uart_boot.c
 * @brief Loads an .stm32 image through the STM32MP13 boot ROM's UART
 * protocol (AN5275) and starts it.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * The ROM takes the image into RAM in 256-byte packets, each acknowledged,
 * and starts it on Start with address 0xFFFFFFFF.  Nothing is written to
 * the NAND.  The line is 115200 baud, 8 data bits, even parity.
 */

#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define ACK     0x79
#define NACK    0x1F
#define PACKET  256U
#define WAIT_MS 1000

static int fd;

static void fail(const char *what)
{
   (void)fprintf(stderr, "\nuart_boot: %s\n", what);
   exit(1);
}

static void put(const uint8_t *b, size_t n)
{
   while (n) {
      ssize_t k = write(fd, b, n);

      if (k < 0)
         fail(strerror(errno));
      b += k;
      n -= (size_t)k;
   }
}

/* The ROM's answer to what was just sent, which must be an ACK. */
static void ack(const char *after)
{
   struct pollfd p = {fd, POLLIN, 0};
   uint8_t c;
   char s[80];

   if (poll(&p, 1, WAIT_MS) != 1 || read(fd, &c, 1) != 1) {
      (void)snprintf(s, sizeof s, "no answer after %s", after);
      fail(s);
   }
   if (c != ACK) {
      (void)snprintf(s, sizeof s, "%s after %s",
                     c == NACK ? "NACK" : "unexpected byte", after);
      fail(s);
   }
}

static void command(uint8_t c, const char *name)
{
   uint8_t b[2] = {c, (uint8_t)~c};

   put(b, 2);
   ack(name);
}

/* Four bytes, most significant first, and their XOR. */
static void word(uint32_t v, const char *name)
{
   uint8_t b[5] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8),
                   (uint8_t)v, 0};

   b[4] = b[0] ^ b[1] ^ b[2] ^ b[3];
   put(b, 5);
   ack(name);
}

static void line(const char *port)
{
   struct termios t;

   fd = open(port, O_RDWR | O_NOCTTY);
   if (fd < 0 || tcgetattr(fd, &t))
      fail(strerror(errno));
   cfmakeraw(&t);
   t.c_cflag |= PARENB | CLOCAL | CREAD;
   t.c_cflag &= ~(PARODD | CSTOPB | CRTSCTS);
   if (cfsetspeed(&t, B115200) || tcsetattr(fd, TCSANOW, &t) ||
       tcflush(fd, TCIOFLUSH))
      fail(strerror(errno));
}

int main(int argc, char **argv)
{
   FILE *f;
   uint8_t b[PACKET + 2];
   size_t n, i;
   uint32_t packet = 0;

   if (argc != 3) {
      (void)fprintf(stderr, "usage: uart_boot PORT IMAGE.stm32\n");
      return 2;
   }
   f = fopen(argv[2], "rb");
   if (!f)
      fail(strerror(errno));
   line(argv[1]);

   b[0] = 0x7F;
   put(b, 1);
   ack("the sync byte");

   /* Download: the packet number, then the length less one, the data
    * and the XOR of both. */
   while ((n = fread(b + 1, 1, PACKET, f)) > 0) {
      if (packet > 0xFFFFFF)
         fail("image too large");
      command(0x31, "Download");
      word(packet, "the packet number");
      b[0]     = (uint8_t)(n - 1);
      b[n + 1] = b[0];
      for (i = 1; i <= n; i++)
         b[n + 1] ^= b[i];
      put(b, n + 2);
      ack("the packet");
      packet++;
      (void)fputc('.', stdout);
      (void)fflush(stdout);
   }
   if (ferror(f))
      fail("cannot read the image");
   (void)fclose(f);

   command(0x21, "Start");
   word(0xFFFFFFFF, "the start address");
   printf("\nuart_boot: %u packets sent, image started\n", (unsigned)packet);
   return 0;
}
