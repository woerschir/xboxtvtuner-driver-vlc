// SPDX-License-Identifier: GPL-2.0-only
/*
 * dib0700.c - Comandi del bridge DiB0700 (vedi dib0700.h).
 *
 * Logica derivata da drivers/media/usb/dvb-usb/dib0700_core.c (Linux,
 * Copyright (C) 2005-6 DiBcom, SA) e da xbox_one_attach() in
 * dib0700_devices.c. Rispetto all'upstream, come nel fork thor2002ro,
 * ogni trasferimento corto e' trattato come errore.
 */
#include <string.h>
#include "dib0700.h"

const char *xbt_strerror(int err)
{
	switch (err) {
	case XBT_OK:      return "ok";
	case XBT_EIO:     return "errore di trasferimento USB";
	case XBT_EINVAL:  return "parametro non valido";
	case XBT_ESHORT:  return "trasferimento incompleto";
	case XBT_ENODEV:  return "chip non riconosciuto";
	case XBT_EFORMAT: return "file firmware non valido";
	case XBT_ETIMEDOUT: return "timeout del chip";
	default:          return "errore sconosciuto";
	}
}

/* dib0700_ctrl_wr(): bRequest = tx[0], wValue = wIndex = 0, data = tx intero */
static int ctrl_wr(const xbt_hal *hal, const uint8_t *tx, uint16_t len)
{
	int ret = hal->ctrl_out(hal->ctx, tx[0], 0, 0, tx, len);

	if (ret < 0)
		return ret;
	return ret == len ? XBT_OK : XBT_ESHORT;
}

static uint32_t be32(const uint8_t *b)
{
	return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
	       ((uint32_t)b[2] << 8) | b[3];
}

int dib0700_get_version(const xbt_hal *hal, struct dib0700_version *ver)
{
	uint8_t buf[16];
	int ret = hal->ctrl_in(hal->ctx, DIB0700_REQ_GET_VERSION, 0, 0, buf, 16);

	if (ret < 0)
		return ret;
	if (ret != 16)
		return XBT_ESHORT;
	ver->hw = be32(&buf[0]);
	ver->rom = be32(&buf[4]);
	ver->ram = be32(&buf[8]);
	ver->type = be32(&buf[12]);
	return XBT_OK;
}

int dib0700_set_gpio(const xbt_hal *hal, uint8_t gpio, uint8_t dir, uint8_t val)
{
	uint8_t tx[3];

	tx[0] = DIB0700_REQ_SET_GPIO;
	tx[1] = gpio;
	tx[2] = (uint8_t)(((dir & 0x01) << 7) | ((val & 0x01) << 6));
	return ctrl_wr(hal, tx, 3);
}

int dib0700_jumpram(const xbt_hal *hal, uint32_t address)
{
	uint8_t buf[8] = { DIB0700_REQ_JUMPRAM, 0, 0, 0,
			   (uint8_t)(address >> 24), (uint8_t)(address >> 16),
			   (uint8_t)(address >> 8), (uint8_t)address };
	int ret = hal->bulk_out(hal->ctx, DIB0700_EP_FW_OUT, buf, 8);

	if (ret < 0)
		return ret;
	return ret == 8 ? XBT_OK : XBT_ESHORT;
}

int dib0700_set_usb_xfer_len(const xbt_hal *hal, uint16_t nb_ts_packets)
{
	uint8_t tx[3] = { DIB0700_REQ_SET_USB_XFER_LEN,
			  (uint8_t)(nb_ts_packets >> 8), (uint8_t)nb_ts_packets };

	return ctrl_wr(hal, tx, 3);
}

/*
 * dib0700_streaming_ctrl() per lo Xbox: disable_streaming_master_mode = 1 e
 * endpoint 0x82 (non 2 o 3), quindi canale = adap->id = 0 -> bit0.
 * ON = 0F 10 01 00, OFF = 0F 00 00 00.
 */
int dib0700_enable_video(const xbt_hal *hal, int on)
{
	uint8_t tx[4] = { DIB0700_REQ_ENABLE_VIDEO,
			  (uint8_t)(on ? 0x10 : 0x00),
			  (uint8_t)(on ? 0x01 : 0x00), 0x00 };

	return ctrl_wr(hal, tx, 4);
}

/* dib0700_i2c_xfer_new(): bus_mode = 1 (frontend), gen_mode = 0 (master) */
int dib0700_i2c_xfer(const xbt_hal *hal, struct xbt_i2c_msg *msgs, int num)
{
	const uint8_t bus_byte = (0 << 6) | (1 << 4); /* 0x10 */
	uint8_t buf[4 + DIB0700_I2C_MAX_LEN];
	int i, ret;

	for (i = 0; i < num; i++) {
		struct xbt_i2c_msg *m = &msgs[i];
		uint8_t en_start = 1; /* primo messaggio o repeated start */
		uint8_t en_stop = (i == num - 1) ? 1 : 0;
		uint8_t ctl;

		if (m->len == 0 || m->len > DIB0700_I2C_MAX_LEN)
			return XBT_EINVAL;
		ctl = (uint8_t)((en_start << 7) | (en_stop << 6) | (m->len & 0x3F));

		if (m->flags & XBT_I2C_RD) {
			uint16_t value = (uint16_t)((ctl << 8) | (uint8_t)(m->addr << 1));

			ret = hal->ctrl_in(hal->ctx, DIB0700_REQ_NEW_I2C_READ,
					   value, bus_byte, m->buf, m->len);
			if (ret < 0)
				return ret;
			if (ret != m->len)
				return XBT_ESHORT;
		} else {
			buf[0] = DIB0700_REQ_NEW_I2C_WRITE;
			buf[1] = (uint8_t)(m->addr << 1);
			buf[2] = ctl;
			buf[3] = bus_byte;
			memcpy(&buf[4], m->buf, m->len);
			ret = hal->ctrl_out(hal->ctx, DIB0700_REQ_NEW_I2C_WRITE,
					    0, 0, buf, (uint16_t)(m->len + 4));
			if (ret < 0)
				return ret;
			if (ret != m->len + 4)
				return XBT_ESHORT;
		}
	}
	return XBT_OK;
}

int xbt_i2c_read_regs(const xbt_hal *hal, uint8_t addr, uint8_t reg,
		      uint8_t *val, uint16_t count)
{
	struct xbt_i2c_msg msgs[2] = {
		{ addr, 0, 1, &reg },
		{ addr, XBT_I2C_RD, count, val },
	};

	return dib0700_i2c_xfer(hal, msgs, 2);
}

int xbt_i2c_write_reg(const xbt_hal *hal, uint8_t addr, uint8_t reg, uint8_t val)
{
	uint8_t b[2] = { reg, val };
	struct xbt_i2c_msg msg = { addr, 0, 2, b };

	return dib0700_i2c_xfer(hal, &msg, 1);
}

int xbt_i2c_write_regs(const xbt_hal *hal, uint8_t addr, uint8_t reg,
		       const uint8_t *val, uint16_t count)
{
	uint8_t b[DIB0700_I2C_MAX_LEN];
	struct xbt_i2c_msg msg = { addr, 0, 0, b };

	if (count == 0 || count + 1u > sizeof(b) || !val)
		return XBT_EINVAL;
	b[0] = reg;
	memcpy(&b[1], val, count);
	msg.len = (uint16_t)(count + 1u);
	return dib0700_i2c_xfer(hal, &msg, 1);
}

int xbt_i2c_update_bits(const xbt_hal *hal, uint8_t addr, uint8_t reg,
			uint8_t mask, uint8_t val, int force)
{
	uint8_t old, nv;
	int ret;

	ret = xbt_i2c_read_regs(hal, addr, reg, &old, 1);
	if (ret)
		return ret;
	nv = (uint8_t)((old & ~mask) | (val & mask));
	if (!force && nv == old)
		return XBT_OK;
	return xbt_i2c_write_reg(hal, addr, reg, nv);
}

int xbt_xbox_power_on_reset(const xbt_hal *hal)
{
	/* Sequenza identica a xbox_one_attach() (dib0700_devices.c). */
	static const struct { uint8_t gpio, val; } seq[] = {
		{ DIB0700_GPIO6, 0 }, { DIB0700_GPIO6, 1 },                         /* fe power enable */
		{ DIB0700_GPIO10, 1 }, { DIB0700_GPIO10, 0 }, { DIB0700_GPIO10, 1 }, /* demod reset */
	};
	size_t i;
	int ret;

	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		ret = dib0700_set_gpio(hal, seq[i].gpio, DIB0700_GPIO_OUT, seq[i].val);
		if (ret)
			return ret;
		hal->delay_ms(hal->ctx, 30);
	}
	return XBT_OK;
}
