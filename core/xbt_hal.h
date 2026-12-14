/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * xbt_hal.h - Interfaccia di trasporto (HAL) per il nucleo portabile.
 *
 * Il nucleo (core/) non usa nessuna API di sistema operativo: tutto passa da
 * questa tabella di funzioni. Implementazioni previste:
 *   - tools/xbtprobe/hal_winusb.c  (user mode, WinUSB)   <- Fase 1
 *   - driver kernel (WDM o KMDF)                         <- Fase 3
 *   - tests/mock HAL                                     <- test unitari
 */
#ifndef XBT_HAL_H
#define XBT_HAL_H

#include <stddef.h>
#include <stdint.h>

/* Codici di errore (negativi). 0 = successo. */
#define XBT_OK          0
#define XBT_EIO        (-5)   /* errore di trasferimento */
#define XBT_EINVAL     (-22)  /* parametro non valido */
#define XBT_ESHORT     (-61)  /* trasferimento piu' corto del previsto */
#define XBT_ENODEV     (-19)  /* chip/dispositivo non riconosciuto */
#define XBT_EFORMAT    (-84)  /* file firmware non valido */
#define XBT_ETIMEDOUT  (-110) /* il chip non ha segnalato il completamento */

typedef struct xbt_hal {
	void *ctx;
	/*
	 * Richieste vendor su EP0 (recipient = device).
	 * Restituiscono il numero di byte trasferiti (>= 0) o un errore negativo.
	 */
	int (*ctrl_out)(void *ctx, uint8_t request, uint16_t value,
			uint16_t index, const uint8_t *data, uint16_t len);
	int (*ctrl_in)(void *ctx, uint8_t request, uint16_t value,
		       uint16_t index, uint8_t *data, uint16_t len);
	/* Scrittura bulk OUT. Restituisce i byte scritti o un errore negativo. */
	int (*bulk_out)(void *ctx, uint8_t endpoint, const uint8_t *data,
			uint32_t len);
	/* Attesa di almeno 'ms' millisecondi. */
	void (*delay_ms)(void *ctx, unsigned int ms);
	/* Log in stile printf (puo' essere NULL). */
	void (*log)(void *ctx, const char *fmt, ...);
} xbt_hal;

#define XBT_LOG(hal, ...) \
	do { if ((hal)->log) (hal)->log((hal)->ctx, __VA_ARGS__); } while (0)

const char *xbt_strerror(int err);

#endif /* XBT_HAL_H */
