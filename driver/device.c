// SPDX-License-Identifier: GPL-2.0-only
/*
 * device.c - DriverEntry, dispatch del dispositivo AVStream, inizializzazione
 * dell'hardware, thread di lavoro (sintonia/statistiche) e streaming.
 *
 * La sequenza hardware e' quella verificata sul dispositivo reale con xbtprobe
 * (tools/xbtprobe/main.c: bridge_up(), device_up()), a sua volta derivata da
 * dib0700_probe()/xbox_one_attach() di Linux e da dvb_frontend_init().
 */
#include "xbt_drv.h"
#include "../core/dib0700_fw.h"
#include "../core/chipid.h"
#include "../core/sha256.h"

#define LOCK_TIMEOUT_T_MS   2500   /* come xbtprobe (M1: lock DVB-T in ~0,4 s) */
#define LOCK_TIMEOUT_T2_MS  4000   /* come xbtprobe (M1: lock DVB-T2 in ~0,9 s) */
#define LOCK_POLL_MS        100
#define STATUS_PERIOD_MS    500

/* Firmware del demodulatore accettati (non ridistribuiti), come xbtprobe. */
static const struct {
	SIZE_T size;
	const char *sha256;
	const char *desc;
} known_demod_fw[] = {
	{ 2005, "7c5f7cd2675d0c69cae61bc4f0a442d9a0f7907fdc16fbd4c2ca34ab6c8cb94e",
	  "versione verificata in Fase 1" },
	{ 2012, "7be4b8304b5fbf5330b7565b82a7bbc16c46850278782c639643056c2e9c6196",
	  "variante LibreELEC (non ancora provata)" },
};

static void sleep_ms(ULONG ms)
{
	LARGE_INTEGER t;

	t.QuadPart = -10000LL * ms;
	KeDelayExecutionThread(KernelMode, FALSE, &t);
}

void xbt_hw_lock(struct xbt_dev *dev)
{
	KeWaitForSingleObject(&dev->hw_lock, Executive, KernelMode, FALSE, NULL);
}

void xbt_hw_unlock(struct xbt_dev *dev)
{
	KeReleaseMutex(&dev->hw_lock, FALSE);
}

/* ------------------------------------------------------------ ring buffer */

void xbt_ring_reset(struct xbt_ring *r)
{
	KIRQL irql;

	KeAcquireSpinLock(&r->lock, &irql);
	r->head = r->tail = r->used = 0;
	r->bytes_in = r->bytes_out = r->dropped = r->unsynced = 0;
	r->partlen = 0;
	KeReleaseSpinLock(&r->lock, irql);
}

/* Con r->lock acquisito; len multiplo di 188. */
static void ring_write(struct xbt_ring *r, const UCHAR *data, ULONG len)
{
	ULONG first;

	if (len > XBT_RING_SIZE - r->used) {
		/* consumatore troppo lento: si scartano pacchetti interi */
		r->dropped += len;
		return;
	}
	first = XBT_RING_SIZE - r->head;
	if (first > len)
		first = len;
	RtlCopyMemory(r->buf + r->head, data, first);
	RtlCopyMemory(r->buf, data + first, len - first);
	r->head = (r->head + len) % XBT_RING_SIZE;
	r->used += len;
}

/*
 * Il bridge consegna un flusso di byte: i blocchi bulk non sono per forza
 * multipli di 188 e il primo blocco dopo ENABLE_VIDEO puo' iniziare a meta'
 * pacchetto. Nel ring entrano solo pacchetti TS interi che iniziano con 0x47,
 * cosi' ogni frame KS (188*312 byte) inizia con un byte di sincronismo.
 */
void xbt_ring_push(struct xbt_ring *r, const UCHAR *data, ULONG len)
{
	KIRQL irql;

	KeAcquireSpinLock(&r->lock, &irql);
	r->bytes_in += len;
	while (len) {
		if (r->partlen) {
			ULONG n = 188 - r->partlen;

			if (n > len)
				n = len;
			RtlCopyMemory(r->part + r->partlen, data, n);
			r->partlen += n;
			data += n;
			len -= n;
			if (r->partlen == 188) {
				if (r->part[0] == 0x47)
					ring_write(r, r->part, 188);
				else
					r->unsynced += 188;
				r->partlen = 0;
			}
		} else if (data[0] != 0x47) {
			r->unsynced++;          /* fuori sincronismo: si cerca il prossimo 0x47 */
			data++;
			len--;
		} else if (len < 188) {
			RtlCopyMemory(r->part, data, len);
			r->partlen = len;
			len = 0;
		} else {
			ULONG k = 1;

			while ((k + 1) * 188 <= len && data[k * 188] == 0x47)
				k++;
			ring_write(r, data, k * 188);
			data += k * 188;
			len -= k * 188;
		}
	}
	KeReleaseSpinLock(&r->lock, irql);
}

ULONG xbt_ring_pop(struct xbt_ring *r, UCHAR *out, ULONG max)
{
	KIRQL irql;
	ULONG n, first;

	KeAcquireSpinLock(&r->lock, &irql);
	n = r->used < max ? r->used : max;
	first = XBT_RING_SIZE - r->tail;
	if (first > n)
		first = n;
	RtlCopyMemory(out, r->buf + r->tail, first);
	RtlCopyMemory(out + first, r->buf, n - first);
	r->tail = (r->tail + n) % XBT_RING_SIZE;
	r->used -= n;
	r->bytes_out += n;
	KeReleaseSpinLock(&r->lock, irql);
	return n;
}

/* Dal completamento bulk (DISPATCH_LEVEL). */
void xbt_dev_ts_data(struct xbt_dev *dev, const UCHAR *data, ULONG len)
{
	KIRQL irql;

	xbt_ring_push(&dev->ring, data, len);
	KeAcquireSpinLock(&dev->pin_lock, &irql);
	if (dev->cap_pin)
		KsPinAttemptProcessing(dev->cap_pin, TRUE);
	KeReleaseSpinLock(&dev->pin_lock, irql);
}

/* ----------------------------------------------------- init hardware */

static int load_demod_fw(UCHAR **fw, SIZE_T *sz)
{
	UCHAR d[32];
	SIZE_T i;

	if (!NT_SUCCESS(xbt_load_file(L"" MN88472_FW_NAME, fw, sz))) {
		KLOG("ERRORE: manca \\SystemRoot\\System32\\drivers\\%s. Il firmware del "
		     "demodulatore non e' incluso (licenza non chiara): copiarlo a mano "
		     "(driver/README.md).", MN88472_FW_NAME);
		return -1;
	}
	xbt_sha256(*fw, *sz, d);
	for (i = 0; i < sizeof(known_demod_fw) / sizeof(known_demod_fw[0]); i++) {
		if (*sz == known_demod_fw[i].size &&
		    xbt_sha256_matches(d, known_demod_fw[i].sha256)) {
			KLOG("firmware demodulatore riconosciuto: %s", known_demod_fw[i].desc);
			return 0;
		}
	}
	KLOG("ERRORE: %s non riconosciuto (SHA-256 diverso dalle versioni note): non caricato",
	     MN88472_FW_NAME);
	ExFreePoolWithTag(*fw, XBT_POOL_TAG);
	*fw = NULL;
	return -1;
}

/* bridge_up() di xbtprobe: firmware del DiB0700 solo se non gia' in esecuzione. */
static int bridge_up(struct xbt_dev *dev)
{
	struct dib0700_version ver;
	UCHAR *fw;
	SIZE_T sz;
	int ret, n;

	if (dib0700_get_version(&dev->hal, &ver) == 0) {
		KLOG("DiB0700: firmware gia' in esecuzione, ram(fw)=0x%08X", ver.ram);
		return 0;
	}
	KLOG("DiB0700: a freddo, carico il firmware");
	if (!NT_SUCCESS(xbt_load_file(L"" DIB0700_FW_NAME, &fw, &sz)))
		return -1;
	n = dib0700_fw_validate(fw, sz);
	if (n < 0) {
		KLOG("DiB0700: file firmware non valido (%d)", n);
		ExFreePoolWithTag(fw, XBT_POOL_TAG);
		return -1;
	}
	ret = dib0700_fw_download(&dev->hal, fw, sz);
	ExFreePoolWithTag(fw, XBT_POOL_TAG);
	if (ret) {
		KLOG("DiB0700: download fallito %d (%s)", ret, xbt_strerror(ret));
		return -1;
	}
	ret = dib0700_get_version(&dev->hal, &ver);
	if (ret) {
		KLOG("DiB0700: GET_VERSION dopo il firmware fallito %d (%s)", ret, xbt_strerror(ret));
		return -1;
	}
	KLOG("DiB0700: firmware avviato (%d record), hw=0x%08X rom=0x%08X ram=0x%08X",
	     n, ver.hw, ver.rom, ver.ram);
	return 0;
}

/* device_up() di xbtprobe. Con hw_lock acquisito. */
static int hw_init(struct xbt_dev *dev)
{
	struct tda18250_id tid;
	uint8_t id = 0;
	UCHAR *fw = NULL;
	SIZE_T fwsz = 0;
	int ret, loaded = 0;

	dev->hw_ready = FALSE;
	dev->fe_on = FALSE;
	if (bridge_up(dev))
		return -1;
	ret = xbt_xbox_power_on_reset(&dev->hal);
	if (ret) {
		KLOG("GPIO: errore %d (%s)", ret, xbt_strerror(ret));
		return -1;
	}
	ret = mn88472_identify(&dev->hal, &id);
	KLOG("MN88472: chip id 0x%02X %s", id, ret ? xbt_strerror(ret) : "ok");
	if (ret)
		return -1;
	RtlZeroMemory(&tid, sizeof(tid));
	ret = tda18250_identify(&dev->hal, &tid);
	KLOG("TDA18250: ID %02X %02X %02X %s", tid.raw[0], tid.raw[1], tid.raw[2],
	     ret ? xbt_strerror(ret) : "ok");
	if (ret)
		return -1;
	mn88472_setup_xbox(&dev->demod, &dev->hal);
	tda18250_setup_xbox(&dev->tuner, &dev->hal);
	dev->fe.hal = &dev->hal;
	dev->fe.demod = &dev->demod;
	dev->fe.tuner = &dev->tuner;
	if ((ret = mn88472_enter_sleep(&dev->hal)) || (ret = tda18250_probe(&dev->tuner))) {
		KLOG("probe fallito: %d (%s)", ret, xbt_strerror(ret));
		return -1;
	}
	dev->hw_ready = TRUE;
	if (load_demod_fw(&fw, &fwsz))
		return -1;
	ret = xbt_fe_init(&dev->fe, fw, fwsz, &loaded);
	ExFreePoolWithTag(fw, XBT_POOL_TAG);
	if (ret)
		return -1;
	dev->fe_on = TRUE;
	KLOG("front-end pronto (%s)", loaded ? "firmware demod caricato, parita' ok"
					     : "firmware demod gia' attivo");
	return 0;
}

/* Con hw_lock acquisito. */
static void hw_sleep(struct xbt_dev *dev)
{
	if (dev->fe_on && !dev->usb.gone) {
		int ret = xbt_fe_sleep(&dev->fe);

		KLOG("front-end in standby: %s", ret ? xbt_strerror(ret) : "ok");
	}
	dev->fe_on = FALSE;
	dev->hw_ready = FALSE;
}

/* --------------------------------------------------------- statistiche */

static void update_status(struct xbt_dev *dev, const struct xbt_tune *t,
			  const struct xbt_fe_status *st)
{
	struct xbt_status_cache c;
	KIRQL irql;

	RtlZeroMemory(&c, sizeof(c));
	c.delsys = t->delsys;
	c.freq_khz = t->freq_hz / 1000;
	c.present = (st->status & (XBT_FE_HAS_SIGNAL | XBT_FE_HAS_CARRIER)) != 0;
	c.locked = (st->status & XBT_FE_HAS_LOCK) != 0;
	/*
	 * Forza: AGC relativo del MN88472 (non calibrato) espresso in percento.
	 * ⚠️ Scelta deliberata: KSPROPERTY_BDA_SIGNAL_STRENGTH e' documentata in mdB
	 * rispetto al nominale, ma senza calibrazione un valore in mdB sarebbe
	 * inventato; le applicazioni target lo mostrano come percentuale.
	 */
	if (st->strength_valid)
		c.strength_pct = (LONG)(st->strength * 100u / 65535u);
	if (st->cnr_valid)
		c.cnr_mdb = xbt_cnr_millidb(t->delsys, st->cnr_raw, st->cnr_miso);
	if (c.locked) {
		/* ⚠️ euristica: 10 dB -> 20 %, 30 dB -> 100 %, ridotta dal PER */
		LONG q = 20 + (c.cnr_mdb - 10000) * 80 / 20000;

		if (st->per_valid && st->block_count) {
			ULONG per = st->block_errors * 100u / st->block_count;

			q = q * (LONG)(100u - (per > 100u ? 100u : per)) / 100;
		}
		if (q < 20)
			q = 20;       /* "locked" implica almeno il 20 % (documentazione BDA) */
		if (q > 100)
			q = 100;
		c.quality_pct = q;
	}
	KeAcquireSpinLock(&dev->stat_lock, &irql);
	dev->stat = c;
	KeReleaseSpinLock(&dev->stat_lock, irql);
}

void xbt_dev_get_status(struct xbt_dev *dev, struct xbt_status_cache *out)
{
	KIRQL irql;

	KeAcquireSpinLock(&dev->stat_lock, &irql);
	*out = dev->stat;
	KeReleaseSpinLock(&dev->stat_lock, irql);
}

static void clear_status(struct xbt_dev *dev)
{
	KIRQL irql;

	KeAcquireSpinLock(&dev->stat_lock, &irql);
	RtlZeroMemory(&dev->stat, sizeof(dev->stat));
	KeReleaseSpinLock(&dev->stat_lock, irql);
}

/* ------------------------------------------------------------- sintonia */

void xbt_dev_request_tune(struct xbt_dev *dev, const struct xbt_tune_req *req)
{
	KIRQL irql;

	KeAcquireSpinLock(&dev->req_lock, &irql);
	dev->req = *req;
	KeReleaseSpinLock(&dev->req_lock, irql);
	InterlockedIncrement(&dev->req_seq);
	clear_status(dev);
	KeSetEvent(&dev->work_ev, IO_NO_INCREMENT, FALSE);
}

static int cached_delsys(struct xbt_dev *dev, ULONG freq_khz, enum xbt_delsys *d)
{
	ULONG i;

	for (i = 0; i < XBT_DELSYS_CACHE; i++) {
		if (dev->delsys_cache[i].freq_khz == freq_khz) {
			*d = dev->delsys_cache[i].delsys;
			return 1;
		}
	}
	return 0;
}

static void remember_delsys(struct xbt_dev *dev, ULONG freq_khz, enum xbt_delsys d)
{
	ULONG i;

	for (i = 0; i < XBT_DELSYS_CACHE; i++) {
		if (dev->delsys_cache[i].freq_khz == freq_khz) {
			dev->delsys_cache[i].delsys = d;
			return;
		}
	}
	dev->delsys_cache[dev->delsys_next].freq_khz = freq_khz;
	dev->delsys_cache[dev->delsys_next].delsys = d;
	dev->delsys_next = (dev->delsys_next + 1) % XBT_DELSYS_CACHE;
}

/*
 * Rilevamento automatico DVB-T / DVB-T2 (BDA_DESIGN.md §5, strategia 1):
 * prima il sistema gia' visto su questa frequenza, altrimenti DVB-T poi DVB-T2.
 * Ritorna appena arriva una richiesta piu' recente.
 */
static void do_tune(struct xbt_dev *dev)
{
	struct xbt_tune_req req;
	struct xbt_fe_status st;
	enum xbt_delsys order[2], d;
	LONG seq = dev->req_seq;
	KIRQL irql;
	int i, ret;

	KeAcquireSpinLock(&dev->req_lock, &irql);
	req = dev->req;
	KeReleaseSpinLock(&dev->req_lock, irql);
	dev->done_seq = seq;

	if (!dev->fe_on) {
		KLOG("sintonia %lu kHz ignorata: front-end non pronto", req.freq_khz);
		return;
	}
	order[0] = XBT_SYS_DVBT;
	order[1] = XBT_SYS_DVBT2;
	if (cached_delsys(dev, req.freq_khz, &d) && d == XBT_SYS_DVBT2) {
		order[0] = XBT_SYS_DVBT2;
		order[1] = XBT_SYS_DVBT;
	}
	for (i = 0; i < 2; i++) {
		struct xbt_tune t = { 0 };
		ULONG waited = 0, limit;

		t.delsys = order[i];
		t.freq_hz = req.freq_khz * 1000u;
		t.bw_hz = req.bw_mhz * 1000000u;
		t.plp_id = req.plp;
		KLOG("sintonia %lu kHz, %lu MHz, %s, PLP %s", req.freq_khz, req.bw_mhz,
		     t.delsys == XBT_SYS_DVBT2 ? "DVB-T2" : "DVB-T",
		     req.plp == XBT_PLP_AUTO ? "auto" : "fisso");
		xbt_hw_lock(dev);
		ret = dev->fe_on ? xbt_fe_tune(&dev->fe, &t) : XBT_ENODEV;
		xbt_hw_unlock(dev);
		if (ret) {
			KLOG("sintonia fallita: %d (%s)", ret, xbt_strerror(ret));
			continue;
		}
		dev->cur = t;
		dev->tuned = TRUE;
		limit = t.delsys == XBT_SYS_DVBT2 ? LOCK_TIMEOUT_T2_MS : LOCK_TIMEOUT_T_MS;
		while (waited < limit) {
			sleep_ms(LOCK_POLL_MS);
			waited += LOCK_POLL_MS;
			if (dev->req_seq != seq || dev->worker_stop)
				return;     /* richiesta piu' recente */
			RtlZeroMemory(&st, sizeof(st));
			xbt_hw_lock(dev);
			ret = dev->fe_on ? xbt_fe_read_status(&dev->fe, t.delsys, &st) : XBT_ENODEV;
			xbt_hw_unlock(dev);
			if (ret)
				break;
			update_status(dev, &t, &st);
			if (st.status & XBT_FE_HAS_LOCK) {
				KLOG("AGGANCIATO in %lu ms (%s)", waited,
				     t.delsys == XBT_SYS_DVBT2 ? "DVB-T2" : "DVB-T");
				remember_delsys(dev, req.freq_khz, t.delsys);
				return;
			}
		}
		KLOG("nessun aggancio in %s entro %lu ms",
		     t.delsys == XBT_SYS_DVBT2 ? "DVB-T2" : "DVB-T", limit);
	}
}

static void refresh_status(struct xbt_dev *dev)
{
	struct xbt_fe_status st;
	int ret;

	RtlZeroMemory(&st, sizeof(st));
	xbt_hw_lock(dev);
	ret = dev->fe_on ? xbt_fe_read_status(&dev->fe, dev->cur.delsys, &st) : XBT_ENODEV;
	xbt_hw_unlock(dev);
	if (!ret)
		update_status(dev, &dev->cur, &st);
}

/* ------------------------------------------------------------- streaming */

/* Con hw_lock acquisito. */
static NTSTATUS stream_on(struct xbt_dev *dev)
{
	NTSTATUS st;
	int ret;

	xbt_ring_reset(&dev->ring);
	/* Ordine verificato in Fase 1: ENABLE_VIDEO prima, poi le letture. */
	ret = dib0700_enable_video(&dev->hal, 1);
	if (ret) {
		KLOG("ENABLE_VIDEO on fallito: %d (%s)", ret, xbt_strerror(ret));
		return STATUS_DEVICE_NOT_READY;
	}
	st = xbt_usb_ts_start(dev);
	if (!NT_SUCCESS(st)) {
		dib0700_enable_video(&dev->hal, 0);
		return st;
	}
	dev->streaming = TRUE;
	return STATUS_SUCCESS;
}

/* Con hw_lock acquisito. */
static void stream_off(struct xbt_dev *dev)
{
	if (!dev->streaming)
		return;
	/* dvb_usb_ctrl_feed: prima si fermano le letture, poi ENABLE_VIDEO off */
	xbt_usb_ts_stop(dev);
	if (!dev->usb.gone)
		dib0700_enable_video(&dev->hal, 0);
	dev->streaming = FALSE;
}

NTSTATUS xbt_dev_stream_start(struct xbt_dev *dev, PKSPIN pin)
{
	NTSTATUS st;
	KIRQL irql;

	xbt_hw_lock(dev);
	if (!dev->hw_ready) {
		xbt_hw_unlock(dev);
		return STATUS_DEVICE_NOT_READY;
	}
	KeAcquireSpinLock(&dev->pin_lock, &irql);
	dev->cap_pin = pin;
	KeReleaseSpinLock(&dev->pin_lock, irql);
	st = dev->streaming ? STATUS_SUCCESS : stream_on(dev);
	xbt_hw_unlock(dev);
	if (!NT_SUCCESS(st)) {
		KeAcquireSpinLock(&dev->pin_lock, &irql);
		dev->cap_pin = NULL;
		KeReleaseSpinLock(&dev->pin_lock, irql);
	}
	KLOG("streaming avviato: 0x%08X", st);
	return st;
}

void xbt_dev_stream_stop(struct xbt_dev *dev)
{
	KIRQL irql;

	xbt_hw_lock(dev);
	stream_off(dev);
	xbt_hw_unlock(dev);
	/* nessun completamento bulk e' piu' in volo: il pin si puo' sganciare */
	KeAcquireSpinLock(&dev->pin_lock, &irql);
	dev->cap_pin = NULL;
	KeReleaseSpinLock(&dev->pin_lock, irql);
	KLOG("streaming fermato: ricevuti %I64u byte, consegnati %I64u, scartati %I64u, "
	     "fuori sincronismo %I64u",
	     dev->ring.bytes_in, dev->ring.bytes_out, dev->ring.dropped, dev->ring.unsynced);
}

/* ------------------------------------------------------- thread di lavoro */

static VOID worker_main(PVOID ctx)
{
	struct xbt_dev *dev = ctx;
	LARGE_INTEGER to;

	KLOG("thread di lavoro avviato");
	while (!dev->worker_stop) {
		to.QuadPart = -10000LL * STATUS_PERIOD_MS;
		KeWaitForSingleObject(&dev->work_ev, Executive, KernelMode, FALSE, &to);
		if (dev->worker_stop)
			break;
		if (dev->usb.gone || dev->power != PowerDeviceD0)
			continue;
		if (dev->req_seq != dev->done_seq) {
			do_tune(dev);
			continue;
		}
		if (dev->tuned)
			refresh_status(dev);
		/* recupero del lettore dopo errori di pipe (BDA_DESIGN.md §4.3 punto 4) */
		if (dev->streaming && dev->usb.ts_active < XBT_TS_NREQ) {
			KLOG("lettore TS: %ld richieste fallite, riavvio", (LONG)dev->usb.ts_errors);
			xbt_hw_lock(dev);
			if (dev->streaming) {
				xbt_usb_ts_stop(dev);
				if (!NT_SUCCESS(xbt_usb_ts_start(dev)))
					KLOG("lettore TS: riavvio fallito");
			}
			xbt_hw_unlock(dev);
		}
	}
	KLOG("thread di lavoro terminato");
	PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS worker_start(struct xbt_dev *dev)
{
	HANDLE h;
	NTSTATUS st;

	if (dev->worker)
		return STATUS_SUCCESS;
	dev->worker_stop = 0;
	KeClearEvent(&dev->work_ev);
	st = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, worker_main, dev);
	if (!NT_SUCCESS(st))
		return st;
	st = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode,
				       (PVOID *)&dev->worker, NULL);
	ZwClose(h);
	return st;
}

static void worker_stop(struct xbt_dev *dev)
{
	if (!dev->worker)
		return;
	InterlockedExchange(&dev->worker_stop, 1);
	KeSetEvent(&dev->work_ev, IO_NO_INCREMENT, FALSE);
	KeWaitForSingleObject(dev->worker, Executive, KernelMode, FALSE, NULL);
	ObDereferenceObject(dev->worker);
	dev->worker = NULL;
}

/* ------------------------------------------------------- dispatch PnP */

static NTSTATUS dev_add(PKSDEVICE ks)
{
	struct xbt_dev *dev;
	NTSTATUS st;

	dev = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*dev), XBT_POOL_TAG);
	if (!dev)
		return STATUS_INSUFFICIENT_RESOURCES;
	RtlZeroMemory(dev, sizeof(*dev));
	dev->ks = ks;
	dev->usb.ldo = ks->NextDeviceObject;
	dev->power = PowerDeviceD0;
	KeInitializeMutex(&dev->hw_lock, 0);
	KeInitializeEvent(&dev->work_ev, SynchronizationEvent, FALSE);
	KeInitializeSpinLock(&dev->req_lock);
	KeInitializeSpinLock(&dev->stat_lock);
	KeInitializeSpinLock(&dev->pin_lock);
	KeInitializeSpinLock(&dev->ring.lock);
	st = KsAddItemToObjectBag(ks->Bag, dev, NULL);   /* liberato con il KSDEVICE */
	if (!NT_SUCCESS(st)) {
		ExFreePoolWithTag(dev, XBT_POOL_TAG);
		return st;
	}
	ks->Context = dev;
	KLOG("Add: driver %s", XBT_DRV_VERSION);
	return STATUS_SUCCESS;
}

static NTSTATUS create_factories(struct xbt_dev *dev)
{
	PKSFILTERFACTORY ff = NULL;
	NTSTATUS st;

	st = BdaCreateFilterFactoryEx(dev->ks, &xbt_tuner_initial_descriptor,
				      &xbt_tuner_template, &ff);
	if (!NT_SUCCESS(st)) {
		KLOG("BdaCreateFilterFactoryEx: 0x%08X", st);
		return st;
	}
	/* mediums dei pin creati dinamicamente: si passa il descrittore template */
	KsFilterFactorySetDeviceClassesState(ff, TRUE);
	st = BdaFilterFactoryUpdateCacheData(ff, xbt_tuner_template.pFilterDescriptor);
	KLOG("filtro tuner: cache dati 0x%08X", st);

	ff = NULL;
	st = KsCreateFilterFactory(dev->ks->FunctionalDeviceObject, &xbt_capture_descriptor,
				   NULL, NULL, 0, NULL, NULL, &ff);
	if (!NT_SUCCESS(st)) {
		KLOG("KsCreateFilterFactory (capture): 0x%08X", st);
		return st;
	}
	KsFilterFactorySetDeviceClassesState(ff, TRUE);
	st = KsFilterFactoryUpdateCacheData(ff, NULL);
	KLOG("filtro capture: cache dati 0x%08X", st);
	dev->factories_created = TRUE;
	return STATUS_SUCCESS;
}

static NTSTATUS dev_start(PKSDEVICE ks, PIRP irp, PCM_RESOURCE_LIST tr, PCM_RESOURCE_LIST ur)
{
	struct xbt_dev *dev = xbt_dev_from_ks(ks);
	NTSTATUS st;
	int ret;

	(void)irp;
	(void)tr;
	(void)ur;
	KLOG("Start");
	st = xbt_usb_open(dev);
	if (!NT_SUCCESS(st))
		return st;
	xbt_usb_make_hal(dev, &dev->hal);
	if (!dev->ring.buf) {
		dev->ring.buf = ExAllocatePoolWithTag(NonPagedPoolNx, XBT_RING_SIZE, XBT_POOL_TAG);
		if (!dev->ring.buf)
			return STATUS_INSUFFICIENT_RESOURCES;
	}
	if (!dev->usb.ts[0].irp) {
		st = xbt_usb_ts_alloc(dev);
		if (!NT_SUCCESS(st))
			return st;
	}
	xbt_hw_lock(dev);
	ret = hw_init(dev);
	xbt_hw_unlock(dev);
	if (ret) {
		KLOG("Start: inizializzazione hardware fallita (dettagli sopra)");
		return STATUS_DEVICE_NOT_READY;
	}
	st = worker_start(dev);
	if (!NT_SUCCESS(st))
		return st;
	if (!dev->factories_created) {
		st = create_factories(dev);
		if (!NT_SUCCESS(st))
			return st;
	}
	KLOG("Start completato");
	return STATUS_SUCCESS;
}

/* Arresto ordinato e idempotente: streaming, thread, front-end. */
static void shutdown_hw(struct xbt_dev *dev)
{
	KIRQL irql;

	xbt_hw_lock(dev);
	stream_off(dev);
	xbt_hw_unlock(dev);
	KeAcquireSpinLock(&dev->pin_lock, &irql);
	dev->cap_pin = NULL;
	KeReleaseSpinLock(&dev->pin_lock, irql);
	worker_stop(dev);
	xbt_hw_lock(dev);
	hw_sleep(dev);
	xbt_hw_unlock(dev);
	dev->tuned = FALSE;
	clear_status(dev);
}

static void free_all(struct xbt_dev *dev)
{
	xbt_usb_ts_free(dev);
	xbt_usb_close(dev);
	if (dev->ring.buf) {
		ExFreePoolWithTag(dev->ring.buf, XBT_POOL_TAG);
		dev->ring.buf = NULL;
	}
}

static void dev_stop(PKSDEVICE ks, PIRP irp)
{
	struct xbt_dev *dev = xbt_dev_from_ks(ks);

	(void)irp;
	KLOG("Stop");
	shutdown_hw(dev);
	xbt_usb_close(dev);
}

static void dev_surprise(PKSDEVICE ks, PIRP irp)
{
	struct xbt_dev *dev = xbt_dev_from_ks(ks);

	(void)irp;
	KLOG("SurpriseRemoval");
	InterlockedExchange(&dev->usb.gone, 1);
	shutdown_hw(dev);
}

static void dev_remove(PKSDEVICE ks, PIRP irp)
{
	struct xbt_dev *dev = xbt_dev_from_ks(ks);

	(void)irp;
	KLOG("Remove");
	if (!dev)
		return;
	shutdown_hw(dev);
	free_all(dev);
}

static void dev_set_power(PKSDEVICE ks, PIRP irp, DEVICE_POWER_STATE to, DEVICE_POWER_STATE from)
{
	struct xbt_dev *dev = xbt_dev_from_ks(ks);
	int ret;

	(void)irp;
	KLOG("SetPower D%d -> D%d", (int)from - 1, (int)to - 1);
	if (to == PowerDeviceD0 && from != PowerDeviceD0) {
		/* Dopo la sospensione il bridge puo' aver perso il firmware
		 * (BDA_DESIGN.md §4.4, ❓ non verificato): si rifa' tutto. */
		xbt_hw_lock(dev);
		ret = dev->usb.gone ? -1 : hw_init(dev);
		xbt_hw_unlock(dev);
		dev->power = PowerDeviceD0;
		if (ret)
			KLOG("ripresa: inizializzazione hardware fallita");
		else {
			if (dev->tuned)
				InterlockedIncrement(&dev->req_seq);   /* risintonizza */
			if (dev->cap_pin) {                        /* pin ancora in RUN */
				xbt_hw_lock(dev);
				if (!NT_SUCCESS(stream_on(dev)))
					KLOG("ripresa: riavvio dello streaming fallito");
				xbt_hw_unlock(dev);
			}
		}
		KeSetEvent(&dev->work_ev, IO_NO_INCREMENT, FALSE);
	} else if (to != PowerDeviceD0 && from == PowerDeviceD0) {
		dev->power = to;
		xbt_hw_lock(dev);
		stream_off(dev);
		hw_sleep(dev);
		xbt_hw_unlock(dev);
		clear_status(dev);
	}
}

static const KSDEVICE_DISPATCH xbt_device_dispatch = {
	dev_add,        /* Add */
	dev_start,      /* Start */
	NULL,           /* PostStart */
	NULL,           /* QueryStop */
	NULL,           /* CancelStop */
	dev_stop,       /* Stop */
	NULL,           /* QueryRemove */
	NULL,           /* CancelRemove */
	dev_remove,     /* Remove */
	NULL,           /* QueryCapabilities */
	dev_surprise,   /* SurpriseRemoval */
	NULL,           /* QueryPower */
	dev_set_power,  /* SetPower */
	NULL            /* QueryInterface */
};

/* Topologia dinamica BDA: nessun filtro statico, le factory si creano in Start. */
static const KSDEVICE_DESCRIPTOR xbt_device_descriptor = {
	&xbt_device_dispatch,
	0,
	NULL,
	0
};

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
	xbt_klog_init();
	KLOG("DriverEntry: Xbox One Digital TV Tuner (045E:02D5) BDA %s", XBT_DRV_VERSION);
	return KsInitializeDriver(drv, reg, &xbt_device_descriptor);
}
