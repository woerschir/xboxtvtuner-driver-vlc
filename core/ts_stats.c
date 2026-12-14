// SPDX-License-Identifier: GPL-2.0-only
#include <string.h>
#include "ts_stats.h"

void xbt_ts_init(struct xbt_ts_stats *s)
{
	memset(s, 0, sizeof(*s));
	memset(s->last_cc, 0xFF, sizeof(s->last_cc));
}

static void packet(struct xbt_ts_stats *s, const uint8_t *p)
{
	unsigned pid = ((unsigned)(p[1] & 0x1F) << 8) | p[2];
	unsigned afc = (p[3] >> 4) & 0x03;
	uint8_t cc = p[3] & 0x0F;

	s->packets++;
	s->pid_count[pid]++;
	if (s->on_packet)
		s->on_packet(s->cb_ctx, p);
	if (p[1] & 0x80) {
		s->tei++;
		return;   /* intestazione inaffidabile: non controllare il CC */
	}
	if (pid == 0x1FFF) {
		s->null_packets++;
		return;
	}
	/* discontinuity_indicator: il CC puo' saltare legittimamente */
	if ((afc & 0x02) && p[4] > 0 && (p[5] & 0x80)) {
		s->last_cc[pid] = cc;
		return;
	}
	if (s->last_cc[pid] != 0xFF) {
		if (afc & 0x01) {   /* con payload: CC incrementa */
			if (cc == s->last_cc[pid]) {
				if (s->dup_ok[pid]) {
					s->dup_ok[pid] = 0;   /* un duplicato e' ammesso */
					return;
				}
				s->cc_errors++;
			} else if (cc != ((s->last_cc[pid] + 1) & 0x0F)) {
				s->cc_errors++;
			}
		} else if (cc != s->last_cc[pid]) {   /* solo adaptation: CC invariato */
			s->cc_errors++;
		}
	}
	s->dup_ok[pid] = 1;
	s->last_cc[pid] = cc;
}

void xbt_ts_feed(struct xbt_ts_stats *s, const uint8_t *data, size_t len)
{
	size_t i = 0, need;

	s->bytes += len;
	/* completa un pacchetto spezzato tra due blocchi */
	if (s->carry_len) {
		need = XBT_TS_PACKET - s->carry_len;
		if (len < need) {
			memcpy(s->carry + s->carry_len, data, len);
			s->carry_len += len;
			return;
		}
		memcpy(s->carry + s->carry_len, data, need);
		s->carry_len = 0;
		packet(s, s->carry);
		i = need;
	}

	while (i < len) {
		if (data[i] != 0x47) {
			if (s->synced) {
				s->sync_losses++;
				s->synced = 0;
			}
			s->skipped_bytes++;
			i++;
			continue;
		}
		if (!s->synced) {
			/* aggancio: serve un secondo 0x47 a +188 (se disponibile) */
			if (i + XBT_TS_PACKET < len && data[i + XBT_TS_PACKET] != 0x47) {
				s->skipped_bytes++;
				i++;
				continue;
			}
			s->synced = 1;
		}
		if (len - i < XBT_TS_PACKET) {
			memcpy(s->carry, data + i, len - i);
			s->carry_len = len - i;
			return;
		}
		packet(s, data + i);
		i += XBT_TS_PACKET;
	}
}

unsigned xbt_ts_pid_used(const struct xbt_ts_stats *s)
{
	unsigned pid, n = 0;

	for (pid = 0; pid < 0x1FFF; pid++)
		if (s->pid_count[pid])
			n++;
	return n;
}
