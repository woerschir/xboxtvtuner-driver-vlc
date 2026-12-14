/* SPDX-License-Identifier: GPL-2.0-only */
/* SHA-256 (FIPS 180-4), implementazione originale minimale. */
#ifndef XBT_SHA256_H
#define XBT_SHA256_H
#include <stddef.h>
#include <stdint.h>
void xbt_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
/* Confronta con un hash in esadecimale minuscolo (64 caratteri). */
int xbt_sha256_matches(const uint8_t digest[32], const char *hex);
#endif
