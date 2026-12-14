// SPDX-License-Identifier: GPL-2.0-only
/*
 * Panasonic MN88472: init, set_frontend, read_status, sleep (DVB-T/T2/C).
 * Vedi mn88472.h per provenienza e licenza della logica.
 */
#include <string.h>
#include "dib0700.h"
#include "mn88472.h"

/* Indirizzi I2C dei banchi (regmap[0..2] in Linux). */
#define B0 0x18
#define B1 0x1A
#define B2 0x1C

/* Registri (nomi da mn88472_priv.h di [THOR]). */
#define R0_DVBT_MODE              0x00
#define R0_DVBT_MODE_SEARCH       0x01
#define R0_DVBT_SEARCH_TIMEOUT_2  0x07
#define R0_DVBT_FILTER_2          0x46
#define R0_DVBT_ACQ_STATUS        0x7f
#define R0_DVBT_CNR_HIGH          0x9c
#define R0_AGC_REFERENCE          0xb4
#define R0_IMPSET                 0xcd
#define R0_FDAGCSET               0xd4
#define R0_TGAINSET               0xd6
#define R0_TS_FIFO                0xd9
#define R0_PACKET_ERROR_HIGH      0xe1
#define R0_FW_CONTROL             0xf5
#define R0_FW_DATA                0xf6
#define R0_FW_FLAGS               0xf8
#define R1_DVBC_QAM_SEARCH        0x00   /* CHSRCHSET_C */
#define R1_DVBC_ACQ_STAGE         0x84
#define R1_DVBC_ACQ_STATUS        0x85
#define R1_DVBC_LOCK_STATUS       0x89
#define R1_DVBC_SIGNAL_NOISE      0xa1
#define R1_FECSET3                0xf6
#define R2_PLL_SETTING_1          0x00
#define R2_PLL_SETTING_2          0x01
#define R2_PLL_CONTROL            0x02
#define R2_DELIVERY_SYSTEM        0x03
#define R2_BANDWIDTH              0x04
#define R2_POWER_CONTROL          0x05
#define R2_TS_FORMAT              0x08
#define R2_OUTPUT_HIZ_1           0x0b
#define R2_OUTPUT_HIZ_2           0x0c
#define R2_IF_NCO_HIGH            0x10
#define R2_BW_COEFF               0x13
#define R2_DVBT2_WIDE_AFC_3       0x2b
#define R2_DVBT2_FEC_PLP_MODE     0x30
#define R2_DVBT2_PLP_ID           0x32
#define R2_DVBT2_DETECTION_2      0x4f
#define R2_AGC_HIGH               0x8e
#define R2_DVBT2_ACQ_STATUS       0x92
#define R2_DVBT2_CNR_FLAGS        0xbc
#define R2_RESET_CONTROL          0xf8

static int wr(struct mn88472 *d, uint8_t bank, uint8_t reg, uint8_t val)
{
	return xbt_i2c_write_reg(d->hal, bank, reg, val);
}

static int rd(struct mn88472 *d, uint8_t bank, uint8_t reg, uint8_t *val)
{
	return xbt_i2c_read_regs(d->hal, bank, reg, val, 1);
}

void mn88472_setup_xbox(struct mn88472 *d, const xbt_hal *hal)
{
	memset(d, 0, sizeof(*d));
	d->hal = hal;
	d->i2c_wr_max = MN88472_XBOX_I2C_WR_MAX;
	d->clk = MN88472_XBOX_XTAL_HZ;
	d->ts_serial = 0;
	d->ts_variable_clk = 0;
}

int mn88472_init(struct mn88472 *d, const uint8_t *fw, size_t fw_len, int *fw_loaded)
{
	uint8_t v;
	size_t pos, len, chunk;
	int ret;

	if (fw_loaded)
		*fw_loaded = 0;
	d->active = 0;

	/* Power up */
	if ((ret = wr(d, B2, R2_POWER_CONTROL, 0x00)) ||
	    (ret = wr(d, B2, R2_OUTPUT_HIZ_1, 0x00)) ||
	    (ret = wr(d, B2, R2_OUTPUT_HIZ_2, 0x00)))
		return ret;

	/* Firmware gia' in esecuzione? (bit0 = sequencer fermo) */
	ret = rd(d, B0, R0_FW_CONTROL, &v);
	if (ret)
		return ret;
	XBT_LOG(d->hal, "    mn88472: 0x18:0xF5 = 0x%02X (%s)\n", v,
		(v & 0x01) ? "firmware da caricare" : "firmware gia' attivo");

	if (v & 0x01) {
		chunk = (size_t)d->i2c_wr_max - 1u;
		if (!fw || fw_len == 0 || d->i2c_wr_max < 2)
			return XBT_EINVAL;

		ret = wr(d, B0, R0_FW_CONTROL, 0x03);
		if (ret)
			return ret;
		/* 0xF6 e' una porta dati fissa: ogni blocco riparte da 0xF6. */
		for (pos = 0; pos < fw_len; pos += len) {
			len = fw_len - pos < chunk ? fw_len - pos : chunk;
			ret = xbt_i2c_write_regs(d->hal, B0, R0_FW_DATA, &fw[pos], (uint16_t)len);
			if (ret) {
				XBT_LOG(d->hal, "    mn88472: download fallito a %u/%u (%d)\n",
					(unsigned)pos, (unsigned)fw_len, ret);
				return ret;
			}
		}
		/* Parity check */
		ret = rd(d, B0, R0_FW_FLAGS, &v);
		if (ret)
			return ret;
		XBT_LOG(d->hal, "    mn88472: 0x18:0xF8 = 0x%02X (parita' %s)\n", v,
			(v & 0x10) ? "ERRATA" : "ok");
		if (v & 0x10)
			return XBT_EFORMAT;
		ret = wr(d, B0, R0_FW_CONTROL, 0x00);
		if (ret)
			return ret;
		if (fw_loaded)
			*fw_loaded = 1;
	}

	/* TS config */
	if ((ret = wr(d, B2, R2_TS_FORMAT, d->ts_serial ? 0x1d : 0x00)) ||
	    (ret = wr(d, B0, R0_TS_FIFO, d->ts_variable_clk ? 0xe3 : 0xe1)))
		return ret;

	d->active = 1;
	return XBT_OK;
}

int mn88472_check_params(const struct xbt_tune *t)
{
	if (t->delsys == XBT_SYS_DVBC) {
		/* mn88472_ops.info: symbol_rate_min 1000000, symbol_rate_max 7200000 */
		if (t->symbol_rate && (t->symbol_rate < 1000000u || t->symbol_rate > 7200000u))
			return XBT_EINVAL;
		switch (t->qam) {
		case 0: case 16: case 32: case 64: case 128: case 256:
			return XBT_OK;
		default:
			return XBT_EINVAL;
		}
	}
	if (t->delsys != XBT_SYS_DVBT && t->delsys != XBT_SYS_DVBT2)
		return XBT_EINVAL;
	switch (t->bw_hz) {
	case 5000000: case 6000000: case 7000000: case 8000000:
		return XBT_OK;
	default:
		return XBT_EINVAL;
	}
}

int mn88472_set_frontend(struct mn88472 *d, const struct xbt_tune *t, uint32_t if_hz)
{
	static const uint8_t bw_coeff[4][7] = {
		{ 0x8f, 0x80, 0x00, 0x08, 0xee, 0x08, 0xee },   /* 8 MHz */
		{ 0xa4, 0x00, 0x00, 0x0f, 0x2c, 0x0f, 0x2c },   /* 7 MHz */
		{ 0xbf, 0x55, 0x55, 0x15, 0x6b, 0x15, 0x6b },   /* 6 MHz */
		{ 0xe5, 0x99, 0x9a, 0x1b, 0xa9, 0x1b, 0xa9 },   /* 5 MHz */
	};
	const int t2 = t->delsys == XBT_SYS_DVBT2;
	const int c = t->delsys == XBT_SYS_DVBC;
	uint8_t bw_val, buf[3], v, sys_val;
	uint32_t nco;
	int ret, i;

	if (!d->active)
		return XBT_EINVAL;
	ret = mn88472_check_params(t);
	if (ret)
		return ret;
	/* DVB-C: coefficienti e valore 8 MHz come [THOR] (upstream non li scrive) */
	bw_val = (uint8_t)(c || t->bw_hz == 8000000 ? 0 : t->bw_hz == 7000000 ? 1 :
			   t->bw_hz == 6000000 ? 2 : 3);
	sys_val = c ? 0x04 : t2 ? 0x03 : 0x02;   /* MN88472_SET_SYSTEM_DVBC/T2/T */

	if ((ret = wr(d, B2, R2_PLL_SETTING_1, 0x66)) ||
	    (ret = wr(d, B2, R2_PLL_SETTING_2, 0x00)) ||
	    (ret = wr(d, B2, R2_PLL_CONTROL, 0x01)) ||
	    (ret = wr(d, B2, R2_DELIVERY_SYSTEM, sys_val)) ||
	    (ret = wr(d, B2, R2_BANDWIDTH, bw_val)))
		return ret;

	/* IF: DIV_ROUND_CLOSEST_ULL(if * 2^24, clk) */
	nco = (uint32_t)((((uint64_t)if_hz << 24) + d->clk / 2) / d->clk);
	buf[0] = (uint8_t)(nco >> 16);
	buf[1] = (uint8_t)(nco >> 8);
	buf[2] = (uint8_t)nco;
	for (i = 0; i < 3; i++)
		if ((ret = wr(d, B2, (uint8_t)(R2_IF_NCO_HIGH + i), buf[i])))
			return ret;

	for (i = 0; i < 7; i++)
		if ((ret = wr(d, B2, (uint8_t)(R2_BW_COEFF + i), bw_coeff[bw_val][i])))
			return ret;

	/* Valori per sistema da mn88472_set_frontend() (upstream = [THOR]):
	 *            AGCREF  IMPSET  FDAGCSET  TGAINSET
	 *   DVB-T     0x00    0x1f     0x0a      0x48
	 *   DVB-T2    0xf6    0x01     0x09      0x46
	 *   DVB-C     0x00    0x17     0x09      0x48                         */
	if ((ret = wr(d, B0, R0_DVBT_FILTER_2,
		      (!t2 && !c && t->bw_hz == 7000000) ? 0x10 : 0x00)) ||
	    (ret = wr(d, B0, R0_AGC_REFERENCE, t2 ? 0xf6 : 0x00)) ||
	    (ret = wr(d, B0, R0_IMPSET, c ? 0x17 : t2 ? 0x01 : 0x1f)) ||
	    (ret = wr(d, B0, R0_FDAGCSET, (t2 || c) ? 0x09 : 0x0a)) ||
	    (ret = wr(d, B0, R0_TGAINSET, t2 ? 0x46 : 0x48)))
		return ret;

	if (c) {
		/* [THOR]: CHSRCHSET_C (banco 1, 0x00), campo 0x0f sostituito per
		 * intero cosi' una nuova sintonia puo' tornare alla ricerca automatica.
		 * Valori MN88472_SET_QAM*: 16=0x0c 32=0x0b 64=0x08 128=0x0a 256=0x09 auto=0x00 */
		uint8_t q = t->qam == 16 ? 0x0c : t->qam == 32 ? 0x0b : t->qam == 64 ? 0x08 :
			    t->qam == 128 ? 0x0a : t->qam == 256 ? 0x09 : 0x00;

		ret = rd(d, B1, R1_DVBC_QAM_SEARCH, &v);
		if (ret)
			return ret;
		if ((uint8_t)((v & ~0x0f) | q) != v &&
		    (ret = wr(d, B1, R1_DVBC_QAM_SEARCH, (uint8_t)((v & ~0x0f) | q))))
			return ret;
	} else if (!t2) {
		/* Modo e intervallo di guardia sempre in ricerca automatica. */
		if ((ret = wr(d, B0, R0_DVBT_SEARCH_TIMEOUT_2, 0x26)) ||
		    (ret = wr(d, B0, R0_DVBT_MODE, 0xba)) ||
		    (ret = wr(d, B0, R0_DVBT_MODE_SEARCH, 0x13)))
			return ret;
	} else {
		const int automatic = t->plp_id > 0xff;

		if ((ret = wr(d, B2, R2_DVBT2_WIDE_AFC_3, 0x13)) ||
		    (ret = wr(d, B2, R2_DVBT2_DETECTION_2, 0x05)) ||
		    (ret = wr(d, B1, R1_FECSET3, 0x05)))
			return ret;
		/* regmap_update_bits(0x30, 0x80, ordinale/ID): scrive solo se cambia */
		ret = rd(d, B2, R2_DVBT2_FEC_PLP_MODE, &v);
		if (ret)
			return ret;
		{
			uint8_t nv = (uint8_t)((v & ~0x80) | (automatic ? 0x80 : 0x00));
			if (nv != v && (ret = wr(d, B2, R2_DVBT2_FEC_PLP_MODE, nv)))
				return ret;
		}
		ret = wr(d, B2, R2_DVBT2_PLP_ID, automatic ? 0 : (uint8_t)t->plp_id);
		if (ret)
			return ret;
	}

	/* Reset della FSM e 10 ms di assestamento ([THOR]). */
	ret = wr(d, B2, R2_RESET_CONTROL, 0x9f);
	if (ret)
		return ret;
	d->hal->delay_ms(d->hal->ctx, 10);
	return XBT_OK;
}

int mn88472_read_status(struct mn88472 *d, enum xbt_delsys delsys, struct xbt_fe_status *st)
{
	uint8_t v, buf[4];
	int ret, i;

	memset(st, 0, sizeof(*st));
	if (!d->active)
		return XBT_EINVAL;

	if (delsys == XBT_SYS_DVBT) {
		ret = rd(d, B0, R0_DVBT_ACQ_STATUS, &v);
		if (ret)
			return ret;
		st->raw_stage = v;
		/* Errori OFDM o di ricerca modo invalidano lo stadio ([THOR]). */
		if (!(v & 0xa0) && (v & 0x0f) >= 0x09)
			st->status = XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER |
				     XBT_FE_HAS_VITERBI | XBT_FE_HAS_SYNC | XBT_FE_HAS_LOCK;
	} else if (delsys == XBT_SYS_DVBT2) {
		ret = rd(d, B2, R2_DVBT2_ACQ_STATUS, &v);
		if (ret)
			return ret;
		st->raw_stage = v;
		if (v & 0x40)                /* P1 give-up */
			st->status = 0;
		else if ((v & 0x0f) >= 0x0d)
			st->status = XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER |
				     XBT_FE_HAS_VITERBI | XBT_FE_HAS_SYNC | XBT_FE_HAS_LOCK;
		else if ((v & 0x0f) >= 0x0a)
			st->status = XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER | XBT_FE_HAS_VITERBI;
		else if ((v & 0x0f) >= 0x07)
			st->status = XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER;
	} else if (delsys == XBT_SYS_DVBC) {
		/* [THOR]: errore QAM (0x85 bit 6) o VQLOCK assente (0x89 bit 0)
		 * invalidano lo stadio; aggancio con stadio 0x84 = 8 o 9.
		 * (upstream: solo stadio 0x84 >= 8) */
		ret = rd(d, B1, R1_DVBC_ACQ_STATUS, &v);
		if (ret)
			return ret;
		if (!(v & 0x40)) {
			ret = rd(d, B1, R1_DVBC_LOCK_STATUS, &v);
			if (ret)
				return ret;
			if (v & 0x01) {
				ret = rd(d, B1, R1_DVBC_ACQ_STAGE, &v);
				if (ret)
					return ret;
				st->raw_stage = v;
				if ((v & 0x0f) == 0x08 || (v & 0x0f) == 0x09)
					st->status = XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER |
						     XBT_FE_HAS_VITERBI | XBT_FE_HAS_SYNC |
						     XBT_FE_HAS_LOCK;
			}
		}
	} else {
		return XBT_EINVAL;
	}

	/* Intensita': monitor AGC a 10 bit allineato a sinistra su 0x8E/0x8F. */
	if (st->status & XBT_FE_HAS_SIGNAL) {
		for (i = 0; i < 2; i++)
			if ((ret = rd(d, B2, (uint8_t)(R2_AGC_HIGH + i), &buf[i])))
				return ret;
		st->strength = (uint32_t)buf[0] << 8 | (buf[1] & 0xc0) | buf[0] >> 2;
		st->strength_valid = 1;
	}

	/* CNR (valore grezzo; conversione in xbt_cnr_millidb()). */
	if (st->status & XBT_FE_HAS_VITERBI) {
		if (delsys == XBT_SYS_DVBT) {
			ret = xbt_i2c_read_regs(d->hal, B0, R0_DVBT_CNR_HIGH, buf, 2);
			if (ret)
				return ret;
			st->cnr_raw = (uint32_t)buf[0] << 8 | buf[1];
		} else if (delsys == XBT_SYS_DVBC) {
			/* banco 1, 0xA1..0xA4: segnale (16 bit), rumore (16 bit) */
			ret = xbt_i2c_read_regs(d->hal, B1, R1_DVBC_SIGNAL_NOISE, buf, 4);
			if (ret)
				return ret;
			st->cnr_raw = (uint32_t)buf[0] << 8 | buf[1];
			st->cnr_noise = (uint32_t)buf[2] << 8 | buf[3];
		} else {
			for (i = 0; i < 3; i++)
				if ((ret = rd(d, B2, (uint8_t)(R2_DVBT2_CNR_FLAGS + i), &buf[i])))
					return ret;
			st->cnr_raw = (uint32_t)buf[1] << 8 | buf[2];
			st->cnr_miso = (buf[0] >> 2) & 0x01;
		}
		st->cnr_valid = 1;
	}

	/* Pacchetti errati / pacchetti (banco 0, 0xE1..0xE4). */
	if (st->status & XBT_FE_HAS_SYNC) {
		ret = xbt_i2c_read_regs(d->hal, B0, R0_PACKET_ERROR_HIGH, buf, 4);
		if (ret)
			return ret;
		st->block_errors = (uint32_t)buf[0] << 8 | buf[1];
		st->block_count = (uint32_t)buf[2] << 8 | buf[3];
		st->per_valid = 1;
	}
	return XBT_OK;
}

int mn88472_sleep(struct mn88472 *d)
{
	int ret;

	d->active = 0;
	if ((ret = wr(d, B2, R2_OUTPUT_HIZ_2, 0x30)) ||
	    (ret = wr(d, B2, R2_OUTPUT_HIZ_1, 0x30)) ||
	    (ret = wr(d, B2, R2_POWER_CONTROL, 0x3e)))
		return ret;
	return XBT_OK;
}
