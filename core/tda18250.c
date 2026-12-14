// SPDX-License-Identifier: GPL-2.0-only
/*
 * NXP TDA18250: power_control, init, set_params (DVB-T/T2), sleep.
 * Vedi tda18250.h per provenienza e licenza della logica.
 */
#include <string.h>
#include "dib0700.h"
#include "tda18250.h"

#define R00_ID1       0x00
#define R06_POWER2    0x06
#define R08_IRQ1      0x08
#define R0A_IRQ3      0x0a
#define R0C_AGC11     0x0c
#define R0D_AGC12     0x0d
#define R0F_AGC14     0x0f
#define R10_LT1       0x10
#define R12_AGC21     0x12
#define R13_AGC22     0x13
#define R14_AGC23     0x14
#define R16_AGC25     0x16
#define R17_AGC31     0x17
#define R1A_AGCK      0x1a
#define R1F_RF_BPF    0x1f
#define R20_IR_MIX    0x20
#define R25_REF       0x25
#define R26_IF        0x26
#define R27_RF1       0x27
#define R2A_MSM1      0x2a
#define R2B_MSM2      0x2b
#define R34_MD1       0x34
#define R39_SD5       0x39
#define R46_CPUMP     0x46
#define R4D_XTALFLX1  0x4d
#define R4F_XTALFLX3  0x4f
#define R58_AGC2_UP1  0x58
#define R5A_H3H5      0x5a

#define IRQ_CAL      0x81
#define IRQ_HW_INIT  0x82
#define IRQ_TUNE     0x88

static int wr(struct tda18250 *t, uint8_t reg, uint8_t val)
{
	return xbt_i2c_write_reg(t->hal, t->addr, reg, val);
}

static int rd(struct tda18250 *t, uint8_t reg, uint8_t *val)
{
	return xbt_i2c_read_regs(t->hal, t->addr, reg, val, 1);
}

/* regmap_write_bits(): lettura-modifica-scrittura forzata. */
static int wbits(struct tda18250 *t, uint8_t reg, uint8_t mask, uint8_t val)
{
	return xbt_i2c_update_bits(t->hal, t->addr, reg, mask, val, 1);
}

void tda18250_setup_xbox(struct tda18250 *t, const xbt_hal *hal)
{
	memset(t, 0, sizeof(*t));
	t->hal = hal;
	t->addr = 0x60;
	t->xtal = TDA18250_XTAL_27MHZ;
	t->if_dvbt_6 = 3950;
	t->if_dvbt_7 = 4450;
	t->if_dvbt_8 = 4950;
	t->if_dvbc_6 = 4950;   /* dib0700_devices.c, xbox_one_attach() */
	t->if_dvbc_8 = 4950;
	t->loopthrough = 1;
}

static int power_normal(struct tda18250 *t)
{
	int ret;

	if ((ret = wbits(t, R06_POWER2, 0x07, 0x00)) ||
	    (ret = wbits(t, R25_REF, 0xc0, 0xc0)))
		return ret;
	return XBT_OK;
}

static int power_standby(struct tda18250 *t)
{
	uint8_t v;
	int ret;

	if (t->loopthrough) {
		if ((ret = wbits(t, R25_REF, 0xc0, 0x80)) ||
		    (ret = wbits(t, R06_POWER2, 0x07, 0x02)) ||
		    (ret = wbits(t, R10_LT1, 0x80, 0x00)))
			return ret;
	} else {
		if ((ret = wbits(t, R25_REF, 0xc0, 0x80)) ||
		    (ret = wbits(t, R06_POWER2, 0x07, 0x01)) ||
		    (ret = rd(t, R0D_AGC12, &v)) ||
		    (ret = wbits(t, R0D_AGC12, 0x03, 0x03)) ||
		    (ret = wbits(t, R10_LT1, 0x80, 0x80)) ||
		    (ret = wbits(t, R0D_AGC12, 0x03, v & 0x03)))
			return ret;
	}
	return XBT_OK;
}

/* tda18250_wait_for_irq(): polling di R08 ogni 'step' ms per 'maxwait' ms. */
static int wait_for_irq(struct tda18250 *t, unsigned maxwait, unsigned step, uint8_t irq)
{
	unsigned i, n = maxwait / step + 1;
	uint8_t v = 0;
	int ret;

	for (i = 0; i < n; i++) {
		ret = rd(t, R08_IRQ1, &v);
		if (ret)
			return ret;
		if ((v & irq) == irq)
			return XBT_OK;
		t->hal->delay_ms(t->hal->ctx, step);
	}
	XBT_LOG(t->hal, "    tda18250: timeout IRQ 0x%02X (R08=0x%02X)\n", irq, v);
	return XBT_ETIMEDOUT;
}

int tda18250_probe(struct tda18250 *t)
{
	uint8_t id[3];
	int ret;

	ret = xbt_i2c_read_regs(t->hal, t->addr, R00_ID1, id, 3);
	if (ret)
		return ret;
	if ((id[0] != 0xc7 && id[0] != 0x47) || id[1] != 0x4a ||
	    (id[2] != 0x20 && id[2] != 0x21))
		return XBT_ENODEV;
	t->slave = id[0] == 0x47;
	t->if_khz = 0;
	t->warm = 0;
	return power_standby(t);
}

int tda18250_init(struct tda18250 *t)
{
	static const uint8_t init_regs[][2] = {
		{ 0x0c, 0xc7 }, { 0x0d, 0x5d }, { 0x0e, 0x40 }, { 0x0f, 0x0e },
		{ 0x10, 0x47 }, { 0x11, 0x4e }, { 0x12, 0x26 }, { 0x13, 0x60 },
		{ 0x18, 0x37 }, { 0x19, 0x09 }, { 0x1a, 0x00 }, { 0x1e, 0x29 },
		{ 0x1f, 0x06 }, { 0x20, 0xc6 }, { 0x21, 0x00 }, { 0x2c, 0x75 },
		{ 0x2d, 0x06 }, { 0x2e, 0x07 }, { 0x30, 0x0e }, { 0x31, 0x00 },
		{ 0x39, 0x00 }, { 0x3b, 0x55 }, { 0x3c, 0xa7 }, { 0x3f, 0x85 },
		{ 0x40, 0x87 }, { 0x41, 0xc0 }, { 0x43, 0x40 }, { 0x44, 0xc0 },
		{ 0x46, 0x0c }, { 0x47, 0x64 }, { 0x4b, 0x30 }, { 0x59, 0x05 },
		{ 0x5b, 0x07 }, { 0x5c, 0x00 },
	};
	static const uint8_t xtal_regs[5][5] = {
		/* reg:  4d    4e    4f    50    51 */
		{ 0x3e, 0x80, 0x50, 0x00, 0x20 },   /* 16 MHz */
		{ 0x5d, 0xc0, 0xec, 0x00, 0x18 },   /* 24 MHz */
		{ 0x61, 0xa8, 0xec, 0x80, 0x19 },   /* 25 MHz */
		{ 0x69, 0x78, 0x8d, 0x80, 0x1b },   /* 27 MHz */
		{ 0x75, 0x30, 0x8f, 0x00, 0x1e },   /* 30 MHz */
	};
	size_t i;
	int ret;

	if ((unsigned)t->xtal > TDA18250_XTAL_30MHZ)
		return XBT_EINVAL;
	ret = power_normal(t);
	if (ret)
		return ret;
	t->hal->delay_ms(t->hal->ctx, 20);

	if (!t->warm) {
		for (i = 0; i < sizeof(init_regs) / sizeof(init_regs[0]); i++)
			if ((ret = wr(t, init_regs[i][0], init_regs[i][1])))
				return ret;
		if ((ret = xbt_i2c_write_regs(t->hal, t->addr, R4D_XTALFLX1, xtal_regs[t->xtal], 5)) ||
		    (ret = wbits(t, R10_LT1, 0x80, t->loopthrough ? 0x00 : 0x80)) ||
		    (ret = wr(t, R0A_IRQ3, IRQ_HW_INIT)) ||     /* clear IRQ */
		    (ret = wr(t, R2A_MSM1, 0x70)) ||            /* start HW init */
		    (ret = wr(t, R2B_MSM2, 0x01)) ||
		    (ret = wait_for_irq(t, 500, 10, IRQ_HW_INIT)) ||
		    (ret = wr(t, R2A_MSM1, 0x02)) ||            /* calibrazione */
		    (ret = wr(t, R2B_MSM2, 0x01)) ||
		    (ret = wait_for_irq(t, 500, 10, IRQ_CAL)))
			return ret;
		t->warm = 1;
	}

	/*
	 * "power up LNA": il driver Linux scrive bit7 di R0C = 0, cioe' lo stesso
	 * valore usato in tda18250_sleep() ("power down LNA"). Replicato fedelmente.
	 */
	return wbits(t, R0C_AGC11, 0x80, 0x00);
}

/* tda18250_set_agc(): rami SYS_DVBT/SYS_DVBT2 e "default" (DVB-C/QAM). */
static int set_agc(struct tda18250 *t, enum xbt_delsys delsys, uint32_t freq, uint32_t bw)
{
	const int low = freq < 320000000u;
	uint8_t h3h5 = 0x00, agc1, agc2_lo, agc2_hi, agc25, agc3_lo, agc3_hi, s2d, agc25lo, agc14;
	int ret;

	if (delsys != XBT_SYS_DVBC) {
		agc1 = 4;
		agc2_lo = low ? 20 : 16;
		agc2_hi = low ? 22 : 18;
		agc25 = 98;
		agc3_lo = low ? 5 : 7;
		agc3_hi = low ? 10 : 12;
		s2d = (bw == 8000000u) ? 0x04 : (low ? 0x04 : 0x02);
		agc25lo = 0;
		agc14 = bw == 8000000u ? 0x0c : 0x09;
	} else {
		const int bw6 = bw == 6000000u;   /* altrimenti "7.935 and 8 MHz" */

		if (freq < 100000000u && bw6)
			h3h5 = 0x80;
		if (bw6) {
			agc1 = freq < 800000000u ? 6 : 4;
			if (freq < 600000000u) {
				agc2_lo = 18; agc2_hi = 22;
			} else if (freq < 800000000u) {
				agc2_lo = 16; agc2_hi = 20;
			} else {
				agc2_lo = 14; agc2_hi = 16;
			}
			s2d = (freq > 172544000u && freq < 320000000u) ? 0x04 : 0x02;
		} else {
			agc1 = freq < 100000000u ? 2 : 3;
			agc2_lo = low ? 16 : 18;
			agc2_hi = low ? 18 : 20;
			s2d = (freq > 320000000u && freq < 600000000u) ? 0x02 : 0x04;
		}
		agc25 = 90;
		agc3_lo = 7;
		agc3_hi = 12;
		agc25lo = freq < 600000000u ? 0 : 3;
		agc14 = 0x0c;
	}

	if ((ret = wbits(t, R1F_RF_BPF, 0x87, 0x06)) ||
	    (ret = wr(t, R5A_H3H5, h3h5)) ||
	    (ret = wbits(t, R0C_AGC11, 0x07, agc1)) ||           /* AGC1 */
	    (ret = wbits(t, R58_AGC2_UP1, 0x1f, (uint8_t)(agc2_hi + 8))) ||
	    (ret = wbits(t, R13_AGC22, 0x1f, agc2_lo)) ||
	    (ret = wbits(t, R14_AGC23, 0x1f, agc2_hi)) ||
	    (ret = wbits(t, R16_AGC25, 0xf8, agc25)) ||
	    (ret = wbits(t, R12_AGC21, 0x60, freq > 800000000u ? 0x40 : 0x20)) ||
	    (ret = wr(t, R17_AGC31, (uint8_t)(agc3_lo << 4 | agc3_hi))) ||
	    (ret = wbits(t, R20_IR_MIX, 0x06, s2d)) ||
	    (ret = wbits(t, R16_AGC25, 0x03, agc25lo)) ||
	    (ret = wbits(t, R0F_AGC14, 0x3f, agc14)))
		return ret;
	return XBT_OK;
}

/* tda18250_pll_calc() */
static int pll_calc(struct tda18250 *t, uint32_t freq, uint8_t *rdiv, uint8_t *ndiv, uint8_t *icp)
{
	unsigned exp, lopd, scale;
	unsigned long fvco;
	uint8_t v;
	int ret;

	ret = rd(t, R34_MD1, &v);
	if (ret)
		return ret;
	exp = (v & 0x70) >> 4;
	if (exp == 0 || exp > 5)
		exp = 1;
	lopd = 1u << (exp - 1);
	scale = v & 0x0f;
	fvco = (unsigned long)lopd * scale * ((freq / 1000) + t->if_khz);

	switch (t->xtal) {
	case TDA18250_XTAL_16MHZ:
		*rdiv = 1; *ndiv = 0; *icp = fvco < 6622000 ? 0x05 : 0x02;
		break;
	case TDA18250_XTAL_24MHZ:
	case TDA18250_XTAL_25MHZ:
		*rdiv = 3; *ndiv = 1; *icp = fvco < 6622000 ? 0x05 : 0x02;
		break;
	case TDA18250_XTAL_27MHZ:
		if (fvco < 6643000) {
			*rdiv = 2; *ndiv = 0; *icp = 0x05;
		} else if (fvco < 6811000) {
			*rdiv = 2; *ndiv = 0; *icp = 0x06;
		} else {
			*rdiv = 3; *ndiv = 1; *icp = 0x02;
		}
		break;
	case TDA18250_XTAL_30MHZ:
		*rdiv = 2; *ndiv = 0; *icp = fvco < 6811000 ? 0x05 : 0x02;
		break;
	default:
		return XBT_EINVAL;
	}
	XBT_LOG(t->hal, "    tda18250: MD1=0x%02X lopd=%u scale=%u fvco=%lu rdiv=%u ndiv=%u icp=%u\n",
		v, lopd, scale, fvco, *rdiv, *ndiv, *icp);
	return XBT_OK;
}

int tda18250_set_params(struct tda18250 *t, enum xbt_delsys delsys,
			uint32_t freq_hz, uint32_t bw_hz)
{
	/* delsys_params[] di tda18250_set_params(): colonne DVB-T 6/7/8 e DVB-C 6/8. */
	static const uint8_t reg[16] = {
		0x22, 0x23, 0x24, 0x21, 0x0d, 0x0c, 0x0f, 0x14,
		0x0e, 0x12, 0x58, 0x59, 0x1a, 0x19, 0x1e, 0x30 };
	static const uint8_t mask[16] = {
		0x77, 0xff, 0xff, 0x87, 0xf0, 0x78, 0x07, 0xe0,
		0x60, 0x0f, 0x60, 0x0f, 0x33, 0x30, 0x80, 0x06 };
	static const uint8_t val[5][16] = {
		{ 0x51, 0x03, 0x83, 0x82, 0x40, 0x48, 0x01, 0xe0,     /* DVBT_6 */
		  0x60, 0x0f, 0x60, 0x05, 0x03, 0x10, 0x00, 0x04 },
		{ 0x52, 0x03, 0x85, 0x82, 0x40, 0x48, 0x01, 0xe0,     /* DVBT_7 */
		  0x60, 0x0f, 0x60, 0x05, 0x03, 0x10, 0x00, 0x04 },
		{ 0x53, 0x03, 0x87, 0x82, 0x40, 0x48, 0x06, 0xe0,     /* DVBT_8 */
		  0x60, 0x07, 0x60, 0x05, 0x03, 0x10, 0x00, 0x04 },
		{ 0x32, 0x05, 0x86, 0x82, 0x50, 0x00, 0x06, 0x60,     /* DVBC_6 */
		  0x40, 0x0e, 0x60, 0x05, 0x33, 0x10, 0x00, 0x04 },
		{ 0x53, 0x03, 0x88, 0x82, 0x50, 0x00, 0x06, 0x60,     /* DVBC_8 */
		  0x40, 0x0e, 0x60, 0x05, 0x33, 0x10, 0x00, 0x04 },
	};
	uint8_t buf[3], rdiv, ndiv, icp;
	uint16_t if_khz;
	uint32_t f_khz;
	int j, i, ret;

	if (delsys != XBT_SYS_DVBT && delsys != XBT_SYS_DVBT2 && delsys != XBT_SYS_DVBC)
		return XBT_EINVAL;
	if (bw_hz == 0 || bw_hz > 8000000u)
		return XBT_EINVAL;
	if (freq_hz < 42000000u || freq_hz > 870000000u)
		return XBT_EINVAL;
	if (delsys == XBT_SYS_DVBC) {
		if (bw_hz <= 6000000u) {
			j = 3; if_khz = t->if_dvbc_6;
		} else {
			j = 4; if_khz = t->if_dvbc_8;
		}
	} else if (bw_hz <= 6000000u) {
		j = 0; if_khz = t->if_dvbt_6;
	} else if (bw_hz <= 7000000u) {
		j = 1; if_khz = t->if_dvbt_7;
	} else {
		j = 2; if_khz = t->if_dvbt_8;
	}

	for (i = 0; i < 16; i++)
		if ((ret = wbits(t, reg[i], mask[i], val[j][i])))
			return ret;

	if (t->if_khz != if_khz) {
		ret = wr(t, R26_IF, (uint8_t)((if_khz + 25) / 50));   /* DIV_ROUND_CLOSEST(if, 50) */
		if (ret)
			return ret;
		t->if_khz = if_khz;
	}

	f_khz = freq_hz / 1000;
	buf[0] = (uint8_t)(f_khz >> 16);
	buf[1] = (uint8_t)(f_khz >> 8);
	buf[2] = (uint8_t)f_khz;

	if ((ret = set_agc(t, delsys, freq_hz, bw_hz)) ||
	    (ret = wbits(t, R1A_AGCK, 0x03, 0x01)) ||
	    (ret = wbits(t, R14_AGC23, 0x40, 0x00)) ||
	    (ret = xbt_i2c_write_regs(t->hal, t->addr, R27_RF1, buf, 3)) ||
	    (ret = wr(t, R0A_IRQ3, IRQ_TUNE)) ||
	    (ret = wr(t, R2A_MSM1, 0x01)) ||                     /* initial tune */
	    (ret = wr(t, R2B_MSM2, 0x01)) ||
	    (ret = wait_for_irq(t, 500, 10, IRQ_TUNE)) ||
	    (ret = pll_calc(t, freq_hz, &rdiv, &ndiv, &icp)) ||
	    (ret = wbits(t, R4F_XTALFLX3, 0xe0, (uint8_t)(rdiv << 6 | ndiv << 5))) ||
	    (ret = wr(t, R0A_IRQ3, IRQ_TUNE)) ||                 /* clear IRQ */
	    (ret = wbits(t, R46_CPUMP, 0x07, 0x00)) ||
	    (ret = wbits(t, R39_SD5, 0x03, 0x00)) ||
	    (ret = wr(t, R2A_MSM1, 0x01)) ||                     /* tune again */
	    (ret = wr(t, R2B_MSM2, 0x01)) ||
	    (ret = wait_for_irq(t, 500, 10, IRQ_TUNE)))
		return ret;

	/* PLL locking */
	t->hal->delay_ms(t->hal->ctx, 20);
	ret = wbits(t, R2B_MSM2, 0x04, 0x04);
	if (ret)
		return ret;
	t->hal->delay_ms(t->hal->ctx, 20);

	if ((ret = wbits(t, R1A_AGCK, 0x03, 0x03)) ||            /* restore AGCK */
	    (ret = wbits(t, R14_AGC23, 0x40, 0x40)) ||
	    (ret = wbits(t, R46_CPUMP, 0x07, icp)))              /* charge pump */
		return ret;
	return XBT_OK;
}

uint32_t tda18250_get_if_hz(const struct tda18250 *t)
{
	return (uint32_t)t->if_khz * 1000u;
}

int tda18250_sleep(struct tda18250 *t)
{
	int ret = wbits(t, R0C_AGC11, 0x80, 0x00);   /* "power down LNA" */

	if (ret)
		return ret;
	t->if_khz = 0;
	return power_standby(t);
}
