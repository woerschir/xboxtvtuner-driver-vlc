// SPDX-License-Identifier: GPL-2.0-only
/*
 * kusb.c - Trasporto USB in kernel con URB (WDM, nessun KMDF).
 *
 * Ogni richiesta sincrona usa un IRP allocato con IoAllocateIrp e una routine
 * di completamento che segnala un evento e restituisce
 * STATUS_MORE_PROCESSING_REQUIRED: non dipende da APC del thread chiamante,
 * quindi funziona anche tenendo il mutex dell'hardware.
 *
 * Endpoint (USB_PROTOCOL.md, misurati in Fase 0): interfaccia 0 alt 0,
 * bulk 0x01 OUT (firmware), 0x81 IN (telecomando, non usato), 0x82 IN (TS),
 * 0x83 IN (non usato).
 *
 * Lettore TS: XBT_TS_NREQ richieste bulk IN sempre in coda su 0x82. Il
 * completamento copia i dati nel ring buffer (DISPATCH_LEVEL) e risottomette
 * la stessa richiesta. Arresto: flag ts_stopping + ABORT_PIPE, poi attesa che
 * tutte le richieste siano rientrate.
 */
#include "xbt_drv.h"

#define USB_TIMEOUT_MS 5000

static NTSTATUS sync_done(PDEVICE_OBJECT d, PIRP irp, PVOID ctx)
{
	(void)d;
	(void)irp;
	KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
	return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS submit_urb(struct xbt_dev *dev, PURB urb)
{
	PDEVICE_OBJECT ldo = dev->usb.ldo;
	PIO_STACK_LOCATION sl;
	LARGE_INTEGER to;
	KEVENT ev;
	PIRP irp;
	NTSTATUS st;

	if (dev->usb.gone)
		return STATUS_NO_SUCH_DEVICE;
	irp = IoAllocateIrp(ldo->StackSize, FALSE);
	if (!irp)
		return STATUS_INSUFFICIENT_RESOURCES;
	KeInitializeEvent(&ev, NotificationEvent, FALSE);
	irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
	sl = IoGetNextIrpStackLocation(irp);
	sl->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
	sl->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
	sl->Parameters.Others.Argument1 = urb;
	IoSetCompletionRoutine(irp, sync_done, &ev, TRUE, TRUE, TRUE);
	st = IoCallDriver(ldo, irp);
	if (st == STATUS_PENDING) {
		to.QuadPart = -10000LL * USB_TIMEOUT_MS;
		if (KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, &to) == STATUS_TIMEOUT) {
			KLOG("USB: timeout URB funzione 0x%04X, annullo",
			     urb->UrbHeader.Function);
			IoCancelIrp(irp);
			KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
		}
	}
	st = irp->IoStatus.Status;
	IoFreeIrp(irp);
	if (NT_SUCCESS(st) && !USBD_SUCCESS(urb->UrbHeader.Status))
		st = STATUS_UNSUCCESSFUL;
	return st;
}

static NTSTATUS pipe_request(struct xbt_dev *dev, USHORT function, USBD_PIPE_HANDLE pipe)
{
	URB u;

	RtlZeroMemory(&u, sizeof(u));
	u.UrbPipeRequest.Hdr.Length = sizeof(struct _URB_PIPE_REQUEST);
	u.UrbPipeRequest.Hdr.Function = function;
	u.UrbPipeRequest.PipeHandle = pipe;
	return submit_urb(dev, &u);
}

/* ------------------------------------------------------- HAL del nucleo */

static int ctrl(void *ctx, int in, uint8_t req, uint16_t value, uint16_t index,
		uint8_t *data, uint16_t len)
{
	struct xbt_dev *dev = ctx;
	URB u;
	struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *urb = &u.UrbControlVendorClassRequest;
	NTSTATUS st;

	if (len > XBT_XFER_BUFSZ)
		return XBT_EINVAL;
	if (!in && len)
		RtlCopyMemory(dev->usb.xfer, data, len);
	RtlZeroMemory(&u, sizeof(u));
	UsbBuildVendorRequest(&u, URB_FUNCTION_VENDOR_DEVICE, sizeof(*urb),
			      in ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) : 0,
			      0, req, value, index, len ? dev->usb.xfer : NULL, NULL, len, NULL);
	st = submit_urb(dev, &u);
	if (!NT_SUCCESS(st)) {
		KLOG("USB: control %s req 0x%02X val 0x%04X idx 0x%04X len %u: 0x%08X (USBD 0x%08X)",
		     in ? "IN" : "OUT", req, value, index, len, st, urb->Hdr.Status);
		return XBT_EIO;
	}
	if (in && urb->TransferBufferLength)
		RtlCopyMemory(data, dev->usb.xfer, urb->TransferBufferLength);
	return (int)urb->TransferBufferLength;
}

static int hal_ctrl_out(void *ctx, uint8_t req, uint16_t value, uint16_t index,
			const uint8_t *data, uint16_t len)
{
	return ctrl(ctx, 0, req, value, index, (uint8_t *)data, len);
}

static int hal_ctrl_in(void *ctx, uint8_t req, uint16_t value, uint16_t index,
		       uint8_t *data, uint16_t len)
{
	return ctrl(ctx, 1, req, value, index, data, len);
}

static int hal_bulk_out(void *ctx, uint8_t ep, const uint8_t *data, uint32_t len)
{
	struct xbt_dev *dev = ctx;
	URB u;
	struct _URB_BULK_OR_INTERRUPT_TRANSFER *urb = &u.UrbBulkOrInterruptTransfer;
	NTSTATUS st;

	if (ep != DIB0700_EP_FW_OUT || len > XBT_XFER_BUFSZ || !dev->usb.pipe_fw_out)
		return XBT_EINVAL;
	RtlCopyMemory(dev->usb.xfer, data, len);
	RtlZeroMemory(&u, sizeof(u));
	UsbBuildInterruptOrBulkTransferRequest(&u, sizeof(*urb), dev->usb.pipe_fw_out,
					       dev->usb.xfer, NULL, len, 0, NULL);
	st = submit_urb(dev, &u);
	if (!NT_SUCCESS(st)) {
		KLOG("USB: bulk OUT 0x%02X len %lu: 0x%08X (USBD 0x%08X)", ep, (ULONG)len, st,
		     urb->Hdr.Status);
		return XBT_EIO;
	}
	return (int)urb->TransferBufferLength;
}

static void hal_delay_ms(void *ctx, unsigned int ms)
{
	LARGE_INTEGER t;

	(void)ctx;
	t.QuadPart = -10000LL * ms;
	KeDelayExecutionThread(KernelMode, FALSE, &t);
}

void xbt_usb_make_hal(struct xbt_dev *dev, xbt_hal *hal)
{
	RtlZeroMemory(hal, sizeof(*hal));
	hal->ctx = dev;
	hal->ctrl_out = hal_ctrl_out;
	hal->ctrl_in = hal_ctrl_in;
	hal->bulk_out = hal_bulk_out;
	hal->delay_ms = hal_delay_ms;
	hal->log = xbt_klog_hal;
}

/* ------------------------------------------------------- configurazione */

static NTSTATUS get_config_descriptor(struct xbt_dev *dev)
{
	URB u;
	USB_CONFIGURATION_DESCRIPTOR head;
	PUSB_CONFIGURATION_DESCRIPTOR full;
	NTSTATUS st;
	ULONG total;

	RtlZeroMemory(&u, sizeof(u));
	UsbBuildGetDescriptorRequest(&u, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
				     USB_CONFIGURATION_DESCRIPTOR_TYPE,
				     0, 0, dev->usb.xfer, NULL, sizeof(head), NULL);
	st = submit_urb(dev, &u);
	if (!NT_SUCCESS(st) || u.UrbControlDescriptorRequest.TransferBufferLength < sizeof(head))
		return NT_SUCCESS(st) ? STATUS_DEVICE_DATA_ERROR : st;
	RtlCopyMemory(&head, dev->usb.xfer, sizeof(head));
	total = head.wTotalLength;
	if (total < sizeof(head) || total > XBT_XFER_BUFSZ)
		return STATUS_DEVICE_DATA_ERROR;
	RtlZeroMemory(&u, sizeof(u));
	UsbBuildGetDescriptorRequest(&u, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
				     USB_CONFIGURATION_DESCRIPTOR_TYPE,
				     0, 0, dev->usb.xfer, NULL, total, NULL);
	st = submit_urb(dev, &u);
	if (!NT_SUCCESS(st))
		return st;
	if (u.UrbControlDescriptorRequest.TransferBufferLength != total)
		return STATUS_DEVICE_DATA_ERROR;
	full = ExAllocatePoolWithTag(NonPagedPoolNx, total, XBT_POOL_TAG);
	if (!full)
		return STATUS_INSUFFICIENT_RESOURCES;
	RtlCopyMemory(full, dev->usb.xfer, total);
	dev->usb.cfgdesc = full;
	KLOG("USB: configuration descriptor %lu byte, %u interfacce", total, full->bNumInterfaces);
	return STATUS_SUCCESS;
}

NTSTATUS xbt_usb_open(struct xbt_dev *dev)
{
	USBD_INTERFACE_LIST_ENTRY list[2];
	PUSB_INTERFACE_DESCRIPTOR ifd;
	PUSBD_INTERFACE_INFORMATION info;
	PURB urb;
	NTSTATUS st;
	ULONG i;

	if (!dev->usb.xfer) {
		dev->usb.xfer = ExAllocatePoolWithTag(NonPagedPoolNx, XBT_XFER_BUFSZ, XBT_POOL_TAG);
		if (!dev->usb.xfer)
			return STATUS_INSUFFICIENT_RESOURCES;
	}
	if (!dev->usb.cfgdesc) {
		st = get_config_descriptor(dev);
		if (!NT_SUCCESS(st)) {
			KLOG("USB: lettura configuration descriptor fallita 0x%08X", st);
			return st;
		}
	}
	ifd = USBD_ParseConfigurationDescriptorEx(dev->usb.cfgdesc, dev->usb.cfgdesc,
						  0, 0, -1, -1, -1);
	if (!ifd) {
		KLOG("USB: interfaccia 0 alt 0 non trovata");
		return STATUS_DEVICE_CONFIGURATION_ERROR;
	}
	list[0].InterfaceDescriptor = ifd;
	list[0].Interface = NULL;
	list[1].InterfaceDescriptor = NULL;
	list[1].Interface = NULL;
	urb = USBD_CreateConfigurationRequestEx(dev->usb.cfgdesc, list);
	if (!urb)
		return STATUS_INSUFFICIENT_RESOURCES;
	info = list[0].Interface;
	for (i = 0; i < info->NumberOfPipes; i++)
		info->Pipes[i].MaximumTransferSize = XBT_TS_REQSZ;
	st = submit_urb(dev, urb);
	if (!NT_SUCCESS(st)) {
		KLOG("USB: SELECT_CONFIGURATION fallita 0x%08X", st);
		ExFreePool(urb);
		return st;
	}
	dev->usb.cfg = urb->UrbSelectConfiguration.ConfigurationHandle;
	info = list[0].Interface;
	dev->usb.pipe_fw_out = NULL;
	dev->usb.pipe_ts_in = NULL;
	for (i = 0; i < info->NumberOfPipes; i++) {
		PUSBD_PIPE_INFORMATION p = &info->Pipes[i];

		KLOG("USB: pipe EP 0x%02X tipo %d maxpkt %u", p->EndpointAddress,
		     (int)p->PipeType, p->MaximumPacketSize);
		if (p->PipeType != UsbdPipeTypeBulk)
			continue;
		if (p->EndpointAddress == DIB0700_EP_FW_OUT)
			dev->usb.pipe_fw_out = p->PipeHandle;
		else if (p->EndpointAddress == DIB0700_EP_TS_IN)
			dev->usb.pipe_ts_in = p->PipeHandle;
	}
	ExFreePool(urb);
	if (!dev->usb.pipe_fw_out || !dev->usb.pipe_ts_in) {
		KLOG("USB: endpoint 0x01/0x82 mancanti");
		return STATUS_DEVICE_CONFIGURATION_ERROR;
	}
	return STATUS_SUCCESS;
}

void xbt_usb_close(struct xbt_dev *dev)
{
	dev->usb.pipe_fw_out = NULL;
	dev->usb.pipe_ts_in = NULL;
	dev->usb.cfg = NULL;
	if (dev->usb.cfgdesc) {
		ExFreePoolWithTag(dev->usb.cfgdesc, XBT_POOL_TAG);
		dev->usb.cfgdesc = NULL;
	}
	if (dev->usb.xfer) {
		ExFreePoolWithTag(dev->usb.xfer, XBT_POOL_TAG);
		dev->usb.xfer = NULL;
	}
}

/* ------------------------------------------------------------ lettore TS */

static NTSTATUS ts_complete(PDEVICE_OBJECT d, PIRP irp, PVOID ctx);

static NTSTATUS ts_submit(struct xbt_ts_req *r)
{
	struct xbt_dev *dev = r->dev;
	PIO_STACK_LOCATION sl;

	IoReuseIrp(r->irp, STATUS_NOT_SUPPORTED);
	RtlZeroMemory(r->urb, sizeof(URB));
	UsbBuildInterruptOrBulkTransferRequest(r->urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
					       dev->usb.pipe_ts_in, r->buf, NULL, XBT_TS_REQSZ,
					       USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK,
					       NULL);
	sl = IoGetNextIrpStackLocation(r->irp);
	sl->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
	sl->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
	sl->Parameters.Others.Argument1 = r->urb;
	IoSetCompletionRoutine(r->irp, ts_complete, r, TRUE, TRUE, TRUE);
	return IoCallDriver(dev->usb.ldo, r->irp);
}

static void ts_retire(struct xbt_dev *dev)
{
	if (InterlockedDecrement(&dev->usb.ts_active) == 0)
		KeSetEvent(&dev->usb.ts_idle, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS ts_complete(PDEVICE_OBJECT d, PIRP irp, PVOID ctx)
{
	struct xbt_ts_req *r = ctx;
	struct xbt_dev *dev = r->dev;
	NTSTATUS st = irp->IoStatus.Status;

	(void)d;
	if (NT_SUCCESS(st)) {
		ULONG n = r->urb->UrbBulkOrInterruptTransfer.TransferBufferLength;

		if (n && !dev->usb.ts_stopping)
			xbt_dev_ts_data(dev, r->buf, n);
	} else if (!dev->usb.ts_stopping) {
		/* errore di pipe: questa richiesta esce dal giro; il thread di
		 * lavoro riavvia il lettore a PASSIVE_LEVEL (reset della pipe) */
		InterlockedIncrement(&dev->usb.ts_errors);
	}
	if (!NT_SUCCESS(st) || dev->usb.ts_stopping || dev->usb.gone) {
		ts_retire(dev);
		return STATUS_MORE_PROCESSING_REQUIRED;
	}
	ts_submit(r);   /* l'esito arriva comunque da questa routine */
	return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS xbt_usb_ts_alloc(struct xbt_dev *dev)
{
	CCHAR stack = dev->usb.ldo->StackSize;
	int i;

	KeInitializeEvent(&dev->usb.ts_idle, NotificationEvent, TRUE);
	for (i = 0; i < XBT_TS_NREQ; i++) {
		struct xbt_ts_req *r = &dev->usb.ts[i];

		r->dev = dev;
		r->irp = IoAllocateIrp(stack, FALSE);
		r->urb = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(URB), XBT_POOL_TAG);
		r->buf = ExAllocatePoolWithTag(NonPagedPoolNx, XBT_TS_REQSZ, XBT_POOL_TAG);
		if (!r->irp || !r->urb || !r->buf) {
			xbt_usb_ts_free(dev);
			return STATUS_INSUFFICIENT_RESOURCES;
		}
	}
	return STATUS_SUCCESS;
}

void xbt_usb_ts_free(struct xbt_dev *dev)
{
	int i;

	for (i = 0; i < XBT_TS_NREQ; i++) {
		struct xbt_ts_req *r = &dev->usb.ts[i];

		if (r->irp)
			IoFreeIrp(r->irp);
		if (r->urb)
			ExFreePoolWithTag(r->urb, XBT_POOL_TAG);
		if (r->buf)
			ExFreePoolWithTag(r->buf, XBT_POOL_TAG);
		r->irp = NULL;
		r->urb = NULL;
		r->buf = NULL;
	}
}

/* Chiamare con il lettore fermo (ts_active == 0). */
NTSTATUS xbt_usb_ts_start(struct xbt_dev *dev)
{
	NTSTATUS st;
	int i;

	if (!dev->usb.ts[0].irp)
		return STATUS_INVALID_DEVICE_STATE;
	/* come WinUsb_ResetPipe in xbtprobe: pulisce un eventuale STALL */
	st = pipe_request(dev, URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL, dev->usb.pipe_ts_in);
	if (!NT_SUCCESS(st))
		KLOG("USB: reset pipe 0x82: 0x%08X (proseguo)", st);
	dev->usb.ts_stopping = 0;
	dev->usb.ts_errors = 0;
	KeClearEvent(&dev->usb.ts_idle);
	dev->usb.ts_active = XBT_TS_NREQ;
	for (i = 0; i < XBT_TS_NREQ; i++)
		ts_submit(&dev->usb.ts[i]);
	return STATUS_SUCCESS;
}

void xbt_usb_ts_stop(struct xbt_dev *dev)
{
	LARGE_INTEGER to;

	if (dev->usb.ts_active == 0)
		return;
	InterlockedExchange(&dev->usb.ts_stopping, 1);
	for (;;) {
		if (!dev->usb.gone)
			pipe_request(dev, URB_FUNCTION_ABORT_PIPE, dev->usb.pipe_ts_in);
		else {
			int i;

			for (i = 0; i < XBT_TS_NREQ; i++)
				IoCancelIrp(dev->usb.ts[i].irp);
		}
		to.QuadPart = -10000LL * 200;
		if (KeWaitForSingleObject(&dev->usb.ts_idle, Executive, KernelMode, FALSE, &to)
		    == STATUS_SUCCESS)
			break;
		/* una richiesta risottomessa dopo l'abort: ripeti */
	}
}
