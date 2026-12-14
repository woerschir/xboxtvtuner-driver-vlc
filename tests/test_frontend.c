// SPDX-License-Identifier: GPL-2.0-only
/*
 * test_frontend.c - Test di MN88472, TDA18250, analizzatore TS e SHA-256.
 *
 * Un simulatore decodifica i pacchetti I2C del DiB0700 (0x13 scrittura,
 * 0x12 lettura) e mantiene un banco di registri per ogni indirizzo I2C,
 * cosi' le sequenze di lettura-modifica-scrittura sono verificabili.
 * Non simula il comportamento analogico dei chip: verifica solo i byte.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/dib0700.h"
#include "../core/frontend.h"
#include "../core/mn88472.h"
#include "../core/tda18250.h"
#include "../core/ts_stats.h"
#include "../core/sha256.h"
#include "../core/ts_sdt.h"

struct wlog { uint8_t addr, reg, len; uint8_t data[64]; };

struct sim {
	uint8_t regs[128][256];
	uint8_t ptr[128];
	struct wlog w[6000];
	int nw;
	uint8_t fw[4096];       /* dati scritti sulla porta fissa 0x18:0xF6 */
	size_t fw_len;
	unsigned fw_msgs, delays;
	int irq_never;          /* il TDA18250 non segnala mai l'IRQ */
};

static int s_out(void *c, uint8_t req, uint16_t v, uint16_t i, const uint8_t *d, uint16_t l)
{
	struct sim *s = c;
	uint8_t addr, n, k;

	(void)v; (void)i;
	if (req != 0x13 || l < 5)
		return l;   /* GPIO ecc.: ignorati */
	addr = d[1] >> 1;
	n = d[2] & 0x3f;
	s->ptr[addr] = d[4];
	if (n == 1)
		return l;   /* solo puntatore al registro (lettura combinata) */
	if (s->nw < 6000) {
		struct wlog *w = &s->w[s->nw++];
		w->addr = addr; w->reg = d[4]; w->len = (uint8_t)(n - 1);
		memcpy(w->data, d + 5, (size_t)(n - 1));
	}
	if (addr == 0x18 && d[4] == 0xF6) {   /* porta dati firmware senza incremento */
		memcpy(s->fw + s->fw_len, d + 5, (size_t)(n - 1));
		s->fw_len += (size_t)(n - 1);
		s->fw_msgs++;
		return l;
	}
	for (k = 0; k < n - 1; k++)
		s->regs[addr][(uint8_t)(d[4] + k)] = d[5 + k];
	/* TDA18250: un "go" (R2B bit0) completa subito il comando in R2A */
	if (addr == 0x60 && d[4] <= 0x2B && d[4] + n - 2 >= 0x2B && (s->regs[0x60][0x2B] & 1) &&
	    !s->irq_never) {
		uint8_t cmd = s->regs[0x60][0x2A];
		s->regs[0x60][0x08] |= cmd == 0x70 ? 0x82 : cmd == 0x02 ? 0x81 : 0x88;
	}
	if (addr == 0x60 && d[4] == 0x0A)   /* scrittura IRQ3: azzera gli IRQ */
		s->regs[0x60][0x08] = 0;
	return l;
}

static int s_in(void *c, uint8_t req, uint16_t v, uint16_t i, uint8_t *d, uint16_t l)
{
	struct sim *s = c;
	uint8_t addr = (uint8_t)((v & 0xff) >> 1);
	uint16_t k;

	(void)i;
	if (req != 0x12)
		return -5;
	for (k = 0; k < l; k++)
		d[k] = s->regs[addr][(uint8_t)(s->ptr[addr] + k)];
	return l;
}

static int s_bulk(void *c, uint8_t ep, const uint8_t *d, uint32_t l) { (void)c; (void)ep; (void)d; return (int)l; }
static void s_delay(void *c, unsigned ms) { ((struct sim *)c)->delays += ms; }

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

static void setup(struct sim *s, xbt_hal *h)
{
	memset(s, 0, sizeof(*s));
	memset(h, 0, sizeof(*h));
	h->ctx = s; h->ctrl_out = s_out; h->ctrl_in = s_in; h->bulk_out = s_bulk; h->delay_ms = s_delay;
}

/* ultima scrittura a (addr, reg), -1 se assente */
static int last_write(const struct sim *s, uint8_t addr, uint8_t reg)
{
	int i;
	for (i = s->nw - 1; i >= 0; i--)
		if (s->w[i].addr == addr && s->w[i].reg == reg && s->w[i].len == 1)
			return s->w[i].data[0];
	return -1;
}

static int index_of(const struct sim *s, uint8_t addr, uint8_t reg, int val, int from)
{
	int i;
	for (i = from; i < s->nw; i++)
		if (s->w[i].addr == addr && s->w[i].reg == reg && (val < 0 || s->w[i].data[0] == val))
			return i;
	return -1;
}

static void test_mn88472(void)
{
	static struct sim s;
	xbt_hal h;
	struct mn88472 d;
	uint8_t fw[2005];
	size_t i;
	int loaded = 0;
	struct xbt_tune t = { XBT_SYS_DVBT, 482000000, 8000000, XBT_PLP_AUTO, 0, 0 };

	for (i = 0; i < sizeof(fw); i++)
		fw[i] = (uint8_t)(i * 7 + 3);

	/* firmware fermo: 0xF5 bit0 = 1 (misurato 0x21 sull'hardware) */
	setup(&s, &h);
	s.regs[0x18][0xF5] = 0x21;
	mn88472_setup_xbox(&d, &h);
	CHECK(mn88472_init(&d, NULL, 0, &loaded) == XBT_EINVAL, "init senza firmware deve fallire");

	setup(&s, &h);
	s.regs[0x18][0xF5] = 0x21;
	mn88472_setup_xbox(&d, &h);
	CHECK(mn88472_init(&d, fw, sizeof(fw), &loaded) == 0 && loaded && d.active, "init con firmware");
	CHECK(s.fw_len == sizeof(fw) && memcmp(s.fw, fw, sizeof(fw)) == 0, "dati firmware integri");
	CHECK(s.fw_msgs == 96, "2005 byte in blocchi da 21 = 96 messaggi, trovati %u", s.fw_msgs);
	CHECK(s.w[0].addr == 0x1C && s.w[0].reg == 0x05 && s.w[0].data[0] == 0x00, "power on per primo");
	CHECK(index_of(&s, 0x18, 0xF5, 0x03, 0) >= 0 &&
	      index_of(&s, 0x18, 0xF5, 0x03, 0) < index_of(&s, 0x18, 0xF6, -1, 0), "0xF5=03 prima dei dati");
	CHECK(last_write(&s, 0x18, 0xF5) == 0x00, "0xF5=00 dopo il download");
	CHECK(last_write(&s, 0x1C, 0x08) == 0x00 && last_write(&s, 0x18, 0xD9) == 0xE1,
	      "TS parallelo (0x00) e clock fisso (0xE1)");

	/* parita' errata */
	setup(&s, &h);
	s.regs[0x18][0xF5] = 0x01;
	s.regs[0x18][0xF8] = 0x10;
	mn88472_setup_xbox(&d, &h);
	CHECK(mn88472_init(&d, fw, sizeof(fw), &loaded) == XBT_EFORMAT && !d.active, "errore di parita'");

	/* firmware gia' attivo: nessun download */
	setup(&s, &h);
	s.regs[0x18][0xF5] = 0x00;
	mn88472_setup_xbox(&d, &h);
	CHECK(mn88472_init(&d, NULL, 0, &loaded) == 0 && !loaded && s.fw_msgs == 0, "avvio a caldo");

	/* set_frontend DVB-T 8 MHz, IF 4.95 MHz */
	s.nw = 0;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == 0, "set_frontend T");
	{
		/* DIV_ROUND_CLOSEST(4950000 * 2^24, 20500000) = 4051084 = 0x3DD08C */
		CHECK(last_write(&s, 0x1C, 0x10) == 0x3D && last_write(&s, 0x1C, 0x11) == 0xD0 &&
		      last_write(&s, 0x1C, 0x12) == 0x8C, "registri IF NCO");
	}
	CHECK(last_write(&s, 0x1C, 0x03) == 0x02 && last_write(&s, 0x1C, 0x04) == 0x00, "sistema T, banda 8");
	CHECK(last_write(&s, 0x1C, 0x13) == 0x8F && last_write(&s, 0x1C, 0x19) == 0xEE, "coefficienti 8 MHz");
	CHECK(last_write(&s, 0x18, 0x00) == 0xBA && last_write(&s, 0x18, 0x01) == 0x13 &&
	      last_write(&s, 0x18, 0x07) == 0x26, "DVB-T ricerca automatica");
	CHECK(last_write(&s, 0x18, 0xB4) == 0x00 && last_write(&s, 0x18, 0xCD) == 0x1F &&
	      last_write(&s, 0x18, 0xD4) == 0x0A && last_write(&s, 0x18, 0xD6) == 0x48, "AGC T");
	CHECK(s.w[s.nw - 1].addr == 0x1C && s.w[s.nw - 1].reg == 0xF8 && s.w[s.nw - 1].data[0] == 0x9F,
	      "reset FSM per ultimo");
	for (i = 0; i < (size_t)s.nw; i++)
		if (s.w[i].addr == 0x1C)
			CHECK(s.w[i].len == 1, "banco 2: solo scritture singole (reg 0x%02X)", s.w[i].reg);

	/* DVB-T2, PLP automatico, poi PLP esplicito 3 */
	t.delsys = XBT_SYS_DVBT2;
	t.freq_hz = 626000000;
	s.nw = 0;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == 0, "set_frontend T2");
	CHECK(last_write(&s, 0x1C, 0x03) == 0x03, "sistema T2");
	CHECK(last_write(&s, 0x18, 0xB4) == 0xF6 && last_write(&s, 0x18, 0xCD) == 0x01 &&
	      last_write(&s, 0x18, 0xD4) == 0x09 && last_write(&s, 0x18, 0xD6) == 0x46, "AGC T2");
	CHECK(last_write(&s, 0x1C, 0x2B) == 0x13 && last_write(&s, 0x1C, 0x4F) == 0x05 &&
	      last_write(&s, 0x1A, 0xF6) == 0x05, "registri T2");
	CHECK((s.regs[0x1C][0x30] & 0x80) && last_write(&s, 0x1C, 0x32) == 0x00, "PLP automatico (ordinale 0)");
	t.plp_id = 3;
	s.nw = 0;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == 0, "set_frontend T2 PLP 3");
	CHECK(!(s.regs[0x1C][0x30] & 0x80) && last_write(&s, 0x1C, 0x32) == 3, "PLP esplicito");
	t.bw_hz = 1700000;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == XBT_EINVAL, "banda 1.7 MHz rifiutata");

	/* read_status */
	{
		struct xbt_fe_status st;
		s.regs[0x18][0x7F] = 0x09;
		s.regs[0x1C][0x8E] = 0xA0; s.regs[0x1C][0x8F] = 0xC5;
		s.regs[0x18][0x9C] = 0x01; s.regs[0x18][0x9D] = 0x00;
		s.regs[0x18][0xE1] = 0x00; s.regs[0x18][0xE2] = 0x02;
		s.regs[0x18][0xE3] = 0x10; s.regs[0x18][0xE4] = 0x00;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBT, &st) == 0 && (st.status & XBT_FE_HAS_LOCK), "lock T");
		CHECK(st.strength == (0xA000u | 0xC0 | 0x28), "intensita' 0x%X", st.strength);
		CHECK(st.cnr_valid && st.cnr_raw == 0x100, "CNR grezzo");
		/* 10*log10(65536/256)+2 = 26.08 dB */
		CHECK(abs(xbt_cnr_millidb(XBT_SYS_DVBT, 0x100, 0) - 26082) < 2, "CNR %d",
		      xbt_cnr_millidb(XBT_SYS_DVBT, 0x100, 0));
		CHECK(st.per_valid && st.block_errors == 2 && st.block_count == 0x1000, "PER");
		s.regs[0x18][0x7F] = 0x29;   /* errore: falso lock */
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBT, &st) == 0 && st.status == 0, "falso lock T rifiutato");
		s.regs[0x1C][0x92] = 0x0D;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBT2, &st) == 0 && (st.status & XBT_FE_HAS_LOCK), "lock T2");
		s.regs[0x1C][0x92] = 0x0A;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBT2, &st) == 0 && st.status == 0x07, "T2 FEC senza lock");
		s.regs[0x1C][0x92] = 0x4D;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBT2, &st) == 0 && st.status == 0, "T2 P1 give-up");

		/* DVB-C ([THOR]): stato 0x85 senza errore QAM, VQLOCK 0x89 bit0, stadio 0x84 = 8/9 */
		s.regs[0x1A][0x85] = 0x00; s.regs[0x1A][0x89] = 0x01; s.regs[0x1A][0x84] = 0x08;
		s.regs[0x1A][0xA1] = 0x10; s.regs[0x1A][0xA2] = 0x00;   /* segnale 0x1000 */
		s.regs[0x1A][0xA3] = 0x01; s.regs[0x1A][0xA4] = 0x00;   /* rumore  0x0100 */
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBC, &st) == 0 && (st.status & XBT_FE_HAS_LOCK), "lock C");
		CHECK(st.cnr_valid && st.cnr_raw == 0x1000 && st.cnr_noise == 0x100, "CNR C grezzo");
		/* 10*log10(8 * 16) = 21.07 dB */
		CHECK(abs(xbt_fe_cnr_millidb(XBT_SYS_DVBC, &st) - 21072) < 3, "CNR C %d",
		      xbt_fe_cnr_millidb(XBT_SYS_DVBC, &st));
		CHECK(abs(xbt_cnr_millidb_dvbc(1000, 1000) - 9031) < 3, "CNR C 10*log10(8)");
		s.regs[0x1A][0x84] = 0x09;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBC, &st) == 0 && (st.status & XBT_FE_HAS_LOCK), "lock C stadio 9");
		s.regs[0x1A][0x84] = 0x0A;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBC, &st) == 0 && st.status == 0, "C stadio 0x0A non e' lock");
		s.regs[0x1A][0x84] = 0x08; s.regs[0x1A][0x89] = 0x00;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBC, &st) == 0 && st.status == 0, "C senza VQLOCK");
		s.regs[0x1A][0x89] = 0x01; s.regs[0x1A][0x85] = 0x40;
		CHECK(mn88472_read_status(&d, XBT_SYS_DVBC, &st) == 0 && st.status == 0, "C errore QAM");
	}

	/* DVB-C: QAM 256, poi di nuovo automatica */
	t.delsys = XBT_SYS_DVBC;
	t.freq_hz = 306000000;
	t.bw_hz = 0;
	t.symbol_rate = 6900000;
	t.qam = 256;
	s.regs[0x1A][0x00] = 0x30;   /* bit fuori dal campo 0x0f da preservare */
	s.nw = 0;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == 0, "set_frontend C");
	CHECK(last_write(&s, 0x1C, 0x03) == 0x04 && last_write(&s, 0x1C, 0x04) == 0x00, "sistema C, banda 8");
	CHECK(last_write(&s, 0x1C, 0x13) == 0x8F && last_write(&s, 0x1C, 0x19) == 0xEE, "coefficienti 8 MHz (C)");
	CHECK(last_write(&s, 0x18, 0xB4) == 0x00 && last_write(&s, 0x18, 0xCD) == 0x17 &&
	      last_write(&s, 0x18, 0xD4) == 0x09 && last_write(&s, 0x18, 0xD6) == 0x48, "AGC C");
	CHECK(s.regs[0x1A][0x00] == 0x39, "QAM 256 = 0x09 nel campo 0x0f: 0x%02X", s.regs[0x1A][0x00]);
	CHECK(last_write(&s, 0x18, 0x00) == -1 && last_write(&s, 0x1C, 0x2B) == -1, "niente registri T/T2");
	CHECK(s.w[s.nw - 1].addr == 0x1C && s.w[s.nw - 1].reg == 0xF8, "reset FSM per ultimo (C)");
	t.qam = 0;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == 0 && s.regs[0x1A][0x00] == 0x30, "QAM automatica");
	t.symbol_rate = 8000000;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == XBT_EINVAL, "symbol rate 8 Msym rifiutato");
	t.symbol_rate = 6900000;
	t.qam = 48;
	CHECK(mn88472_set_frontend(&d, &t, 4950000) == XBT_EINVAL, "QAM 48 rifiutata");
	t.qam = 0;
	CHECK(xbt_tune_bw_hz(&t) == 7935000, "6.9 Msym -> 7.935 MHz");
	t.symbol_rate = 5000000;
	CHECK(xbt_tune_bw_hz(&t) == 5750000, "5 Msym -> 5.75 MHz");
	t.symbol_rate = 0;
	CHECK(xbt_tune_bw_hz(&t) == 8000000, "symbol rate ignoto -> 8 MHz");
	CHECK(mn88472_sleep(&d) == 0 && last_write(&s, 0x1C, 0x05) == 0x3E && !d.active, "sleep");
}

static void test_tda18250(void)
{
	static struct sim s;
	xbt_hal h;
	struct tda18250 t;

	setup(&s, &h);
	tda18250_setup_xbox(&t, &h);
	s.regs[0x60][0x00] = 0xC7; s.regs[0x60][0x01] = 0x4A; s.regs[0x60][0x02] = 0x21;
	CHECK(tda18250_probe(&t) == 0 && !t.slave, "probe");
	/* standby con loop-through: R25 bits7:6 = 10, R06 bits2:0 = 010, R10 bit7 = 0 */
	CHECK((s.regs[0x60][0x25] & 0xC0) == 0x80 && (s.regs[0x60][0x06] & 7) == 2 &&
	      !(s.regs[0x60][0x10] & 0x80), "standby loop-through");

	s.nw = 0;
	CHECK(tda18250_init(&t) == 0 && t.warm, "init");
	CHECK(s.regs[0x60][0x4D] == 0x69 && s.regs[0x60][0x51] == 0x1B, "registri quarzo 27 MHz");
	CHECK(last_write(&s, 0x60, 0x2A) == 0x02, "ultimo comando = calibrazione");
	CHECK(!(s.regs[0x60][0x0C] & 0x80) && !(s.regs[0x60][0x10] & 0x80), "LNA e loop-through");
	CHECK(s.delays >= 20, "attesa 20 ms dopo l'accensione");

	/* 482 MHz (canale 22), DVB-T 8 MHz. R34 = 0x14 -> lopd 1, scale 4 */
	s.regs[0x60][0x34] = 0x14;
	s.nw = 0;
	CHECK(tda18250_set_params(&t, XBT_SYS_DVBT, 482000000, 8000000) == 0, "set_params");
	CHECK(s.regs[0x60][0x26] == 99, "IF 4950 kHz -> 99, trovato %u", s.regs[0x60][0x26]);
	CHECK(tda18250_get_if_hz(&t) == 4950000, "get_if");
	/* 482000 kHz = 0x075AD0 */
	{
		int i, found = 0;
		for (i = 0; i < s.nw; i++)
			if (s.w[i].addr == 0x60 && s.w[i].reg == 0x27 && s.w[i].len == 3 &&
			    s.w[i].data[0] == 0x07 && s.w[i].data[1] == 0x5A && s.w[i].data[2] == 0xD0)
				found = 1;
		CHECK(found, "frequenza in kHz scritta in un unico messaggio da 0x27");
	}
	/* fvco = 4 * (482000 + 4950) = 1947800 < 6643000 -> rdiv 2, ndiv 0, icp 5 */
	CHECK((s.regs[0x60][0x4F] & 0xE0) == 0x80, "rdiv/ndiv in R4F: 0x%02X", s.regs[0x60][0x4F]);
	CHECK((s.regs[0x60][0x46] & 7) == 5, "charge pump finale");
	CHECK((s.regs[0x60][0x1A] & 3) == 3 && (s.regs[0x60][0x14] & 0x40), "AGCK e AGC23 ripristinati");
	CHECK(s.regs[0x60][0x17] == 0x7C, "AGC3 sopra 320 MHz: 0x%02X", s.regs[0x60][0x17]);
	CHECK((s.regs[0x60][0x0C] & 7) == 4, "AGC1 = 4");

	/* nessuna seconda scrittura dell'IF se invariata */
	s.nw = 0;
	CHECK(tda18250_set_params(&t, XBT_SYS_DVBT2, 626000000, 8000000) == 0, "set_params T2");
	CHECK(last_write(&s, 0x60, 0x26) == -1, "IF non riscritta");

	CHECK(tda18250_set_params(&t, XBT_SYS_DVBT, 900000000, 8000000) == XBT_EINVAL, "fuori gamma");

	/* DVB-C 306 MHz, 6.9 Msym/s -> 7.935 MHz -> tabella DVBC_8 */
	s.nw = 0;
	CHECK(tda18250_set_params(&t, XBT_SYS_DVBC, 306000000, 7935000) == 0, "set_params C");
	CHECK(s.regs[0x60][0x24] == 0x88 && (s.regs[0x60][0x22] & 0x77) == 0x53 &&
	      (s.regs[0x60][0x0D] & 0xF0) == 0x50, "tabella DVBC_8");
	CHECK(s.regs[0x60][0x26] == 99, "IF C 4950 kHz");
	CHECK((s.regs[0x60][0x0C] & 7) == 3, "AGC1 C 8 MHz >= 100 MHz = 3");
	CHECK((s.regs[0x60][0x13] & 0x1F) == 16 && (s.regs[0x60][0x14] & 0x1F) == 18, "AGC2 C < 320 MHz");
	CHECK(s.regs[0x60][0x17] == 0x7C, "AGC3 C = 7/12");
	CHECK((s.regs[0x60][0x16] & 0xF8) == (90 & 0xF8) && (s.regs[0x60][0x16] & 3) == 0, "AGC25 C");
	CHECK((s.regs[0x60][0x20] & 0x06) == 0x04 && (s.regs[0x60][0x0F] & 0x3F) == 0x0C, "S2D e AGC14 C");
	CHECK(last_write(&s, 0x60, 0x5A) == 0x00, "H3H5 = 0");
	/* DVB-C 6 MHz sotto 100 MHz: H3H5 = 0x80, tabella DVBC_6, AGC1 = 6 */
	CHECK(tda18250_set_params(&t, XBT_SYS_DVBC, 90000000, 6000000) == 0, "set_params C 6 MHz");
	CHECK(last_write(&s, 0x60, 0x5A) == 0x80 && s.regs[0x60][0x24] == 0x86 &&
	      (s.regs[0x60][0x0C] & 7) == 6, "C 6 MHz < 100 MHz");

	s.irq_never = 1;
	CHECK(tda18250_set_params(&t, XBT_SYS_DVBT, 482000000, 8000000) == XBT_ETIMEDOUT, "timeout IRQ");
	s.irq_never = 0;

	CHECK(tda18250_sleep(&t) == 0 && t.if_khz == 0, "sleep");

	setup(&s, &h);
	tda18250_setup_xbox(&t, &h);
	s.regs[0x60][0x00] = 0x12;
	CHECK(tda18250_probe(&t) == XBT_ENODEV, "ID sconosciuto");
}

static void put_pkt(uint8_t *p, unsigned pid, unsigned cc, int tei)
{
	memset(p, 0xFF, 188);
	p[0] = 0x47;
	p[1] = (uint8_t)((tei ? 0x80 : 0) | ((pid >> 8) & 0x1F));
	p[2] = (uint8_t)pid;
	p[3] = (uint8_t)(0x10 | (cc & 15));
}

static void test_ts(void)
{
	static struct xbt_ts_stats st;
	static uint8_t buf[188 * 40 + 50];
	size_t i, off;

	/* 3 byte di rumore + 40 pacchetti, consegnati in blocchi da 100 byte */
	memset(buf, 0, 3);
	for (i = 0; i < 40; i++)
		put_pkt(buf + 3 + i * 188, i % 2 ? 0x100 : 0x1FFF, (unsigned)(i / 2), 0);
	xbt_ts_init(&st);
	for (off = 0; off < 3 + 40 * 188; off += 100)
		xbt_ts_feed(&st, buf + off, (3 + 40 * 188 - off) < 100 ? 3 + 40 * 188 - off : 100);
	CHECK(st.packets == 40 && st.skipped_bytes == 3, "pacchetti %llu scartati %llu",
	      (unsigned long long)st.packets, (unsigned long long)st.skipped_bytes);
	CHECK(st.cc_errors == 0 && st.null_packets == 20 && st.pid_count[0x100] == 20, "CC e PID");
	CHECK(xbt_ts_pid_used(&st) == 1, "PID usati");

	/* salto del CC e TEI */
	xbt_ts_init(&st);
	put_pkt(buf, 0x200, 0, 0);
	put_pkt(buf + 188, 0x200, 1, 0);
	put_pkt(buf + 376, 0x200, 5, 0);   /* salto */
	put_pkt(buf + 564, 0x200, 6, 1);   /* TEI */
	put_pkt(buf + 752, 0x200, 6, 0);   /* duplicato ammesso */
	xbt_ts_feed(&st, buf, 188 * 5);
	CHECK(st.cc_errors == 1 && st.tei == 1, "cc %llu tei %llu",
	      (unsigned long long)st.cc_errors, (unsigned long long)st.tei);

	/* perdita di sincronismo */
	xbt_ts_init(&st);
	put_pkt(buf, 0x300, 0, 0);
	put_pkt(buf + 188, 0x300, 1, 0);
	buf[376] = 0x00;
	put_pkt(buf + 377, 0x300, 2, 0);
	put_pkt(buf + 565, 0x300, 3, 0);
	xbt_ts_feed(&st, buf, 753);
	CHECK(st.packets == 4 && st.sync_losses == 1 && st.cc_errors == 0, "risincronizzazione");
}

static void sdt_cb(void *ctx, const uint8_t *p) { xbt_sdt_packet(ctx, p); }

static void test_sdt(void)
{
	/* SDT con 2 servizi, nomi lunghi per forzare la divisione su 2 pacchetti */
	static uint8_t sec[400], ts[188 * 3];
	static struct xbt_sdt sdt;
	static struct xbt_ts_stats st;
	const char *names[2] = { "Rai 1 HD con un nome volutamente lunghissimo per occupare spazio nel pacchetto",
				 "Rai Radio 1 con un altro nome volutamente lunghissimo per occupare ancora spazio" };
	size_t n = 0, i, k;
	uint32_t crc;

	sec[n++] = 0x42; n += 2;                     /* lunghezza dopo */
	sec[n++] = 0x0B; sec[n++] = 0xB8;            /* tsid */
	sec[n++] = 0xC1 | (3 << 1);                  /* versione 3, current */
	sec[n++] = 0; sec[n++] = 0;                  /* sezione 0 di 0 */
	sec[n++] = 0x21; sec[n++] = 0x7C;            /* onid 0x217C (Italia) */
	sec[n++] = 0xFF;
	for (i = 0; i < 2; i++) {
		size_t nl = strlen(names[i]), dl = 2 + 3 + 3 + nl;
		sec[n++] = 0x0D; sec[n++] = (uint8_t)(0x10 + i);
		sec[n++] = 0xFC;
		sec[n++] = (uint8_t)(0x80 | (dl >> 8)); sec[n++] = (uint8_t)dl;
		sec[n++] = 0x48; sec[n++] = (uint8_t)(dl - 2);
		sec[n++] = i ? 0x02 : 0x19;
		sec[n++] = 3; memcpy(sec + n, "RAI", 3); n += 3;
		sec[n++] = (uint8_t)nl; memcpy(sec + n, names[i], nl); n += nl;
	}
	sec[1] = (uint8_t)(0xF0 | ((n + 4 - 3) >> 8));
	sec[2] = (uint8_t)(n + 4 - 3);
	crc = xbt_crc32_mpeg(sec, n);
	for (k = 0; k < 4; k++)
		sec[n++] = (uint8_t)(crc >> (24 - 8 * k));
	CHECK(xbt_crc32_mpeg(sec, n) == 0, "CRC della sezione");
	CHECK(n > 184 && n < 183 + 184, "la sezione deve occupare 2 pacchetti (%u)", (unsigned)n);

	memset(ts, 0xFF, sizeof(ts));
	ts[0] = 0x47; ts[1] = 0x40; ts[2] = 0x11; ts[3] = 0x10; ts[4] = 0x00;   /* PUSI, pointer 0 */
	memcpy(ts + 5, sec, 183);
	ts[188] = 0x47; ts[189] = 0x00; ts[190] = 0x11; ts[191] = 0x11;
	memcpy(ts + 192, sec + 183, n - 183);
	put_pkt(ts + 376, 0x1FFF, 0, 0);

	xbt_ts_init(&st);
	xbt_sdt_init(&sdt);
	st.on_packet = sdt_cb;
	st.cb_ctx = &sdt;
	xbt_ts_feed(&st, ts, 70);
	xbt_ts_feed(&st, ts + 70, sizeof(ts) - 70);
	CHECK(sdt.complete && sdt.nsvc == 2 && sdt.crc_errors == 0, "SDT completa (%d servizi)", sdt.nsvc);
	CHECK(sdt.tsid == 0x0BB8 && sdt.onid == 0x217C, "tsid/onid");
	CHECK(sdt.nsvc == 2 && strcmp(sdt.svc[0].name, names[0]) == 0 && sdt.svc[0].type == 0x19 &&
	      strcmp(sdt.svc[1].provider, "RAI") == 0 && sdt.svc[1].sid == 0x0D11, "nomi dei servizi");
	CHECK(st.cc_errors == 0, "CC SDT");

	/* CRC corrotto */
	xbt_sdt_init(&sdt);
	ts[100] ^= 1;
	for (i = 0; i < 3; i++)
		xbt_sdt_packet(&sdt, ts + 188 * i);
	CHECK(!sdt.complete && sdt.crc_errors == 1, "CRC errato scartato");
}

static void test_sha256(const char *mnfw)
{
	uint8_t d[32];
	static uint8_t big[1000];
	FILE *f;

	xbt_sha256((const uint8_t *)"", 0, d);
	CHECK(xbt_sha256_matches(d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "sha256 vuoto");
	xbt_sha256((const uint8_t *)"abc", 3, d);
	CHECK(xbt_sha256_matches(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256 abc");
	xbt_sha256((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
	CHECK(xbt_sha256_matches(d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "sha256 56 byte");
	memset(big, 'a', sizeof(big));
	xbt_sha256(big, sizeof(big), d);
	CHECK(xbt_sha256_matches(d, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"), "sha256 1000 x 'a'");

	/* file firmware MN88472 (non nel repository): facoltativo */
	if (mnfw && (f = fopen(mnfw, "rb")) != NULL) {
		static uint8_t fw[4096];
		size_t n = fread(fw, 1, sizeof(fw), f);
		fclose(f);
		xbt_sha256(fw, n, d);
		CHECK(n == 2005 && xbt_sha256_matches(d,
		      "7c5f7cd2675d0c69cae61bc4f0a442d9a0f7907fdc16fbd4c2ca34ab6c8cb94e"), "sha256 firmware MN88472");
		printf("  (verificato anche %s)\n", mnfw);
	}
}

int main(int argc, char **argv)
{
	test_mn88472();
	test_tda18250();
	test_ts();
	test_sdt();
	test_sha256(argc > 1 ? argv[1] : NULL);
	if (fails) {
		printf("%d test FALLITI\n", fails);
		return 1;
	}
	printf("Tutti i test del front-end superati\n");
	return 0;
}
