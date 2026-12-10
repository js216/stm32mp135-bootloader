// SPDX-License-Identifier: MIT

/**
 * @file sha256.h
 * @brief SHA-256 (FIPS 180-4), shared by the bootloader and nandimage
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 *
 * Static, so that only a program that includes it carries it.  The round
 * constants and the initial hash value are those of FIPS 180-4 sections
 * 4.2.2 and 5.3.3.
 */

#ifndef SHA256_H
#define SHA256_H

#include <stdint.h>

static const uint32_t k[64] = {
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

static const uint32_t h0[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32U - (n))))

static void compress(uint32_t state[8], const uint8_t blk[64])
{
   uint32_t w[64];
   for (uint32_t i = 0; i < 16U; i++) {
      w[i] = ((uint32_t)blk[(i * 4U) + 0U] << 24U) |
             ((uint32_t)blk[(i * 4U) + 1U] << 16U) |
             ((uint32_t)blk[(i * 4U) + 2U] << 8U) |
             ((uint32_t)blk[(i * 4U) + 3U]);
   }
   for (uint32_t i = 16; i < 64U; i++) {
      const uint32_t s0 =
          ROR(w[i - 15], 7U) ^ ROR(w[i - 15], 18U) ^ (w[i - 15] >> 3U);
      const uint32_t s1 =
          ROR(w[i - 2], 17U) ^ ROR(w[i - 2], 19U) ^ (w[i - 2] >> 10U);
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
      const uint32_t sum1 = ROR(e, 6U) ^ ROR(e, 11U) ^ ROR(e, 25U);
      const uint32_t ch   = (e & f) ^ ((~e) & g);
      const uint32_t t1   = h + sum1 + ch + k[i] + w[i];
      const uint32_t sum0 = ROR(a, 2U) ^ ROR(a, 13U) ^ ROR(a, 22U);
      const uint32_t mj   = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2   = sum0 + mj;
      h                   = g;
      g                   = f;
      f                   = e;
      e                   = d + t1;
      d                   = c;
      c                   = b;
      b                   = a;
      a                   = t1 + t2;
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

static void sha256(const uint8_t *data, uint32_t len, uint8_t out[32])
{
   uint32_t state[8];
   uint8_t buf[64];
   uint32_t buf_len    = 0;
   uint64_t total_bits = (uint64_t)len * 8U;

   for (uint32_t i = 0; i < 8U; i++)
      state[i] = h0[i];

   uint32_t off = 0;
   while ((len - off) >= 64U) {
      compress(state, &data[off]);
      off += 64U;
   }
   while (off < len) {
      buf[buf_len++] = data[off++];
   }
   buf[buf_len++] = 0x80U;
   if (buf_len > 56U) {
      while (buf_len < 64U)
         buf[buf_len++] = 0x00U;
      compress(state, buf);
      buf_len = 0;
   }
   while (buf_len < 56U)
      buf[buf_len++] = 0x00U;
   for (uint32_t s = 0U; s < 8U; s++)
      buf[buf_len++] = (uint8_t)((total_bits >> ((7U - s) * 8U)) & 0xFFU);
   compress(state, buf);

   for (uint32_t i = 0; i < 8U; i++) {
      out[(i * 4U) + 0U] = (uint8_t)((state[i] >> 24U) & 0xFFU);
      out[(i * 4U) + 1U] = (uint8_t)((state[i] >> 16U) & 0xFFU);
      out[(i * 4U) + 2U] = (uint8_t)((state[i] >> 8U) & 0xFFU);
      out[(i * 4U) + 3U] = (uint8_t)(state[i] & 0xFFU);
   }
}

#endif // SHA256_H
