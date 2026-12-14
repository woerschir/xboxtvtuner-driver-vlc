// SPDX-License-Identifier: GPL-2.0-only
/*
 * Orchestrazione demod + tuner nell'ordine di dvb-core (vedi frontend.h).
 */
#include "frontend.h"
#include "mn88472.h"
#include "tda18250.h"

int xbt_fe_init(struct xbt_frontend *fe, const uint8_t *demod_fw, size_t demod_fw_len,
		int *demod_fw_loaded)
{
	int ret = mn88472_init(fe->demod, demod_fw, demod_fw_len, demod_fw_loaded);

	if (ret) {
		XBT_LOG(fe->hal, "    init demodulatore fallito: %d (%s)\n", ret, xbt_strerror(ret));
		return ret;
	}
	ret = tda18250_init(fe->tuner);
	if (ret)
		XBT_LOG(fe->hal, "    init tuner fallito: %d (%s)\n", ret, xbt_strerror(ret));
	return ret;
}

int xbt_fe_tune(struct xbt_frontend *fe, const struct xbt_tune *t)
{
	int ret;

	/* mn88472_set_frontend(): prima la validazione, poi il tuner, poi i registri. */
	ret = mn88472_check_params(t);
	if (ret)
		return ret;
	ret = tda18250_set_params(fe->tuner, t->delsys, t->freq_hz, xbt_tune_bw_hz(t));
	if (ret) {
		XBT_LOG(fe->hal, "    sintonia tuner fallita: %d (%s)\n", ret, xbt_strerror(ret));
		return ret;
	}
	ret = mn88472_set_frontend(fe->demod, t, tda18250_get_if_hz(fe->tuner));
	if (ret)
		XBT_LOG(fe->hal, "    programmazione demodulatore fallita: %d (%s)\n",
			ret, xbt_strerror(ret));
	return ret;
}

uint32_t xbt_tune_bw_hz(const struct xbt_tune *t)
{
	if (t->delsys != XBT_SYS_DVBC)
		return t->bw_hz;
	/* dvb-core (dvb_frontend.c, dtv_set_frontend): per SYS_DVBC_ANNEX_A
	 * bandwidth_hz = mult_frac(symbol_rate, 115, 100). Senza symbol rate si
	 * usa la tabella 8 MHz, la piu' comune per DVB-C in Europa (6,9 Msym/s). */
	if (t->symbol_rate == 0)
		return 8000000u;
	return (uint32_t)((uint64_t)t->symbol_rate * 115u / 100u);
}

int xbt_fe_read_status(struct xbt_frontend *fe, enum xbt_delsys delsys,
		       struct xbt_fe_status *st)
{
	return mn88472_read_status(fe->demod, delsys, st);
}

int xbt_fe_sleep(struct xbt_frontend *fe)
{
	int r1 = tda18250_sleep(fe->tuner);
	int r2 = mn88472_sleep(fe->demod);

	return r1 ? r1 : r2;
}

/* log2(x) in virgola fissa Q16, solo aritmetica intera (x > 0). */
static int64_t ilog2_q16(uint32_t x)
{
	int n = 31;
	uint64_t y;
	int64_t res;
	int i;

	while (!(x & (1u << n)))
		n--;
	/* mantissa normalizzata in [1, 2) in Q30 */
	y = n >= 30 ? (uint64_t)x >> (n - 30) : (uint64_t)x << (30 - n);
	res = (int64_t)n << 16;
	for (i = 15; i >= 0; i--) {
		y = (y * y) >> 30;
		if (y >= (2ull << 30)) {
			y >>= 1;
			res |= (int64_t)1 << i;
		}
	}
	return res;
}

/*
 * mn88472_read_status():
 *   DVB-T, DVB-T2 SISO: 10*log10(65536/v) + 2 dB
 *   DVB-T2 MISO:        10*log10(16384/v) - 6 dB
 * con limite inferiore a 0 come in [THOR] (mn8847x_cnr_millidb()).
 * Solo aritmetica intera (usabile nel driver kernel):
 * 10*log10(a/v) [mdB] = (log2 a - log2 v) * 10000*log10(2).
 */
int xbt_cnr_millidb(enum xbt_delsys delsys, uint32_t raw, int miso)
{
	int64_t l2, mdb;
	int t2miso = delsys == XBT_SYS_DVBT2 && miso;

	if (raw == 0)
		return 0;
	l2 = ilog2_q16(t2miso ? 16384u : 65536u) - ilog2_q16(raw);
	mdb = l2 * 30103 / (10 * 65536) + (t2miso ? -6000 : 2000);
	return mdb <= 0 ? 0 : (int)mdb;
}

/* mn88472_read_status(), DVB-C: 10*log10(8 * signal / noise). */
int xbt_cnr_millidb_dvbc(uint32_t signal, uint32_t noise)
{
	int64_t l2, mdb;

	if (signal == 0 || noise == 0)
		return 0;
	l2 = ((int64_t)3 << 16) + ilog2_q16(signal) - ilog2_q16(noise);
	mdb = l2 * 30103 / (10 * 65536);
	return mdb <= 0 ? 0 : (int)mdb;
}

int xbt_fe_cnr_millidb(enum xbt_delsys delsys, const struct xbt_fe_status *st)
{
	if (!st->cnr_valid)
		return 0;
	if (delsys == XBT_SYS_DVBC)
		return xbt_cnr_millidb_dvbc(st->cnr_raw, st->cnr_noise);
	return xbt_cnr_millidb(delsys, st->cnr_raw, st->cnr_miso);
}
