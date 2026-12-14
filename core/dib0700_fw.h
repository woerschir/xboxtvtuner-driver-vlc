/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * dib0700_fw.h - Parser e download del firmware del bridge DiB0700
 * (file "dvb-usb-dib0700-1.20.fw", formato a record binari "hexline").
 *
 * Derivato da dvb_usb_get_hexline() (dvb-usb-firmware.c) e
 * dib0700_download_firmware() (dib0700_core.c) del kernel Linux.
 */
#ifndef XBT_DIB0700_FW_H
#define XBT_DIB0700_FW_H

#include "xbt_hal.h"

#define DIB0700_FW_NAME          "dvb-usb-dib0700-1.20.fw"
#define DIB0700_FW_EXPECTED_SIZE 33768u

struct dib0700_fw_record {
	uint8_t len;
	uint32_t addr;      /* come in Linux: per il tipo 0x04 include i 16 bit alti */
	uint8_t type;
	uint8_t data[255];
	uint8_t chk;
};

/*
 * Legge il record successivo.
 * Ritorna 1 = record letto, 0 = fine file, <0 = errore (XBT_EFORMAT).
 * Riproduce la condizione di Linux: (pos + len + 4) >= size -> errore.
 */
int dib0700_fw_next(const uint8_t *fw, size_t size, size_t *pos,
		    struct dib0700_fw_record *rec);

/* Verifica il checksum del record (somma dei byte su disco == 0 mod 256). */
int dib0700_fw_record_checksum_ok(const uint8_t *fw, size_t pos_of_record);

/* Costruisce il pacchetto bulk come dib0700_download_firmware(). Ritorna la lunghezza. */
size_t dib0700_fw_packet(const struct dib0700_fw_record *rec, uint8_t out[260]);

/* Valida l'intero file (formato + checksum). Ritorna il numero di record o <0. */
int dib0700_fw_validate(const uint8_t *fw, size_t size);

/* Download completo: tutti i record su EP 0x01, JUMPRAM 0x70000000, attesa 500 ms. */
int dib0700_fw_download(const xbt_hal *hal, const uint8_t *fw, size_t size);

#endif
