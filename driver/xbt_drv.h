/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * xbt_drv.h - Strutture comuni del driver kernel BDA (AVStream, WDM).
 *
 * Moduli:
 *   klog.c            log (DbgPrintEx + file \SystemRoot\Temp\xboxtuner.log)
 *   kusb.c            trasporto USB con URB (HAL del nucleo + lettore bulk TS)
 *   kfw.c             lettura dei file firmware da \SystemRoot\System32\drivers
 *   device.c          DriverEntry, PnP/power AVStream, init hardware, thread di lavoro
 *   tuner_filter.c    filtro BDA "tuner" (nodi RF + COFDM, proprieta', change sync)
 *   capture_filter.c  filtro BDA "capture" (pin TS in uscita, processo AVStream)
 *   guids.c           GUID BDA assenti negli header mingw-w64 + GUID del progetto
 */
#ifndef XBT_DRV_H
#define XBT_DRV_H

#include "kshdrs.h"
#include "../core/xbt_hal.h"
#include "../core/dib0700.h"
#include "../core/frontend.h"
#include "../core/mn88472.h"
#include "../core/tda18250.h"

#define XBT_DRV_VERSION "0.3.2"

/* ------------------------------------------------------------------ log */
void xbt_klog_init(void);
void xbt_klog_close(void);
void xbt_klog(const char *fmt, ...);
void xbt_klog_hal(void *ctx, const char *fmt, ...);   /* firma di xbt_hal.log */
#define KLOG(...) xbt_klog(__VA_ARGS__)

/* ------------------------------------------------------------- firmware */
/* Legge \SystemRoot\System32\drivers\<name> in un buffer di pool (PASSIVE_LEVEL). */
NTSTATUS xbt_load_file(const WCHAR *name, UCHAR **data, SIZE_T *size);

/* ------------------------------------------------------------------ USB */
#define XBT_TS_NREQ    16
#define XBT_TS_REQSZ   28672          /* 56 x 512, misurato in Fase 1 (xbtprobe) */
#define XBT_XFER_BUFSZ 4096

struct xbt_dev;

struct xbt_ts_req {
	PIRP irp;
	PURB urb;
	UCHAR *buf;
	struct xbt_dev *dev;
};

struct xbt_usb {
	PDEVICE_OBJECT ldo;                /* KSDEVICE.NextDeviceObject */
	PUSB_CONFIGURATION_DESCRIPTOR cfgdesc;
	USBD_CONFIGURATION_HANDLE cfg;
	USBD_PIPE_HANDLE pipe_fw_out;      /* EP 0x01 */
	USBD_PIPE_HANDLE pipe_ts_in;       /* EP 0x82 */
	UCHAR *xfer;                       /* buffer non paginato per EP0 e bulk OUT */
	volatile LONG gone;                /* rimozione a sorpresa */

	/* lettore continuo TS */
	struct xbt_ts_req ts[XBT_TS_NREQ];
	volatile LONG ts_active;           /* richieste in volo */
	volatile LONG ts_stopping;
	KEVENT ts_idle;                    /* segnalato quando ts_active == 0 */
	volatile LONG ts_errors;
};

NTSTATUS xbt_usb_open(struct xbt_dev *dev);    /* descrittori + SELECT_CONFIGURATION */
void xbt_usb_close(struct xbt_dev *dev);
void xbt_usb_make_hal(struct xbt_dev *dev, xbt_hal *hal);
NTSTATUS xbt_usb_ts_alloc(struct xbt_dev *dev);
void xbt_usb_ts_free(struct xbt_dev *dev);
NTSTATUS xbt_usb_ts_start(struct xbt_dev *dev);
void xbt_usb_ts_stop(struct xbt_dev *dev);

/* --------------------------------------------------------- ring buffer TS */
#define XBT_RING_SIZE (4u * 1024u * 1024u)

struct xbt_ring {
	UCHAR *buf;
	ULONG head, tail, used;
	KSPIN_LOCK lock;
	ULONGLONG bytes_in, bytes_out, dropped, unsynced;
	UCHAR part[188];                   /* pacchetto TS incompleto fra due URB */
	ULONG partlen;
};

void xbt_ring_reset(struct xbt_ring *r);
void xbt_ring_push(struct xbt_ring *r, const UCHAR *data, ULONG len);  /* <= DISPATCH */
ULONG xbt_ring_pop(struct xbt_ring *r, UCHAR *out, ULONG max);         /* <= DISPATCH */

/* ------------------------------------------------------------- dispositivo */
struct xbt_tune_req {
	ULONG freq_khz;
	ULONG bw_mhz;
	ULONG plp;                         /* XBT_PLP_AUTO = automatico */
};

#define XBT_DELSYS_CACHE 64

struct xbt_status_cache {
	BOOLEAN present;
	BOOLEAN locked;
	LONG strength_pct;                 /* 0..100 */
	LONG quality_pct;                  /* 0..100 */
	LONG cnr_mdb;
	enum xbt_delsys delsys;
	ULONG freq_khz;
};

struct xbt_dev {
	PKSDEVICE ks;
	struct xbt_usb usb;
	xbt_hal hal;
	struct mn88472 demod;
	struct tda18250 tuner;
	struct xbt_frontend fe;

	KMUTEX hw_lock;                    /* tutto l'accesso all'hardware */
	BOOLEAN hw_ready;                  /* bridge, GPIO, chip identificati */
	BOOLEAN fe_on;                     /* xbt_fe_init completato */
	BOOLEAN streaming;                 /* ENABLE_VIDEO attivo + lettore */
	BOOLEAN factories_created;
	DEVICE_POWER_STATE power;

	/* thread di lavoro: sintonia e aggiornamento statistiche */
	PKTHREAD worker;
	KEVENT work_ev;
	volatile LONG worker_stop;
	KSPIN_LOCK req_lock;
	struct xbt_tune_req req;           /* ultima richiesta (protetta da req_lock) */
	volatile LONG req_seq;             /* incrementato a ogni richiesta */
	LONG done_seq;
	BOOLEAN tuned;                     /* esiste una sintonia corrente */
	struct xbt_tune cur;               /* parametri applicati */

	KSPIN_LOCK stat_lock;
	struct xbt_status_cache stat;

	struct {
		ULONG freq_khz;
		enum xbt_delsys delsys;
	} delsys_cache[XBT_DELSYS_CACHE];
	ULONG delsys_next;

	/* streaming */
	struct xbt_ring ring;
	KSPIN_LOCK pin_lock;
	PKSPIN cap_pin;                    /* pin TS in RUN, NULL altrimenti */
};

static __inline struct xbt_dev *xbt_dev_from_ks(PKSDEVICE ks)
{
	return (struct xbt_dev *)ks->Context;
}

void xbt_hw_lock(struct xbt_dev *dev);
void xbt_hw_unlock(struct xbt_dev *dev);

/* richieste dai filtri */
void xbt_dev_request_tune(struct xbt_dev *dev, const struct xbt_tune_req *req);
void xbt_dev_get_status(struct xbt_dev *dev, struct xbt_status_cache *out);
NTSTATUS xbt_dev_stream_start(struct xbt_dev *dev, PKSPIN pin);
void xbt_dev_stream_stop(struct xbt_dev *dev);
void xbt_dev_ts_data(struct xbt_dev *dev, const UCHAR *data, ULONG len);  /* DISPATCH */

/* --------------------------------------------------------------- filtri */
extern const KSFILTER_DESCRIPTOR xbt_tuner_initial_descriptor;
extern const BDA_FILTER_TEMPLATE xbt_tuner_template;
extern const KSFILTER_DESCRIPTOR xbt_capture_descriptor;

/* GUID (guids.c). Le forme STATIC_ servono negli inizializzatori costanti. */
#define STATIC_XBT_MEDIUM_TRANSPORT \
	0x7ce1caf8, 0x9844, 0x4c69, 0xa9, 0xaf, 0xa4, 0x35, 0x29, 0xa9, 0x54, 0x9a
#define STATIC_XBT_KSCATEGORY_BDA_NETWORK_TUNER \
	0x71985f48, 0x1ca1, 0x11d3, 0x9c, 0xc8, 0x00, 0xc0, 0x4f, 0x79, 0x71, 0xe0
#define STATIC_XBT_KSCATEGORY_BDA_RECEIVER_COMPONENT \
	0xfd0a5af4, 0xb41d, 0x11d2, 0x9c, 0x95, 0x00, 0xc0, 0x4f, 0x79, 0x71, 0xe0
#define XBT_TS_FRAME_SIZE (188u * 312u)   /* BDA_TRANSPORT_INFO.ulcbPhyiscalFrame */

extern const GUID XBT_KSNODE_BDA_RF_TUNER;
extern const GUID XBT_KSNODE_BDA_COFDM_DEMODULATOR;
extern const GUID XBT_PINNAME_BDA_TRANSPORT;
NTSTATUS xbt_pin_intersect(PVOID ctx, PIRP irp, PKSP_PIN pin, PKSDATARANGE range,
			   PKSDATARANGE ours, ULONG bufsz, PVOID data, PULONG datasz);
extern const GUID XBT_KSCATEGORY_BDA_NETWORK_TUNER;
extern const GUID XBT_KSCATEGORY_BDA_RECEIVER_COMPONENT;
extern const GUID XBT_MEDIUM_TRANSPORT;
extern const GUID XBT_REF_TUNER;
extern const GUID XBT_REF_CAPTURE;

#endif /* XBT_DRV_H */
