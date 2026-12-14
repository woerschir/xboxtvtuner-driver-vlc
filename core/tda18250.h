/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * NXP TDA18250 (A/B) silicon tuner, percorsi DVB-T/T2 e DVB-C (Annex A).
 *
 * Porting della logica di drivers/media/tuners/tda18250.c
 * (Olli Salonen, GPL-2.0-or-later); identico in upstream e [THOR] salvo la
 * propagazione degli errori (qui sempre propagati, come [THOR]).
 * Il regmap Linux del tuner non ha cache: ogni lettura-modifica-scrittura
 * legge dall'hardware, come fa questo porting.
 */
#ifndef XBT_TDA18250_H
#define XBT_TDA18250_H

#include "frontend.h"

enum tda18250_xtal {
	TDA18250_XTAL_16MHZ = 0,
	TDA18250_XTAL_24MHZ,
	TDA18250_XTAL_25MHZ,
	TDA18250_XTAL_27MHZ,
	TDA18250_XTAL_30MHZ,
};

struct tda18250 {
	const xbt_hal *hal;
	uint8_t addr;
	enum tda18250_xtal xtal;
	uint16_t if_dvbt_6, if_dvbt_7, if_dvbt_8;   /* kHz */
	uint16_t if_dvbc_6, if_dvbc_8;              /* kHz */
	int loopthrough;
	int slave;
	int warm;
	uint16_t if_khz;   /* IF attualmente programmata (0 = da programmare) */
};

/* Configurazione di xbox_one_attach(): 0x60, 27 MHz, IF DVB-T 3950/4450/4950 kHz,
 * IF DVB-C 4950/4950 kHz, loop-through. */
void tda18250_setup_xbox(struct tda18250 *t, const xbt_hal *hal);

/* tda18250_probe(): verifica ID (C7/47, 4A, 20/21) e mette in standby. */
int tda18250_probe(struct tda18250 *t);
int tda18250_init(struct tda18250 *t);
int tda18250_set_params(struct tda18250 *t, enum xbt_delsys delsys,
			uint32_t freq_hz, uint32_t bw_hz);
uint32_t tda18250_get_if_hz(const struct tda18250 *t);
int tda18250_sleep(struct tda18250 *t);

#endif /* XBT_TDA18250_H */
