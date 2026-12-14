/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Panasonic MN88472 (DVB-T/T2/C). DVB-C non ancora provato su hardware.
 *
 * Porting della logica di drivers/media/dvb-frontends/mn88472.c
 * (Antti Palosaari, GPL-2.0-or-later). Riferimento comportamentale: la
 * versione corretta del repository thor2002ro (mn88472 1.0.2), che aggiunge
 * rifiuto dei falsi lock, selezione PLP, filtro DVB-T 7 MHz e attesa di 10 ms
 * dopo il reset della FSM. Nomi dei registri da mn88472_priv.h di [THOR].
 *
 * Banchi I2C: 0x18 = banco 0 (DVB-T), 0x1A = banco 1 (DVB-C),
 *             0x1C = banco 2 (DVB-T2/comune, solo accessi a registro singolo).
 */
#ifndef XBT_MN88472_H
#define XBT_MN88472_H

#include "frontend.h"

#define MN88472_FW_NAME          "dvb-demod-mn88472-02.fw"
#define MN88472_XBOX_XTAL_HZ     20500000u
#define MN88472_XBOX_I2C_WR_MAX  22

struct mn88472 {
	const xbt_hal *hal;
	uint16_t i2c_wr_max;   /* byte per messaggio di scrittura, registro incluso */
	uint32_t clk;          /* Hz */
	int ts_serial;         /* 0 = parallelo */
	int ts_variable_clk;   /* 0 = clock fisso */
	int active;
};

/* Configurazione di xbox_one_attach(): xtal 20.5 MHz, TS parallelo, clock fisso. */
void mn88472_setup_xbox(struct mn88472 *d, const xbt_hal *hal);

/*
 * mn88472_init(): accensione, download firmware se il sequencer e' fermo
 * (0x18:0xF5 bit0), verifica di parita' (0x18:0xF8 bit4), configurazione TS.
 * 'fw' puo' essere NULL solo se il firmware e' gia' in esecuzione;
 * altrimenti ritorna XBT_EINVAL. *fw_loaded (se non NULL) = 1 se scaricato.
 */
int mn88472_init(struct mn88472 *d, const uint8_t *fw, size_t fw_len, int *fw_loaded);

/* Verifica sistema/banda come all'inizio di mn88472_set_frontend(). */
int mn88472_check_params(const struct xbt_tune *t);

/* Parte "registri" di mn88472_set_frontend(), dopo la sintonia del tuner. */
int mn88472_set_frontend(struct mn88472 *d, const struct xbt_tune *t, uint32_t if_hz);

int mn88472_read_status(struct mn88472 *d, enum xbt_delsys delsys, struct xbt_fe_status *st);

/* mn88472_sleep(): HIZ2, HIZ1, poi standby (0x3E: I2C e clock restano attivi). */
int mn88472_sleep(struct mn88472 *d);

#endif /* XBT_MN88472_H */
