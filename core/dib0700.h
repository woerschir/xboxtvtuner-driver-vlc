/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * dib0700.h - Comandi del bridge USB DiBcom DiB0700 usati dallo
 * Xbox One Digital TV Tuner (045E:02D5).
 *
 * Il protocollo e' ricostruito dal driver Linux:
 *   drivers/media/usb/dvb-usb/dib0700_core.c, dib0700.h, dib07x0.h
 *   (Copyright (C) 2005-6 DiBcom, SA; Patrick Boettcher) - GPL-2.0-only.
 * Vedi docs USB_PROTOCOL.md per i dettagli e i riferimenti riga per riga.
 */
#ifndef XBT_DIB0700_H
#define XBT_DIB0700_H

#include "xbt_hal.h"

/* Codici richiesta (dib0700.h) */
#define DIB0700_REQ_SET_USB_XFER_LEN  0x00
#define DIB0700_REQ_JUMPRAM           0x08
#define DIB0700_REQ_SET_GPIO          0x0C
#define DIB0700_REQ_ENABLE_VIDEO      0x0F
#define DIB0700_REQ_NEW_I2C_READ      0x12
#define DIB0700_REQ_NEW_I2C_WRITE     0x13
#define DIB0700_REQ_GET_VERSION       0x15

/* Endpoint (misurati in Fase 0, coerenti con Linux) */
#define DIB0700_EP_FW_OUT             0x01
#define DIB0700_EP_TS_IN              0x82

/* GPIO (valori di enum dib07x0_gpios) */
#define DIB0700_GPIO6                 8   /* alimentazione front-end */
#define DIB0700_GPIO10                15  /* reset demodulatore */
#define DIB0700_GPIO_IN               0
#define DIB0700_GPIO_OUT              1

#define DIB0700_FW_START_ADDR         0x70000000u
#define DIB0700_I2C_MAX_LEN           63  /* lunghezza codificata su 6 bit */

struct dib0700_version {
	uint32_t hw;
	uint32_t rom;
	uint32_t ram;   /* usata come "fw_version" dal driver Linux */
	uint32_t type;
};

/* I2C */
#define XBT_I2C_RD 0x0001
struct xbt_i2c_msg {
	uint8_t addr;      /* indirizzo a 7 bit */
	uint16_t flags;    /* XBT_I2C_RD per lettura */
	uint16_t len;
	uint8_t *buf;
};

int dib0700_get_version(const xbt_hal *hal, struct dib0700_version *ver);
int dib0700_set_gpio(const xbt_hal *hal, uint8_t gpio, uint8_t dir, uint8_t val);
int dib0700_jumpram(const xbt_hal *hal, uint32_t address);
int dib0700_set_usb_xfer_len(const xbt_hal *hal, uint16_t nb_ts_packets);
int dib0700_enable_video(const xbt_hal *hal, int on);

/* Transazione I2C con l'API "nuova" (firmware >= 1.20), bus frontend. */
int dib0700_i2c_xfer(const xbt_hal *hal, struct xbt_i2c_msg *msgs, int num);

/* Utility registro a 8 bit (indirizzo registro a 8 bit). */
int xbt_i2c_read_regs(const xbt_hal *hal, uint8_t addr, uint8_t reg,
		      uint8_t *val, uint16_t count);
int xbt_i2c_write_reg(const xbt_hal *hal, uint8_t addr, uint8_t reg, uint8_t val);
/*
 * Scrittura sequenziale {reg, val[0..count-1]} in un unico messaggio I2C,
 * come regmap_bulk_write()/regmap_noinc_write() su bus I2C (count <= 62).
 */
int xbt_i2c_write_regs(const xbt_hal *hal, uint8_t addr, uint8_t reg,
		       const uint8_t *val, uint16_t count);
/*
 * Lettura-modifica-scrittura come regmap_write_bits() (scrive sempre) o
 * regmap_update_bits() (scrive solo se il valore cambia): force = 1 / 0.
 */
int xbt_i2c_update_bits(const xbt_hal *hal, uint8_t addr, uint8_t reg,
			uint8_t mask, uint8_t val, int force);

/* Sequenza GPIO di xbox_one_attach(): alimentazione FE + reset demod. */
int xbt_xbox_power_on_reset(const xbt_hal *hal);

#endif /* XBT_DIB0700_H */
