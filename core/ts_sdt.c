// SPDX-License-Identifier: GPL-2.0-only
#include <string.h>
#include "ts_sdt.h"

uint32_t xbt_crc32_mpeg(const uint8_t *data, size_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= (uint32_t)data[i] << 24;
		for (b = 0; b < 8; b++)
			crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
	}
	return crc;
}

void xbt_sdt_init(struct xbt_sdt *s)
{
	memset(s, 0, sizeof(*s));
	s->version = -1;
}

/* Testo DVB (EN 300 468 allegato A) ridotto ad ASCII stampabile. */
static void dvb_text(char *out, size_t outsz, const uint8_t *p, size_t n)
{
	size_t i = 0, o = 0;

	if (n && p[0] < 0x20) {   /* selettore della tabella caratteri */
		i = p[0] == 0x10 ? 3 : p[0] == 0x1F ? 2 : 1;
	}
	for (; i < n && o + 1 < outsz; i++) {
		uint8_t c = p[i];
		if (c >= 0x80 && c <= 0x9F)   /* codici di controllo (enfasi, a capo) */
			continue;
		out[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
	}
	while (o && out[o - 1] == ' ')
		o--;
	out[o] = 0;
}

static struct xbt_sdt_service *find_svc(struct xbt_sdt *s, uint16_t sid)
{
	int i;

	for (i = 0; i < s->nsvc; i++)
		if (s->svc[i].sid == sid)
			return &s->svc[i];
	if (s->nsvc >= XBT_SDT_MAX_SVC)
		return NULL;
	memset(&s->svc[s->nsvc], 0, sizeof(s->svc[0]));
	s->svc[s->nsvc].sid = sid;
	return &s->svc[s->nsvc++];
}

static void section(struct xbt_sdt *s, const uint8_t *p, size_t n)
{
	size_t pos, end, dend;
	int version, i;

	if (n < 15 || p[0] != 0x42)
		return;
	if (xbt_crc32_mpeg(p, n) != 0) {
		s->crc_errors++;
		return;
	}
	if (!(p[5] & 0x01))          /* current_next_indicator */
		return;
	version = (p[5] >> 1) & 0x1F;
	if (version != s->version) { /* nuova versione: azzera solo i risultati */
		memset(s->seen, 0, sizeof(s->seen));
		s->nsvc = 0;
		s->complete = 0;
		s->version = version;
		s->tsid = (uint16_t)(p[3] << 8 | p[4]);
	}
	s->onid = (uint16_t)(p[8] << 8 | p[9]);
	s->last_section = p[7];
	s->seen[p[6]] = 1;

	end = n - 4;                 /* escluso il CRC */
	for (pos = 11; pos + 5 <= end; pos = dend) {
		uint16_t sid = (uint16_t)(p[pos] << 8 | p[pos + 1]);
		size_t dlen = (size_t)((p[pos + 3] & 0x0F) << 8 | p[pos + 4]);
		size_t d = pos + 5;
		struct xbt_sdt_service *sv = find_svc(s, sid);

		dend = d + dlen;
		if (dend > end)
			break;
		while (sv && d + 2 <= dend) {
			uint8_t tag = p[d], l = p[d + 1];
			if (d + 2 + l > dend)
				break;
			if (tag == 0x48 && l >= 3) {
				const uint8_t *q = p + d + 2;
				uint8_t pl = q[1];
				sv->type = q[0];
				if (2u + pl + 1 <= l) {
					uint8_t nl = q[2 + pl];
					dvb_text(sv->provider, sizeof(sv->provider), q + 2, pl);
					if (3u + pl + nl <= l)
						dvb_text(sv->name, sizeof(sv->name), q + 3 + pl, nl);
				}
			}
			d += 2u + l;
		}
	}
	s->complete = 1;
	for (i = 0; i <= s->last_section; i++)
		if (!s->seen[i])
			s->complete = 0;
}

/* Accoda byte alla sezione in costruzione; la chiude quando e' completa. */
static size_t feed(struct xbt_sdt *s, const uint8_t *p, size_t n)
{
	size_t used = 0, need;

	while (used < n) {
		if (s->len < 3) {
			s->sec[s->len++] = p[used++];
			continue;
		}
		need = 3u + (size_t)((s->sec[1] & 0x0F) << 8 | s->sec[2]);
		if (need > sizeof(s->sec)) {
			s->assembling = 0;
			return n;
		}
		if (s->len < need) {
			size_t k = need - s->len < n - used ? need - s->len : n - used;
			memcpy(s->sec + s->len, p + used, k);
			s->len += k;
			used += k;
		}
		if (s->len == need) {
			section(s, s->sec, need);
			s->len = 0;
			s->assembling = 0;
			return used;
		}
	}
	return used;
}

void xbt_sdt_packet(struct xbt_sdt *s, const uint8_t *pkt)
{
	unsigned pid = ((unsigned)(pkt[1] & 0x1F) << 8) | pkt[2];
	unsigned afc = (pkt[3] >> 4) & 3;
	size_t off = 4, n;
	const uint8_t *p;

	if (pid != 0x11 || (pkt[1] & 0x80) || !(afc & 1))
		return;
	if (afc & 2)
		off += 1u + pkt[4];
	if (off >= 188)
		return;
	p = pkt + off;
	n = 188 - off;

	if (pkt[1] & 0x40) {         /* payload_unit_start: pointer_field */
		size_t ptr = p[0];
		if (1 + ptr > n)
			return;
		if (s->assembling)
			feed(s, p + 1, ptr);
		p += 1 + ptr;
		n -= 1 + ptr;
		s->assembling = 0;
		s->len = 0;
		/* una o piu' sezioni nuove; 0xFF = riempimento */
		while (n && p[0] != 0xFF) {
			size_t u;
			s->assembling = 1;
			s->len = 0;
			u = feed(s, p, n);
			p += u;
			n -= u;
		}
	} else if (s->assembling) {
		feed(s, p, n);
	}
}
