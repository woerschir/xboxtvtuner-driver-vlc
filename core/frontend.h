/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Tipi comuni del front-end (demodulatore + tuner) e orchestrazione della
 * sintonia, nell'ordine usato da dvb-core:
 *   dvb_frontend_init():   ops.init (mn88472_init) poi tuner_ops.init (tda18250_init)
 *   set_frontend:          mn88472_set_frontend() -> tuner set_params -> get_if -> registri demod
 *   read_status:           mn88472_read_status()
 *
 * DVB-T, DVB-T2 e DVB-C (Annex A). DVB-C non e' ancora stato provato su hardware.
 */
#ifndef XBT_FRONTEND_H
#define XBT_FRONTEND_H

#include "xbt_hal.h"

enum xbt_delsys {
	XBT_SYS_DVBT  = 1,
	XBT_SYS_DVBT2 = 2,
	XBT_SYS_DVBC  = 3,   /* DVB-C Annex A (SYS_DVBC_ANNEX_A) */
};

/* Come NO_STREAM_ID_FILTER (~0U) di dvb-core: PLP automatico (il primo). */
#define XBT_PLP_AUTO 0xFFFFFFFFu

struct xbt_tune {
	enum xbt_delsys delsys;
	uint32_t freq_hz;
	uint32_t bw_hz;      /* 5, 6, 7 o 8 MHz */
	uint32_t plp_id;     /* solo DVB-T2: 0..255 o XBT_PLP_AUTO */
	/*
	 * Solo DVB-C. Il demodulatore riconosce da solo il symbol rate: serve
	 * solo per scegliere la tabella del tuner (6 o 8 MHz), come dvb-core che
	 * calcola bandwidth_hz = symbol_rate * 1.15 (roll-off Annex A).
	 * 0 = sconosciuto (tabella 8 MHz). bw_hz e' ignorato.
	 */
	uint32_t symbol_rate;   /* simboli/s, 1000000..7200000 o 0 */
	uint16_t qam;           /* 16, 32, 64, 128, 256 o 0 = ricerca automatica */
};

/* Stessi bit di enum fe_status (include/uapi/linux/dvb/frontend.h). */
#define XBT_FE_HAS_SIGNAL   0x01
#define XBT_FE_HAS_CARRIER  0x02
#define XBT_FE_HAS_VITERBI  0x04
#define XBT_FE_HAS_SYNC     0x08
#define XBT_FE_HAS_LOCK     0x10

struct xbt_fe_status {
	unsigned int status;      /* XBT_FE_HAS_* */
	uint8_t raw_stage;        /* registro di acquisizione letto (0x18:0x7F o 0x1C:0x92) */

	int strength_valid;
	uint32_t strength;        /* relativo, 0..0xFFFF (AGC, non calibrato) */

	int cnr_valid;
	uint32_t cnr_raw;         /* valore grezzo del monitor CNR */
	int cnr_miso;             /* solo DVB-T2: 1 = MISO */
	uint32_t cnr_noise;       /* solo DVB-C: cnr_raw = segnale, cnr_noise = rumore */

	int per_valid;
	uint32_t block_errors;    /* conteggi dell'ultima finestra (non cumulati) */
	uint32_t block_count;
};

struct mn88472;
struct tda18250;

struct xbt_frontend {
	const xbt_hal *hal;
	struct mn88472 *demod;
	struct tda18250 *tuner;
};

/* Accensione: init demod (con firmware se serve) poi init tuner. */
int xbt_fe_init(struct xbt_frontend *fe, const uint8_t *demod_fw, size_t demod_fw_len,
		int *demod_fw_loaded);
int xbt_fe_tune(struct xbt_frontend *fe, const struct xbt_tune *t);
int xbt_fe_read_status(struct xbt_frontend *fe, enum xbt_delsys delsys,
		       struct xbt_fe_status *st);
/* Sleep: tuner poi demod, come dvb_frontend_thread() (dvb_frontend.c). */
int xbt_fe_sleep(struct xbt_frontend *fe);

/* Formula CNR del driver Linux, in millesimi di dB (0 se non calcolabile). */
int xbt_cnr_millidb(enum xbt_delsys delsys, uint32_t raw, int miso);
/* DVB-C: 10*log10(8 * segnale / rumore) dB, in millesimi di dB. */
int xbt_cnr_millidb_dvbc(uint32_t signal, uint32_t noise);
/* CNR da una lettura di stato, per qualunque sistema (0 se non valido). */
int xbt_fe_cnr_millidb(enum xbt_delsys delsys, const struct xbt_fe_status *st);
/* Banda per il tuner: bw_hz per DVB-T/T2, symbol_rate*1.15 per DVB-C. */
uint32_t xbt_tune_bw_hz(const struct xbt_tune *t);

#endif /* XBT_FRONTEND_H */
