// SPDX-License-Identifier: GPL-2.0-only
/*
 * chipid.c - Identificazione dei chip del front-end.
 * Derivato da mn88472_probe() (mn88472.c, (C) 2013 Antti Palosaari,
 * GPL-2.0-or-later) e tda18250_probe() (tda18250.c, (C) 2017 Olli Salonen,
 * GPL-2.0-or-later).
 */
#include "dib0700.h"
#include "chipid.h"

int mn88472_identify(const xbt_hal *hal, uint8_t *chip_id)
{
	int ret = xbt_i2c_read_regs(hal, MN88472_I2C_BANK2, 0xFF, chip_id, 1);

	if (ret)
		return ret;
	return *chip_id == MN88472_CHIP_ID ? XBT_OK : XBT_ENODEV;
}

int mn88472_enter_sleep(const xbt_hal *hal)
{
	return xbt_i2c_write_reg(hal, MN88472_I2C_BANK2, 0x05, 0x3E);
}

int tda18250_identify(const xbt_hal *hal, struct tda18250_id *id)
{
	int ret = xbt_i2c_read_regs(hal, TDA18250_I2C_ADDR, 0x00, id->raw, 3);

	if (ret)
		return ret;
	switch (id->raw[0]) {
	case 0xC7: id->is_slave = 0; break;
	case 0x47: id->is_slave = 1; break;
	default:   return XBT_ENODEV;
	}
	if (id->raw[1] != 0x4A)
		return XBT_ENODEV;
	switch (id->raw[2]) {
	case 0x20: id->variant = 'A'; break;
	case 0x21: id->variant = 'B'; break;
	default:   return XBT_ENODEV;
	}
	return XBT_OK;
}
