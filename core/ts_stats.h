/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Analisi di un flusso MPEG-TS (ISO/IEC 13818-1) ricevuto a blocchi di
 * lunghezza arbitraria, come lo fornisce l'EP 0x82 del DiB0700 (Linux lo
 * passa a dvb_dmx_swfilter(), che si risincronizza sul byte 0x47).
 * Codice originale del progetto, non derivato da Linux.
 */
#ifndef XBT_TS_STATS_H
#define XBT_TS_STATS_H

#include <stddef.h>
#include <stdint.h>

#define XBT_TS_PACKET 188
#define XBT_TS_NPID   8192

struct xbt_ts_stats {
	uint64_t bytes;          /* byte ricevuti */
	uint64_t packets;        /* pacchetti sincronizzati */
	uint64_t skipped_bytes;  /* byte scartati per cercare il sincronismo */
	uint64_t sync_losses;    /* perdite di sincronismo dopo l'aggancio */
	uint64_t tei;            /* transport_error_indicator = 1 */
	uint64_t cc_errors;      /* discontinuita' del continuity_counter */
	uint64_t null_packets;   /* PID 0x1FFF */
	uint32_t pid_count[XBT_TS_NPID];
	uint8_t last_cc[XBT_TS_NPID];   /* 0xFF = mai visto */
	uint8_t dup_ok[XBT_TS_NPID];    /* un duplicato consentito */

	/* facoltativa: chiamata per ogni pacchetto sincronizzato */
	void (*on_packet)(void *ctx, const uint8_t *pkt);
	void *cb_ctx;

	/* stato interno */
	uint8_t carry[XBT_TS_PACKET];
	size_t carry_len;
	int synced;
};

/* Azzera tutto, callback compresa (impostarla dopo l'init). */
void xbt_ts_init(struct xbt_ts_stats *s);
void xbt_ts_feed(struct xbt_ts_stats *s, const uint8_t *data, size_t len);
/* Numero di PID diversi visti (escluso 0x1FFF). */
unsigned xbt_ts_pid_used(const struct xbt_ts_stats *s);

#endif
