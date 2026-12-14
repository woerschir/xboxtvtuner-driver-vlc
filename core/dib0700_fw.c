// SPDX-License-Identifier: GPL-2.0-only
/*
 * dib0700_fw.c - vedi dib0700_fw.h.
 * Derivato da dvb_usb_get_hexline() e dib0700_download_firmware() (Linux).
 */
#include <string.h>
#include "dib0700.h"
#include "dib0700_fw.h"

int dib0700_fw_next(const uint8_t *fw, size_t size, size_t *pos,
		    struct dib0700_fw_record *rec)
{
	const uint8_t *b;
	size_t data_offs = 4;

	if (*pos >= size)
		return 0;
	b = &fw[*pos];
	memset(rec, 0, sizeof(*rec));
	rec->len = b[0];
	if ((*pos + rec->len + 4) >= size)
		return XBT_EFORMAT;
	rec->addr = (uint32_t)b[1] | ((uint32_t)b[2] << 8);
	rec->type = b[3];
	if (rec->type == 0x04) {
		if (rec->len != 2)
			return XBT_EFORMAT;
		rec->addr |= ((uint32_t)b[4] << 24) | ((uint32_t)b[5] << 16);
	}
	memcpy(rec->data, &b[data_offs], rec->len);
	rec->chk = b[rec->len + data_offs];
	*pos += (size_t)rec->len + 5;
	return 1;
}

int dib0700_fw_record_checksum_ok(const uint8_t *fw, size_t pos)
{
	unsigned int sum = 0;
	size_t i, n = (size_t)fw[pos] + 5;

	for (i = 0; i < n; i++)
		sum += fw[pos + i];
	return (sum & 0xFF) == 0;
}

size_t dib0700_fw_packet(const struct dib0700_fw_record *rec, uint8_t out[260])
{
	out[0] = rec->len;
	out[1] = (uint8_t)((rec->addr >> 8) & 0xFF); /* NB: ordine invertito rispetto al file */
	out[2] = (uint8_t)(rec->addr & 0xFF);
	out[3] = rec->type;
	memcpy(&out[4], rec->data, rec->len);
	out[4 + rec->len] = rec->chk;
	return (size_t)rec->len + 5;
}

int dib0700_fw_validate(const uint8_t *fw, size_t size)
{
	struct dib0700_fw_record rec;
	size_t pos = 0, start;
	int n = 0, ret, saw_eof = 0;

	for (;;) {
		start = pos;
		ret = dib0700_fw_next(fw, size, &pos, &rec);
		if (ret < 0)
			return ret;
		if (ret == 0)
			break;
		if (!dib0700_fw_record_checksum_ok(fw, start))
			return XBT_EFORMAT;
		if (rec.type == 0x01)
			saw_eof = 1;
		n++;
	}
	return saw_eof ? n : XBT_EFORMAT;
}

int dib0700_fw_download(const xbt_hal *hal, const uint8_t *fw, size_t size)
{
	struct dib0700_fw_record rec;
	uint8_t pkt[260];
	size_t pos = 0, len;
	int ret, n = 0;

	while ((ret = dib0700_fw_next(fw, size, &pos, &rec)) > 0) {
		len = dib0700_fw_packet(&rec, pkt);
		ret = hal->bulk_out(hal->ctx, DIB0700_EP_FW_OUT, pkt, (uint32_t)len);
		if (ret < 0) {
			XBT_LOG(hal, "firmware: errore al record %d (offset %u): %d\n",
				n, (unsigned)pos, ret);
			return ret;
		}
		if ((size_t)ret != len)
			return XBT_ESHORT;
		n++;
	}
	if (ret < 0)
		return ret;
	XBT_LOG(hal, "firmware: inviati %d record, avvio a 0x%08X\n", n,
		DIB0700_FW_START_ADDR);
	ret = dib0700_jumpram(hal, DIB0700_FW_START_ADDR);
	if (ret)
		return ret;
	hal->delay_ms(hal->ctx, 500);
	return XBT_OK;
}
