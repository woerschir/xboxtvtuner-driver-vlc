/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * chipid.h - Identificazione di MN88472 e TDA18250 (solo la parte "probe"
 * dei driver Linux mn88472.c e tda18250.c).
 */
#ifndef XBT_CHIPID_H
#define XBT_CHIPID_H

#include "xbt_hal.h"

/* Indirizzi I2C (xbox_one_attach() e mn88472_probe()) */
#define MN88472_I2C_BANK0   0x18  /* DVB-T */
#define MN88472_I2C_BANK1   0x1A  /* DVB-C */
#define MN88472_I2C_BANK2   0x1C  /* DVB-T2 / comune: solo accessi a registro singolo */
#define TDA18250_I2C_ADDR   0x60

#define MN88472_CHIP_ID     0x02

/* Legge l'ID (banco2 reg 0xFF). Ritorna XBT_OK se == 0x02, XBT_ENODEV altrimenti. */
int mn88472_identify(const xbt_hal *hal, uint8_t *chip_id);
/* Come mn88472_probe(): banco2 reg 0x05 = 0x3E (sleep, il chip parte attivo). */
int mn88472_enter_sleep(const xbt_hal *hal);

struct tda18250_id {
	uint8_t raw[3];
	int is_slave;       /* ID1 0x47 = slave, 0xC7 = master */
	char variant;       /* 'A' (0x20) o 'B' (0x21) */
};
/* Legge i registri 0x00..0x02 e li decodifica come tda18250_probe(). */
int tda18250_identify(const xbt_hal *hal, struct tda18250_id *id);

#endif
