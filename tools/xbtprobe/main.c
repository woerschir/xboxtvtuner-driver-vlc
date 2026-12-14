// SPDX-License-Identifier: GPL-2.0-only
/*
 * xbtprobe - Banco di prova in user mode (WinUSB) per lo
 * Xbox One Digital TV Tuner (Microsoft, USB 045E:02D5).
 *
 * Comandi:
 *   xbtprobe                      menu interattivo (doppio clic)
 *   xbtprobe probe                avvio completo del dispositivo, senza sintonia
 *   xbtprobe scan [auto|t|t2]     scansione UHF canali 21-48 (8 MHz)
 *   xbtprobe tune <MHz> [auto|t|t2] [secondi] [plp]
 *   xbtprobe record <MHz> [auto|t|t2] [secondi] [file.ts] [plp]
 *
 * File nella cartella dell'eseguibile:
 *   dvb-usb-dib0700-1.20.fw    firmware del bridge (incluso, licenza ISC)
 *   dvb-demod-mn88472-02.fw    firmware del demodulatore (NON incluso: da procurarsi)
 *   xbtprobe-log.txt           log dell'ultima esecuzione
 *
 * Sequenza: fedele al driver Linux (vedi LINUX_DRIVER_ANALYSIS.md e core/).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winusb.h>
#include "hal_winusb.h"
#include "../../core/dib0700.h"
#include "../../core/dib0700_fw.h"
#include "../../core/chipid.h"
#include "../../core/frontend.h"
#include "../../core/mn88472.h"
#include "../../core/tda18250.h"
#include "../../core/ts_stats.h"
#include "../../core/ts_sdt.h"
#include "../../core/sha256.h"

#define XBTPROBE_VERSION "0.2.1"

/* Buffer di lettura: multiplo di 3584 (dimensione Linux per fw < 1.20.1) e di 512. */
#define STREAM_BUFSIZE  (3584u * 8u)
#define STREAM_NBUFS    16

/* Attese massime per l'aggancio (ms). Linux: min_delay_ms = 1000 per tentativo. */
#define LOCK_TIMEOUT_T   2500
#define LOCK_TIMEOUT_T2  4000

static struct winusb_dev g_dev;
static xbt_hal g_hal;
static struct mn88472 g_demod;
static struct tda18250 g_tuner;
static struct xbt_frontend g_fe;
static char g_dir[MAX_PATH];
static volatile LONG g_stop;
static int g_fe_on;

#define LOG(...)  winusb_log(&g_dev, __VA_ARGS__)
#define LOGF(...) winusb_logfile(&g_dev, __VA_ARGS__)

/* Firmware del demodulatore riconosciuti (non ridistribuiti). */
static const struct {
	size_t size;
	const char *sha256;
	const char *desc;
} known_demod_fw[] = {
	{ 2005, "7c5f7cd2675d0c69cae61bc4f0a442d9a0f7907fdc16fbd4c2ca34ab6c8cb94e",
	  "Palosaari \"latest\" (driver 151102), anche in Armbian e [THOR]" },
	{ 2012, "7be4b8304b5fbf5330b7565b82a7bbc16c46850278782c639643056c2e9c6196",
	  "variante del repository LibreELEC dvb-firmware (non ancora provata)" },
};

/* ------------------------------------------------------------------ util */

static void exe_dir(char *out, size_t n)
{
	char *p;
	DWORD len = GetModuleFileNameA(NULL, out, (DWORD)n);

	if (len == 0 || len >= n) {
		strcpy(out, ".");
		return;
	}
	p = strrchr(out, '\\');
	if (p)
		*p = 0;
}

static int started_from_explorer(void)
{
	DWORD pids[4];
	return GetConsoleProcessList(pids, 4) <= 1;
}

static uint8_t *load_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long sz;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 1024 * 1024) {
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)sz);
	if (buf && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*size = (size_t)sz;
	return buf;
}

static void hex32(const uint8_t d[32], char out[65])
{
	static const char h[] = "0123456789abcdef";
	int i;
	for (i = 0; i < 32; i++) {
		out[2 * i] = h[d[i] >> 4];
		out[2 * i + 1] = h[d[i] & 15];
	}
	out[64] = 0;
}

static BOOL WINAPI on_ctrl_c(DWORD type)
{
	if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
		InterlockedExchange(&g_stop, 1);
		return TRUE;
	}
	return FALSE;
}

static const char *sys_name(enum xbt_delsys d)
{
	return d == XBT_SYS_DVBT2 ? "DVB-T2" : "DVB-T";
}

static void read_line(char *buf, size_t n)
{
	if (!fgets(buf, (int)n, stdin))
		buf[0] = 0;
	buf[strcspn(buf, "\r\n")] = 0;
}

/* ------------------------------------------------------- avvio dispositivo */

static int open_device(void)
{
	DWORD werr;
	int rc = winusb_open(&g_dev, 0x045E, 0x02D5, &werr);

	if (rc == -1) {
		LOG("\nERRORE: dispositivo 045E:02D5 non trovato (Win32 %lu).\n"
		    "Il tuner e' collegato? E' associato a WinUSB? (vedi README.md)\n",
		    (unsigned long)werr);
		return -1;
	}
	if (rc == -2) {
		LOG("\nERRORE: dispositivo trovato ma non apribile con WinUSB (Win32 %lu).\n"
		    "Percorso: %s\n"
		    "Il driver associato non e' WinUSB, oppure un altro programma lo sta usando.\n",
		    (unsigned long)werr, g_dev.path);
		return -1;
	}
	LOG("Dispositivo aperto: %s\n", g_dev.path);
	winusb_make_hal(&g_dev, &g_hal);
	return 0;
}

/* Passi 1-2: GET_VERSION e, se freddo, firmware del bridge. */
static int bridge_up(void)
{
	struct dib0700_version ver;
	char path[MAX_PATH + 64];
	uint8_t *fw;
	size_t sz = 0;
	int ret, n;

	LOG("\n[1] Bridge DiB0700\n");
	ret = dib0700_get_version(&g_hal, &ver);
	if (ret == 0) {
		LOG("    firmware gia' in esecuzione: ram(fw)=0x%08X\n", ver.ram);
		return 0;
	}
	LOG("    a freddo (atteso): carico il firmware\n");
	snprintf(path, sizeof(path), "%s\\%s", g_dir, DIB0700_FW_NAME);
	fw = load_file(path, &sz);
	if (!fw) {
		LOG("    ERRORE: impossibile leggere '%s'\n", path);
		return -1;
	}
	n = dib0700_fw_validate(fw, sz);
	if (n < 0) {
		LOG("    ERRORE: file firmware non valido (%d)\n", n);
		free(fw);
		return -1;
	}
	ret = dib0700_fw_download(&g_hal, fw, sz);
	free(fw);
	if (ret) {
		LOG("    ERRORE download: %d (%s)\n", ret, xbt_strerror(ret));
		return -1;
	}
	ret = dib0700_get_version(&g_hal, &ver);
	if (ret) {
		LOG("    ERRORE: GET_VERSION dopo il firmware: %d (%s)\n", ret, xbt_strerror(ret));
		return -1;
	}
	LOG("    firmware avviato (%d record): hw=0x%08X rom=0x%08X ram(fw)=0x%08X\n",
	    n, ver.hw, ver.rom, ver.ram);
	if (ver.ram >= 0x10201)
		LOG("    NOTA: fw >= 1.20.1, Linux userebbe SET_USB_XFER_LEN (non usato qui)\n");
	return 0;
}

static uint8_t *load_demod_fw(size_t *sz)
{
	char path[MAX_PATH + 64], hex[65];
	uint8_t d[32], *fw;
	size_t i;

	snprintf(path, sizeof(path), "%s\\%s", g_dir, MN88472_FW_NAME);
	fw = load_file(path, sz);
	if (!fw) {
		LOG("    ERRORE: manca '%s'.\n"
		    "    Il firmware del demodulatore non e' incluso (licenza non chiara).\n"
		    "    Copiarlo nella cartella di xbtprobe.exe con il nome %s\n"
		    "    (vedi README.md, sezione \"Firmware del demodulatore\").\n",
		    path, MN88472_FW_NAME);
		return NULL;
	}
	xbt_sha256(fw, *sz, d);
	hex32(d, hex);
	LOG("    %s: %u byte, SHA-256 %s\n", MN88472_FW_NAME, (unsigned)*sz, hex);
	for (i = 0; i < sizeof(known_demod_fw) / sizeof(known_demod_fw[0]); i++) {
		if (*sz == known_demod_fw[i].size && xbt_sha256_matches(d, known_demod_fw[i].sha256)) {
			LOG("    riconosciuto: %s\n", known_demod_fw[i].desc);
			return fw;
		}
	}
	LOG("    ERRORE: firmware non riconosciuto (hash diverso dalle versioni note).\n"
	    "    Per sicurezza non viene caricato.\n");
	free(fw);
	return NULL;
}

/*
 * Avvio completo come xbox_one_attach() + dvb_frontend_init():
 * GPIO, identificazione, poi init demod (firmware) e init tuner.
 */
static int device_up(void)
{
	struct tda18250_id tid;
	uint8_t id = 0, *fw;
	size_t fwsz = 0;
	int ret, loaded = 0;

	if (open_device())
		return -1;
	if (bridge_up())
		return -1;

	LOG("\n[2] GPIO: alimentazione front-end e reset demodulatore\n");
	ret = xbt_xbox_power_on_reset(&g_hal);
	if (ret) {
		LOG("    ERRORE: %d (%s)\n", ret, xbt_strerror(ret));
		return -1;
	}
	LOG("    ok\n");

	LOG("\n[3] Identificazione chip\n");
	ret = mn88472_identify(&g_hal, &id);
	LOG("    MN88472: chip id 0x%02X %s\n", id, ret ? xbt_strerror(ret) : "ok");
	if (ret)
		return -1;
	memset(&tid, 0, sizeof(tid));
	ret = tda18250_identify(&g_hal, &tid);
	LOG("    TDA18250: ID %02X %02X %02X %s\n", tid.raw[0], tid.raw[1], tid.raw[2],
	    ret ? xbt_strerror(ret) : "ok");
	if (ret)
		return -1;

	/* mn88472_probe() scrive 0x1C:0x05=0x3E; tda18250_probe() mette il tuner in standby */
	mn88472_setup_xbox(&g_demod, &g_hal);
	tda18250_setup_xbox(&g_tuner, &g_hal);
	g_fe.hal = &g_hal;
	g_fe.demod = &g_demod;
	g_fe.tuner = &g_tuner;
	if ((ret = mn88472_enter_sleep(&g_hal)) || (ret = tda18250_probe(&g_tuner))) {
		LOG("    ERRORE probe: %d (%s)\n", ret, xbt_strerror(ret));
		return -1;
	}
	g_fe_on = 1;   /* da qui in poi, all'uscita: standby di tuner e demod */

	LOG("\n[4] Firmware del demodulatore\n");
	fw = load_demod_fw(&fwsz);
	if (!fw)
		return -1;

	LOG("\n[5] Inizializzazione front-end (demodulatore, poi tuner)\n");
	ret = xbt_fe_init(&g_fe, fw, fwsz, &loaded);
	free(fw);
	if (ret)
		return -1;
	LOG("    MN88472: %s, TS parallelo, clock fisso\n",
	    loaded ? "firmware caricato e verificato (parita' ok)" : "firmware gia' attivo");
	LOG("    TDA18250: calibrazione completata\n");
	return 0;
}

static void device_down(void)
{
	if (g_dev.usb) {
		if (g_fe_on) {
			int ret = xbt_fe_sleep(&g_fe);
			LOG("\nFront-end in standby: %s\n", ret ? xbt_strerror(ret) : "ok");
			g_fe_on = 0;
		}
		winusb_close(&g_dev);
	}
}

/* ------------------------------------------------------- sintonia e stato */

static void format_status(const struct xbt_fe_status *st, enum xbt_delsys d, char *out, size_t n)
{
	char cnr[32] = "-", sig[32] = "-", per[48] = "-";

	if (st->strength_valid)
		snprintf(sig, sizeof(sig), "%3u%%", (unsigned)(st->strength * 100u / 65535u));
	if (st->cnr_valid) {
		int m = xbt_cnr_millidb(d, st->cnr_raw, st->cnr_miso);
		snprintf(cnr, sizeof(cnr), "%d.%d dB%s", m / 1000, (m % 1000) / 100,
			 d == XBT_SYS_DVBT2 && st->cnr_miso ? " MISO" : "");
	}
	if (st->per_valid)
		snprintf(per, sizeof(per), "%u/%u", st->block_errors, st->block_count);
	snprintf(out, n, "%s stadio=0x%02X segnale=%s CNR=%s pacchetti errati=%s",
		 (st->status & XBT_FE_HAS_LOCK) ? "AGGANCIATO" :
		 (st->status & XBT_FE_HAS_VITERBI) ? "fec       " :
		 (st->status & XBT_FE_HAS_SIGNAL) ? "segnale   " : "nessuno   ",
		 st->raw_stage, sig, cnr, per);
}

/* Sintonizza e attende l'aggancio. Ritorna 1 agganciato, 0 no, -1 errore. */
static int tune_wait(uint32_t freq_hz, enum xbt_delsys d, uint32_t plp,
		     DWORD timeout_ms, struct xbt_fe_status *st, DWORD *lock_ms)
{
	struct xbt_tune t;
	ULONGLONG t0;
	int ret;

	memset(&t, 0, sizeof(t));
	t.delsys = d;
	t.freq_hz = freq_hz;
	t.bw_hz = 8000000;
	t.plp_id = plp;
	ret = xbt_fe_tune(&g_fe, &t);
	if (ret)
		return -1;
	t0 = GetTickCount64();
	for (;;) {
		ret = xbt_fe_read_status(&g_fe, d, st);
		if (ret)
			return -1;
		if (st->status & XBT_FE_HAS_LOCK) {
			*lock_ms = (DWORD)(GetTickCount64() - t0);
			return 1;
		}
		if (GetTickCount64() - t0 >= timeout_ms || g_stop)
			return 0;
		Sleep(100);
	}
}

/* Prova i sistemi richiesti ("auto" = T poi T2). */
static int tune_any(uint32_t freq_hz, int mode, uint32_t plp, enum xbt_delsys *found,
		    struct xbt_fe_status *st, DWORD *lock_ms)
{
	static const enum xbt_delsys order[2] = { XBT_SYS_DVBT, XBT_SYS_DVBT2 };
	int i, r;

	for (i = 0; i < 2; i++) {
		if (mode && mode != (int)order[i])
			continue;
		r = tune_wait(freq_hz, order[i], plp,
			      order[i] == XBT_SYS_DVBT ? LOCK_TIMEOUT_T : LOCK_TIMEOUT_T2, st, lock_ms);
		if (r != 0) {
			*found = order[i];
			return r;
		}
	}
	return 0;
}

/* ------------------------------------------------------------- streaming */

struct capture {
	struct xbt_ts_stats ts;
	struct xbt_sdt sdt;
	FILE *out;
	uint64_t written;
	int write_error;
};

static void cap_packet(void *ctx, const uint8_t *p)
{
	struct capture *c = ctx;
	xbt_sdt_packet(&c->sdt, p);
}

static int stream_open(struct winusb_stream *s)
{
	DWORD e;
	int ret = dib0700_enable_video(&g_hal, 1);

	if (ret) {
		LOG("    ERRORE ENABLE_VIDEO ON: %d (%s)\n", ret, xbt_strerror(ret));
		return -1;
	}
	e = winusb_stream_start(s, &g_dev, DIB0700_EP_TS_IN, STREAM_BUFSIZE, STREAM_NBUFS);
	if (e) {
		LOG("    ERRORE avvio lettura EP 0x82: Win32 %lu\n", (unsigned long)e);
		dib0700_enable_video(&g_hal, 0);
		return -1;
	}
	return 0;
}

static void stream_close(struct winusb_stream *s)
{
	winusb_stream_stop(s);
	dib0700_enable_video(&g_hal, 0);
}

/*
 * Legge per 'ms' millisecondi (o fino a SDT completa se stop_on_sdt).
 * Se show_progress, stampa una riga al secondo con lo stato del demod.
 */
static int capture_run(struct capture *c, DWORD ms, int stop_on_sdt, int show_progress,
		       enum xbt_delsys d)
{
	struct winusb_stream s;
	const UCHAR *data;
	ULONG len;
	DWORD err;
	ULONGLONG t0, last;
	uint64_t last_bytes = 0;
	int r, no_data = 0;

	if (stream_open(&s))
		return -1;
	t0 = last = GetTickCount64();
	for (;;) {
		r = winusb_stream_next(&s, 1000, &data, &len, &err);
		if (r < 0) {
			LOG("    ERRORE lettura EP 0x82: Win32 %lu\n", (unsigned long)err);
			break;
		}
		if (r == 0) {
			if (++no_data >= 3) {
				LOG("    NESSUN DATO dall'EP 0x82 per 3 secondi\n");
				break;
			}
		} else {
			no_data = 0;
			xbt_ts_feed(&c->ts, data, len);
			if (c->out && len) {
				if (fwrite(data, 1, len, c->out) != len)
					c->write_error = 1;
				c->written += len;
			}
		}
		if (show_progress && GetTickCount64() - last >= 1000) {
			struct xbt_fe_status st;
			char line[160] = "";
			ULONGLONG now = GetTickCount64();
			double mbit = (double)(c->ts.bytes - last_bytes) * 8.0 / 1e6 /
				      ((double)(now - last) / 1000.0);

			if (xbt_fe_read_status(&g_fe, d, &st) == 0)
				format_status(&st, d, line, sizeof(line));
			LOG("    %3us %6.2f Mbit/s  %8.1f MB  CC err %-6llu %s\n",
			    (unsigned)((now - t0) / 1000), mbit, (double)c->ts.bytes / 1048576.0,
			    (unsigned long long)c->ts.cc_errors, line);
			last = now;
			last_bytes = c->ts.bytes;
		}
		if (g_stop || c->write_error || GetTickCount64() - t0 >= ms ||
		    (stop_on_sdt && c->sdt.complete && GetTickCount64() - t0 >= 2000))
			break;
	}
	stream_close(&s);
	return 0;
}

static void print_ts_summary(const struct capture *c, DWORD ms)
{
	double sec = ms / 1000.0;

	LOG("    dati: %.2f MB in %.1f s (%.2f Mbit/s), %llu pacchetti, %u PID\n",
	    (double)c->ts.bytes / 1048576.0, sec, sec > 0 ? (double)c->ts.bytes * 8.0 / 1e6 / sec : 0.0,
	    (unsigned long long)c->ts.packets, xbt_ts_pid_used(&c->ts));
	LOG("    integrita': sincronismi persi %llu, byte scartati %llu, TEI %llu, errori CC %llu\n",
	    (unsigned long long)c->ts.sync_losses, (unsigned long long)c->ts.skipped_bytes,
	    (unsigned long long)c->ts.tei, (unsigned long long)c->ts.cc_errors);
}

static void print_services(const struct capture *c)
{
	int i;

	if (!c->sdt.nsvc) {
		LOG("    servizi: SDT non ricevuta%s\n", c->sdt.crc_errors ? " (errori CRC)" : "");
		return;
	}
	LOG("    servizi (SDT, TSID %u, ONID 0x%04X%s):\n", c->sdt.tsid, c->sdt.onid,
	    c->sdt.complete ? "" : ", incompleta");
	for (i = 0; i < c->sdt.nsvc; i++) {
		const struct xbt_sdt_service *v = &c->sdt.svc[i];
		const char *k = v->type == 0x02 || v->type == 0x0A ? "radio" :
				v->type == 0x01 || v->type == 0x16 || v->type == 0x19 ||
				v->type == 0x1F || v->type == 0x11 ? "TV" : "altro";
		LOG("      %5u  %-6s %-28s (%s)\n", v->sid, k, v->name[0] ? v->name : "?",
		    v->provider[0] ? v->provider : "-");
	}
}

/* ---------------------------------------------------------------- comandi */

static int parse_mode(const char *s)
{
	if (!s || !*s || !_stricmp(s, "auto"))
		return 0;
	if (!_stricmp(s, "t2"))
		return XBT_SYS_DVBT2;
	if (!_stricmp(s, "t"))
		return XBT_SYS_DVBT;
	return -1;
}

static int cmd_probe(void)
{
	return device_up() ? 1 : 0;
}

struct scan_hit {
	int ch;
	uint32_t mhz;
	enum xbt_delsys d;
	DWORD lock_ms;
	int cnr_mdb;
	unsigned sig;
	double mbit;
	int nsvc;
	char first[40];
};

static int cmd_scan(int mode)
{
	static struct capture cap;
	struct scan_hit hits[28];
	int nh = 0, ch, i;
	ULONGLONG t_start;

	if (device_up())
		return 1;
	LOG("\n[6] Scansione UHF canali 21-48 (8 MHz), sistema: %s\n",
	    mode == 0 ? "DVB-T poi DVB-T2" : sys_name((enum xbt_delsys)mode));
	LOG("    (circa 3 minuti; Ctrl+C per interrompere)\n");
	t_start = GetTickCount64();
	for (ch = 21; ch <= 48 && !g_stop; ch++) {
		uint32_t mhz = 306u + 8u * (uint32_t)ch;
		struct xbt_fe_status st;
		enum xbt_delsys d = XBT_SYS_DVBT;
		DWORD lock_ms = 0;
		char line[160];
		int r;

		LOG("  ch %2d %3u MHz: ", ch, mhz);
		r = tune_any(mhz * 1000000u, mode, XBT_PLP_AUTO, &d, &st, &lock_ms);
		if (r < 0) {
			LOG("ERRORE di sintonia\n");
			continue;
		}
		if (r == 0) {
			LOG("nessun segnale\n");
			continue;
		}
		format_status(&st, d, line, sizeof(line));
		LOG("%s in %lu ms  %s (CNR grezzo 0x%04X)\n", sys_name(d), (unsigned long)lock_ms, line,
		    (unsigned)st.cnr_raw);

		xbt_ts_init(&cap.ts);
		xbt_sdt_init(&cap.sdt);
		cap.ts.on_packet = cap_packet;
		cap.ts.cb_ctx = &cap;
		cap.out = NULL;
		{
			ULONGLONG t0 = GetTickCount64();
			DWORD el;
			capture_run(&cap, 6000, 1, 0, d);
			el = (DWORD)(GetTickCount64() - t0);
			print_ts_summary(&cap, el);
			/*
			 * Statistiche rilette dopo >= 2 s di aggancio: subito dopo il lock il
			 * monitor CNR DVB-T vale spesso 0xFFFF (-> 2.0 dB) e i contatori
			 * pacchetti non sono ancora validi (misurato con xbtprobe 0.2.0).
			 */
			if (xbt_fe_read_status(&g_fe, d, &st) == 0) {
				format_status(&st, d, line, sizeof(line));
				LOG("    dopo %lu ms: %s (CNR grezzo 0x%04X)\n", (unsigned long)el, line,
				    (unsigned)st.cnr_raw);
			}
			if (nh < 28) {
				struct scan_hit *h = &hits[nh++];
				h->ch = ch;
				h->mhz = mhz;
				h->d = d;
				h->lock_ms = lock_ms;
				h->cnr_mdb = st.cnr_valid ? xbt_cnr_millidb(d, st.cnr_raw, st.cnr_miso) : -1;
				h->sig = st.strength_valid ? st.strength * 100u / 65535u : 0;
				h->mbit = el ? (double)cap.ts.bytes * 8.0 / 1e6 / (el / 1000.0) : 0.0;
				h->nsvc = cap.sdt.nsvc;
				snprintf(h->first, sizeof(h->first), "%s",
					 cap.sdt.nsvc ? cap.sdt.svc[0].name : "-");
			}
		}
		print_services(&cap);
	}
	LOG("\n===== Riepilogo scansione (%u s) =====\n",
	    (unsigned)((GetTickCount64() - t_start) / 1000));
	if (!nh)
		LOG("  Nessun multiplex agganciato. Controllare l'antenna.\n");
	for (i = 0; i < nh; i++)
		LOG("  ch %2d %3u MHz %-6s CNR %5.1f dB  segnale %3u%%  %5.2f Mbit/s  %2d servizi  es. %s\n",
		    hits[i].ch, hits[i].mhz, sys_name(hits[i].d),
		    hits[i].cnr_mdb >= 0 ? hits[i].cnr_mdb / 1000.0 : 0.0, hits[i].sig, hits[i].mbit,
		    hits[i].nsvc, hits[i].first);
	return nh ? 0 : 1;
}

static int cmd_tune(uint32_t mhz, int mode, unsigned seconds, uint32_t plp)
{
	struct xbt_fe_status st;
	enum xbt_delsys d = XBT_SYS_DVBT;
	DWORD lock_ms = 0;
	ULONGLONG t0;
	char line[160];
	int r;

	if (device_up())
		return 1;
	LOG("\n[6] Sintonia %u MHz (%s)\n", mhz, mode ? sys_name((enum xbt_delsys)mode) : "auto");
	r = tune_any(mhz * 1000000u, mode, plp, &d, &st, &lock_ms);
	if (r < 0)
		return 1;
	if (r == 0) {
		LOG("    nessun aggancio\n");
		d = mode ? (enum xbt_delsys)mode : XBT_SYS_DVBT;
	} else {
		LOG("    agganciato in %s dopo %lu ms\n", sys_name(d), (unsigned long)lock_ms);
	}
	LOG("    monitoraggio per %u s (Ctrl+C per interrompere):\n", seconds);
	t0 = GetTickCount64();
	while (!g_stop && GetTickCount64() - t0 < (ULONGLONG)seconds * 1000) {
		if (xbt_fe_read_status(&g_fe, d, &st))
			return 1;
		format_status(&st, d, line, sizeof(line));
		LOG("    %3us %s\n", (unsigned)((GetTickCount64() - t0) / 1000), line);
		Sleep(1000);
	}
	return r == 1 ? 0 : 1;
}

static int cmd_record(uint32_t mhz, int mode, unsigned seconds, const char *path, uint32_t plp)
{
	static struct capture cap;
	struct xbt_fe_status st;
	enum xbt_delsys d = XBT_SYS_DVBT;
	DWORD lock_ms = 0;
	ULONGLONG t0;
	char line[160];
	int r;

	if (device_up())
		return 1;
	LOG("\n[6] Sintonia %u MHz (%s)\n", mhz, mode ? sys_name((enum xbt_delsys)mode) : "auto");
	r = tune_any(mhz * 1000000u, mode, plp, &d, &st, &lock_ms);
	if (r <= 0) {
		LOG("    nessun aggancio: registrazione annullata\n");
		return 1;
	}
	format_status(&st, d, line, sizeof(line));
	LOG("    %s agganciato dopo %lu ms: %s\n", sys_name(d), (unsigned long)lock_ms, line);

	memset(&cap, 0, sizeof(cap));
	xbt_ts_init(&cap.ts);
	xbt_sdt_init(&cap.sdt);
	cap.ts.on_packet = cap_packet;
	cap.ts.cb_ctx = &cap;
	cap.out = fopen(path, "wb");
	if (!cap.out) {
		LOG("    ERRORE: impossibile creare '%s'\n", path);
		return 1;
	}
	LOG("\n[7] Registrazione di %u s in %s (Ctrl+C per fermare prima)\n", seconds, path);
	t0 = GetTickCount64();
	capture_run(&cap, seconds * 1000u, 0, 1, d);
	fclose(cap.out);
	LOG("\n===== Riepilogo registrazione =====\n");
	print_ts_summary(&cap, (DWORD)(GetTickCount64() - t0));
	print_services(&cap);
	LOG("    file: %s (%.2f MB)%s\n", path, (double)cap.written / 1048576.0,
	    cap.write_error ? "  ERRORE DI SCRITTURA" : "");
	if (cap.ts.packets)
		LOG("    Aprire il file con VLC per verificare audio e video.\n");
	return cap.ts.packets && !cap.write_error ? 0 : 1;
}

/* ------------------------------------------------------------------ main */

static int menu(void)
{
	char in[256], path[MAX_PATH + 64], choice;
	unsigned mhz, secs;
	int mode;

	printf("\nxbtprobe %s - Xbox One Digital TV Tuner\n\n"
	       "  1) Prova di avvio completa (nessuna sintonia)\n"
	       "  2) Scansione canali UHF 21-48\n"
	       "  3) Sintonizza una frequenza e mostra il segnale\n"
	       "  4) Registra una frequenza in un file .ts\n"
	       "  0) Esci\n\nScelta: ", XBTPROBE_VERSION);
	read_line(in, sizeof(in));
	choice = in[0];
	switch (choice) {
	case '1':
		return cmd_probe();
	case '2':
		return cmd_scan(0);
	case '3':
	case '4':
		break;
	default:
		return 0;
	}
	printf("Frequenza in MHz (es. 626): ");
	read_line(in, sizeof(in));
	mhz = (unsigned)strtoul(in, NULL, 10);
	if (mhz < 174 || mhz > 862) {
		printf("Frequenza non valida.\n");
		return 1;
	}
	printf("Sistema [auto / t / t2] (Invio = auto): ");
	read_line(in, sizeof(in));
	mode = parse_mode(in);
	if (mode < 0) {
		printf("Sistema non valido.\n");
		return 1;
	}
	printf("Durata in secondi (Invio = 30): ");
	read_line(in, sizeof(in));
	secs = in[0] ? (unsigned)strtoul(in, NULL, 10) : 30;
	if (secs == 0 || secs > 3600)
		secs = 30;
	LOG("Scelta menu %c: %u MHz, sistema %s, %u s\n", choice, mhz, mode ? sys_name((enum xbt_delsys)mode) : "auto", secs);
	if (choice == '3')
		return cmd_tune(mhz, mode, secs, XBT_PLP_AUTO);
	snprintf(path, sizeof(path), "%s\\xbt-%uMHz.ts", g_dir, mhz);
	return cmd_record(mhz, mode, secs, path, XBT_PLP_AUTO);
}

int main(int argc, char **argv)
{
	char logpath[MAX_PATH + 32], path[MAX_PATH + 64];
	const char *cmd = argc > 1 ? argv[1] : NULL;
	int rc = 2, explorer = started_from_explorer();

	exe_dir(g_dir, sizeof(g_dir));
	snprintf(logpath, sizeof(logpath), "%s\\xbtprobe-log.txt", g_dir);
	g_dev.logfile = fopen(logpath, "w");
	SetConsoleCtrlHandler(on_ctrl_c, TRUE);
	timeBeginPeriod(1);

	LOG("===== xbtprobe %s (Xbox One Digital TV Tuner 045E:02D5) =====\n", XBTPROBE_VERSION);
	{
		SYSTEMTIME st;
		GetLocalTime(&st);
		LOG("Data: %04u-%02u-%02u %02u:%02u:%02u   Comando: %s\n", st.wYear, st.wMonth, st.wDay,
		    st.wHour, st.wMinute, st.wSecond, cmd ? cmd : "(menu)");
	}

	if (!cmd) {
		rc = menu();
	} else if (!_stricmp(cmd, "probe")) {
		rc = cmd_probe();
	} else if (!_stricmp(cmd, "scan")) {
		int mode = parse_mode(argc > 2 ? argv[2] : NULL);
		rc = mode < 0 ? 2 : cmd_scan(mode);
	} else if ((!_stricmp(cmd, "tune") || !_stricmp(cmd, "record")) && argc > 2) {
		unsigned mhz = (unsigned)strtoul(argv[2], NULL, 10);
		int mode = parse_mode(argc > 3 ? argv[3] : NULL);
		unsigned secs = argc > 4 ? (unsigned)strtoul(argv[4], NULL, 10) : 30;
		int rec = !_stricmp(cmd, "record");
		const char *plps = argc > (rec ? 6 : 5) ? argv[rec ? 6 : 5] : NULL;
		uint32_t plp = plps ? (uint32_t)strtoul(plps, NULL, 10) : XBT_PLP_AUTO;

		if (mhz < 174 || mhz > 862 || mode < 0 || secs == 0 || secs > 3600 ||
		    (plps && plp > 255)) {
			LOG("Parametri non validi.\n");
			rc = 2;
		} else if (rec) {
			if (argc > 5)
				snprintf(path, sizeof(path), "%s", argv[5]);
			else
				snprintf(path, sizeof(path), "%s\\xbt-%uMHz.ts", g_dir, mhz);
			rc = cmd_record(mhz, mode, secs, path, plp);
		} else {
			rc = cmd_tune(mhz, mode, secs, plp);
		}
	} else {
		LOG("Uso: xbtprobe [probe | scan [auto|t|t2] | tune <MHz> [auto|t|t2] [s] [plp] |\n"
		    "               record <MHz> [auto|t|t2] [s] [file.ts] [plp]]\n");
		rc = 2;
	}

	device_down();
	LOG("\nRisultato: %s\nLog salvato in: %s\n", rc == 0 ? "OK" : "NON RIUSCITO", logpath);
	if (g_dev.logfile)
		fclose(g_dev.logfile);
	timeEndPeriod(1);
	if (explorer) {
		printf("\nPremi Invio per chiudere...");
		(void)getchar();
	}
	return rc;
}
