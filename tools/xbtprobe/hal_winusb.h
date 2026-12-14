/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef XBT_HAL_WINUSB_H
#define XBT_HAL_WINUSB_H

#include <stdio.h>
#include <windows.h>
#include <winusb.h>
#include "../../core/xbt_hal.h"

struct winusb_dev {
	HANDLE file;
	WINUSB_INTERFACE_HANDLE usb;
	char path[1024];
	FILE *logfile;
};

/*
 * Cerca il dispositivo VID/PID tra le interfacce GUID_DEVINTERFACE_USB_DEVICE.
 * Ritorna 0 se aperto con WinUSB, -1 se non trovato, -2 se trovato ma WinUSB
 * non e' il driver associato (WinUsb_Initialize fallisce).
 */
int winusb_open(struct winusb_dev *dev, unsigned vid, unsigned pid, DWORD *win32err);
void winusb_close(struct winusb_dev *dev);
void winusb_make_hal(struct winusb_dev *dev, xbt_hal *hal);
void winusb_log(void *ctx, const char *fmt, ...);
/* Come winusb_log ma solo sul file di log (dettagli non utili a schermo). */
void winusb_logfile(void *ctx, const char *fmt, ...);

/*
 * Lettura continua di un endpoint bulk IN con piu' trasferimenti overlapped
 * in coda, come le 4 URB che dvb-usb tiene in volo (dvb-usb-urb.c).
 * Ordine di dvb_usb_ctrl_feed() (dvb-usb-dvb.c): ENABLE_VIDEO ON, poi le
 * letture in coda; all'arresto: annullare le letture, poi ENABLE_VIDEO OFF.
 */
#define WINUSB_STREAM_MAXBUF 32
struct winusb_stream {
	struct winusb_dev *dev;
	UCHAR pipe;
	ULONG bufsize;
	int n;
	int head;        /* indice del trasferimento piu' vecchio */
	int owned;       /* 1 = il buffer 'head' e' stato restituito al chiamante */
	UCHAR *buf[WINUSB_STREAM_MAXBUF];
	OVERLAPPED ov[WINUSB_STREAM_MAXBUF];
	int pending[WINUSB_STREAM_MAXBUF];
};

/* bufsize deve essere multiplo di 512 (MaxPacketSize). Ritorna 0 o Win32 error. */
DWORD winusb_stream_start(struct winusb_stream *s, struct winusb_dev *dev, UCHAR pipe,
			  ULONG bufsize, int nbufs);
/*
 * Attende il trasferimento piu' vecchio (al massimo timeout_ms).
 * Ritorna 1 con *data e *len validi fino alla chiamata successiva, 0 se scade
 * il timeout, -1 su errore (*err = codice Win32).
 */
int winusb_stream_next(struct winusb_stream *s, DWORD timeout_ms, const UCHAR **data,
		       ULONG *len, DWORD *err);
void winusb_stream_stop(struct winusb_stream *s);

#endif
