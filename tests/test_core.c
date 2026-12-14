// SPDX-License-Identifier: GPL-2.0-only
/*
 * test_core.c - Test unitari del nucleo con un HAL simulato.
 * Verifica che i byte inviati coincidano con quelli prodotti dal driver
 * Linux (vettori attesi documentati in USB_PROTOCOL.md).
 *
 * Uso: make test   (opzionale: percorso del firmware come argomento)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/dib0700.h"
#include "../core/dib0700_fw.h"
#include "../core/chipid.h"

struct xfer {
	char kind;          /* 'O' ctrl out, 'I' ctrl in, 'B' bulk out */
	uint8_t req;
	uint16_t value, index, len;
	uint8_t data[300];
};

struct mock {
	struct xfer log[4000];
	int n;
	/* risposte per ctrl_in, consumate in ordine */
	uint8_t in_data[16][64];
	int in_len[16];
	int in_n, in_pos;
	unsigned delays;
};

static int m_out(void *c, uint8_t r, uint16_t v, uint16_t i, const uint8_t *d, uint16_t l)
{
	struct mock *m = c; struct xfer *x = &m->log[m->n++];
	x->kind = 'O'; x->req = r; x->value = v; x->index = i; x->len = l; memcpy(x->data, d, l);
	return l;
}
static int m_in(void *c, uint8_t r, uint16_t v, uint16_t i, uint8_t *d, uint16_t l)
{
	struct mock *m = c; struct xfer *x = &m->log[m->n++];
	int n;
	x->kind = 'I'; x->req = r; x->value = v; x->index = i; x->len = l;
	if (m->in_pos >= m->in_n) return -5;
	n = m->in_len[m->in_pos];
	memcpy(d, m->in_data[m->in_pos], (size_t)n);
	m->in_pos++;
	return n;
}
static int m_bulk(void *c, uint8_t ep, const uint8_t *d, uint32_t l)
{
	struct mock *m = c; struct xfer *x = &m->log[m->n++];
	x->kind = 'B'; x->req = ep; x->len = (uint16_t)l; memcpy(x->data, d, l);
	return (int)l;
}
static void m_delay(void *c, unsigned ms) { ((struct mock *)c)->delays += ms; }

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void expect(const struct xfer *x, char kind, uint8_t req, uint16_t value, uint16_t index,
		   const uint8_t *data, uint16_t len, const char *what)
{
	CHECK(x->kind == kind, "%s: tipo %c atteso %c", what, x->kind, kind);
	CHECK(x->req == req, "%s: req 0x%02X attesa 0x%02X", what, x->req, req);
	CHECK(x->value == value, "%s: wValue 0x%04X atteso 0x%04X", what, x->value, value);
	CHECK(x->index == index, "%s: wIndex 0x%04X atteso 0x%04X", what, x->index, index);
	CHECK(x->len == len, "%s: len %u attesa %u", what, x->len, len);
	if (data && kind != 'I')
		CHECK(memcmp(x->data, data, len) == 0, "%s: payload diverso", what);
}

static void setup(struct mock *m, xbt_hal *h)
{
	memset(m, 0, sizeof(*m));
	memset(h, 0, sizeof(*h));
	h->ctx = m; h->ctrl_out = m_out; h->ctrl_in = m_in; h->bulk_out = m_bulk; h->delay_ms = m_delay;
}

int main(int argc, char **argv)
{
	static struct mock m;
	xbt_hal h;
	const char *fwpath = argc > 1 ? argv[1] : "firmware/dvb-usb-dib0700-1.20.fw";

	/* GPIO: { 0x0C, gpio, (dir<<7)|(val<<6) } */
	setup(&m, &h);
	CHECK(xbt_xbox_power_on_reset(&h) == 0, "power_on_reset");
	{
		static const uint8_t g[5][3] = { {0x0C,8,0x80}, {0x0C,8,0xC0}, {0x0C,15,0xC0}, {0x0C,15,0x80}, {0x0C,15,0xC0} };
		int i;
		CHECK(m.n == 5, "5 comandi GPIO, trovati %d", m.n);
		for (i = 0; i < 5; i++) expect(&m.log[i], 'O', 0x0C, 0, 0, g[i], 3, "gpio");
		CHECK(m.delays == 150, "ritardi GPIO %u ms", m.delays);
	}

	/* I2C read MN88472 0x1C reg 0xFF -> write {13,38,81,10,FF} poi IN 0x12 wValue C138 wIndex 0010 */
	setup(&m, &h);
	m.in_data[0][0] = 0x02; m.in_len[0] = 1; m.in_n = 1;
	{
		uint8_t id = 0;
		static const uint8_t w[] = { 0x13, 0x38, 0x81, 0x10, 0xFF };
		CHECK(mn88472_identify(&h, &id) == 0 && id == 0x02, "mn88472_identify");
		expect(&m.log[0], 'O', 0x13, 0, 0, w, 5, "i2c write reg");
		expect(&m.log[1], 'I', 0x12, 0xC138, 0x0010, NULL, 1, "i2c read");
	}
	/* I2C write MN88472 0x1C reg 05 = 3E -> {13,38,C2,10,05,3E} */
	setup(&m, &h);
	{
		static const uint8_t w[] = { 0x13, 0x38, 0xC2, 0x10, 0x05, 0x3E };
		CHECK(mn88472_enter_sleep(&h) == 0, "sleep");
		expect(&m.log[0], 'O', 0x13, 0, 0, w, 6, "i2c write");
	}
	/* TDA18250 ID: 0x60 -> addr byte 0xC0; read 3 -> wValue C3C0 */
	setup(&m, &h);
	m.in_data[0][0] = 0xC7; m.in_data[0][1] = 0x4A; m.in_data[0][2] = 0x21; m.in_len[0] = 3; m.in_n = 1;
	{
		struct tda18250_id id;
		static const uint8_t w[] = { 0x13, 0xC0, 0x81, 0x10, 0x00 };
		CHECK(tda18250_identify(&h, &id) == 0 && id.variant == 'B' && !id.is_slave, "tda18250_identify");
		expect(&m.log[0], 'O', 0x13, 0, 0, w, 5, "tda write");
		expect(&m.log[1], 'I', 0x12, 0xC3C0, 0x0010, NULL, 3, "tda read");
	}
	/* Lettura corta -> errore */
	setup(&m, &h);
	m.in_len[0] = 0; m.in_n = 1;
	{ uint8_t v; CHECK(xbt_i2c_read_regs(&h, 0x18, 0xF5, &v, 1) == XBT_ESHORT, "lettura corta"); }

	/* ENABLE_VIDEO, XFER_LEN, GET_VERSION */
	setup(&m, &h);
	{
		static const uint8_t on[] = { 0x0F, 0x10, 0x01, 0x00 }, off[] = { 0x0F, 0, 0, 0 }, xl[] = { 0x00, 0x00, 21 };
		struct dib0700_version v;
		dib0700_enable_video(&h, 1); dib0700_enable_video(&h, 0); dib0700_set_usb_xfer_len(&h, 21);
		expect(&m.log[0], 'O', 0x0F, 0, 0, on, 4, "video on");
		expect(&m.log[1], 'O', 0x0F, 0, 0, off, 4, "video off");
		expect(&m.log[2], 'O', 0x00, 0, 0, xl, 3, "xfer len");
		m.in_n = 1; m.in_len[0] = 16; m.in_data[0][8] = 0x00; m.in_data[0][9] = 0x01; m.in_data[0][10] = 0x02; m.in_data[0][11] = 0x01;
		CHECK(dib0700_get_version(&h, &v) == 0 && v.ram == 0x00010201, "get_version");
		expect(&m.log[3], 'I', 0x15, 0, 0, NULL, 16, "get_version");
	}

	/* Firmware */
	{
		FILE *f = fopen(fwpath, "rb");
		if (!f) {
			printf("SKIP firmware: %s non trovato\n", fwpath);
		} else {
			static uint8_t fw[65536];
			size_t sz = fread(fw, 1, sizeof(fw), f);
			int n;
			fclose(f);
			CHECK(sz == DIB0700_FW_EXPECTED_SIZE, "dimensione %zu", sz);
			n = dib0700_fw_validate(fw, sz);
			CHECK(n == 1610, "record validi: %d", n);
			setup(&m, &h);
			CHECK(dib0700_fw_download(&h, fw, sz) == 0, "download");
			CHECK(m.n == 1611, "pacchetti bulk %d (attesi 1610 + JUMPRAM)", m.n);
			{
				static const uint8_t first[] = { 0x02, 0x00, 0x00, 0x04, 0x70, 0x00, 0x8A };
				static const uint8_t last[] = { 0x00, 0x00, 0x00, 0x01, 0xFF };
				static const uint8_t jr[] = { 0x08, 0, 0, 0, 0x70, 0, 0, 0 };
				expect(&m.log[0], 'B', 0x01, 0, 0, first, 7, "primo record");
				expect(&m.log[1609], 'B', 0x01, 0, 0, last, 5, "ultimo record");
				expect(&m.log[1610], 'B', 0x01, 0, 0, jr, 8, "jumpram");
				/* record dati: indirizzo big-endian nel pacchetto */
				CHECK(m.log[1].data[1] == fw[7 + 2] && m.log[1].data[2] == fw[7 + 1], "ordine byte indirizzo");
			}
			CHECK(m.delays == 500, "attesa dopo jumpram %u", m.delays);
			/* file troncato -> errore */
			CHECK(dib0700_fw_validate(fw, sz - 3) < 0, "file troncato non rilevato");
		}
	}

	printf(fails ? "\n%d TEST FALLITI\n" : "\nTutti i test superati\n", fails);
	return fails ? 1 : 0;
}
