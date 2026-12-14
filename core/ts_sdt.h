/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Estrazione dei nomi dei servizi dalla SDT "actual" (PID 0x0011,
 * table_id 0x42, ETSI EN 300 468 sez. 5.2.3, descrittore 0x48).
 * Codice originale del progetto. Serve solo come verifica end-to-end
 * nel banco di prova: non e' un demultiplexer completo.
 */
#ifndef XBT_TS_SDT_H
#define XBT_TS_SDT_H

#include <stddef.h>
#include <stdint.h>

#define XBT_SDT_MAX_SVC 64

struct xbt_sdt_service {
	uint16_t sid;
	uint8_t type;          /* 0x01 TV, 0x02 radio, 0x16/0x19 TV H.264/HD, 0x1F HEVC ... */
	char provider[64];
	char name[128];
};

struct xbt_sdt {
	uint8_t sec[4096];
	size_t len;            /* byte raccolti */
	int assembling;
	uint16_t tsid, onid;
	int version;           /* -1 = nessuna */
	uint8_t last_section;
	uint8_t seen[256];
	int complete;          /* tutte le sezioni 0..last ricevute */
	unsigned crc_errors;
	int nsvc;
	struct xbt_sdt_service svc[XBT_SDT_MAX_SVC];
};

void xbt_sdt_init(struct xbt_sdt *s);
/* Da chiamare per ogni pacchetto TS da 188 byte (filtra da solo il PID 0x11). */
void xbt_sdt_packet(struct xbt_sdt *s, const uint8_t *pkt);
/* CRC-32/MPEG-2 (poly 0x04C11DB7, init 0xFFFFFFFF, senza riflessione). */
uint32_t xbt_crc32_mpeg(const uint8_t *data, size_t len);

#endif
