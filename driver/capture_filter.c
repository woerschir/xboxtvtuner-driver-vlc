// SPDX-License-Identifier: GPL-2.0-only
/*
 * capture_filter.c - Filtro BDA "Xbox One TV Capture"
 * (KSCATEGORY_BDA_RECEIVER_COMPONENT).
 *
 *   [Transport in] (medium del tuner, nessun dato) -> [MPEG-2 TS out]
 *
 * Il pin d'uscita e' pin-centric: i completamenti bulk riempiono il ring buffer
 * e chiamano KsPinAttemptProcessing; Process copia nei frame KS. Senza
 * KSPIN_FLAG_GENERATE_MAPPINGS il minidriver deve impostare DataUsed
 * (documentazione KSSTREAM_HEADER).
 */
#include "xbt_drv.h"

extern const KS_DATARANGE_BDA_TRANSPORT xbt_transport_range;
extern const KSPIN_MEDIUM xbt_transport_medium;

static NTSTATUS cap_pin_create(PKSPIN pin, PIRP irp)
{
	(void)irp;
	pin->Context = xbt_dev_from_ks(KsPinGetDevice(pin));
	KLOG("capture: pin %lu creato (%s), formato %lu byte", pin->Id,
	     pin->Id ? "uscita TS" : "ingresso transport",
	     pin->ConnectionFormat ? pin->ConnectionFormat->FormatSize : 0);
	return STATUS_SUCCESS;
}

static NTSTATUS cap_pin_close(PKSPIN pin, PIRP irp)
{
	(void)irp;
	KLOG("capture: pin %lu chiuso", pin->Id);
	return STATUS_SUCCESS;
}

static NTSTATUS cap_filter_create(PKSFILTER filter, PIRP irp)
{
	(void)filter; (void)irp;
	KLOG("filtro capture creato");
	return STATUS_SUCCESS;
}

static NTSTATUS cap_pin_process(PKSPIN pin)
{
	struct xbt_dev *dev = pin->Context;
	PKSSTREAM_POINTER sp;

	sp = KsPinGetLeadingEdgeStreamPointer(pin, KSSTREAM_POINTER_STATE_LOCKED);
	while (sp) {
		PKSSTREAM_POINTER_OFFSET o = &sp->OffsetOut;
		ULONG n;

		n = xbt_ring_pop(&dev->ring, o->Data, o->Remaining);
		if (n == 0) {
			KsStreamPointerUnlock(sp, FALSE);
			return STATUS_PENDING;   /* riprende con KsPinAttemptProcessing */
		}
		sp->StreamHeader->DataUsed = o->Count - o->Remaining + n;
		/* a frame pieno AVStream passa al frame successivo e lo blocca */
		if (!NT_SUCCESS(KsStreamPointerAdvanceOffsets(sp, 0, n, FALSE)))
			return STATUS_PENDING;   /* nessun altro frame disponibile */
	}
	return STATUS_PENDING;
}

static NTSTATUS cap_pin_set_state(PKSPIN pin, KSSTATE to, KSSTATE from)
{
	struct xbt_dev *dev = pin->Context;

	KLOG("capture: stato %d -> %d", (int)from, (int)to);
	if (to == KSSTATE_RUN && from != KSSTATE_RUN)
		return xbt_dev_stream_start(dev, pin);
	if (from == KSSTATE_RUN && to != KSSTATE_RUN)
		xbt_dev_stream_stop(dev);
	return STATUS_SUCCESS;
}

static const KSPIN_DISPATCH cap_out_dispatch = {
	cap_pin_create,     /* Create */
	cap_pin_close,      /* Close */
	cap_pin_process,    /* Process */
	NULL,               /* Reset */
	NULL,               /* SetDataFormat */
	cap_pin_set_state,  /* SetDeviceState */
	NULL,               /* Connect */
	NULL,               /* Disconnect */
	NULL,               /* Clock */
	NULL                /* Allocator */
};

/* Formato verso il demultiplexer: STREAM / BDA_MPEG2_TRANSPORT / NONE. */
static const KSDATARANGE ts_out_range = {
	{
		sizeof(KSDATARANGE), 0, XBT_TS_FRAME_SIZE, 0,
		{ STATICGUIDOF(KSDATAFORMAT_TYPE_STREAM) },
		{ STATICGUIDOF(KSDATAFORMAT_SUBTYPE_BDA_MPEG2_TRANSPORT) },
		{ STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
	}
};

static const PKSDATARANGE ts_in_ranges[] = { (PKSDATARANGE)&xbt_transport_range };
static const PKSDATARANGE ts_out_ranges[] = { (PKSDATARANGE)&ts_out_range };

DECLARE_SIMPLE_FRAMING_EX(cap_framing,
			  STATICGUIDOF(KSMEMORY_TYPE_KERNEL_NONPAGED),
			  KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY |
			  KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY,
			  16, 0, XBT_TS_FRAME_SIZE, XBT_TS_FRAME_SIZE);

static const KSPIN_DISPATCH cap_in_dispatch = {
	cap_pin_create, cap_pin_close, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

static const KSPIN_DESCRIPTOR_EX cap_pins[] = {
	{       /* 0: ingresso dal tuner, collegato via medium */
		&cap_in_dispatch, NULL,
		{ 0, NULL, 1, &xbt_transport_medium, SIZEOF_ARRAY(ts_in_ranges), ts_in_ranges,
		  KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_BOTH,
		  &XBT_PINNAME_BDA_TRANSPORT, &XBT_PINNAME_BDA_TRANSPORT, { 0 } },
		KSPIN_FLAG_DO_NOT_USE_STANDARD_TRANSPORT |
		KSPIN_FLAG_FRAMES_NOT_REQUIRED_FOR_PROCESSING | KSPIN_FLAG_FIXED_FORMAT,
		1, 1, NULL, xbt_pin_intersect
	},
	{       /* 1: uscita TS */
		&cap_out_dispatch, NULL,
		{ 0, NULL, 0, NULL, SIZEOF_ARRAY(ts_out_ranges), ts_out_ranges,
		  KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_BOTH,
		  &XBT_PINNAME_BDA_TRANSPORT, &XBT_PINNAME_BDA_TRANSPORT, { 0 } },
		KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING | KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY |
		KSPIN_FLAG_FIXED_FORMAT,
		1, 1, &cap_framing, xbt_pin_intersect
	},
};

static const KSTOPOLOGY_CONNECTION cap_connections[] = {
	{ KSFILTER_NODE, 0, KSFILTER_NODE, 1 },
};

static const GUID cap_categories[] = {
	{ STATIC_XBT_KSCATEGORY_BDA_RECEIVER_COMPONENT },
};

static const KSFILTER_DISPATCH cap_filter_dispatch = { cap_filter_create, NULL, NULL, NULL };

const KSFILTER_DESCRIPTOR xbt_capture_descriptor = {
	&cap_filter_dispatch,
	NULL,
	KSFILTER_DESCRIPTOR_VERSION,
	0,
	&XBT_REF_CAPTURE,
	DEFINE_KSFILTER_PIN_DESCRIPTORS(cap_pins),
	DEFINE_KSFILTER_CATEGORIES(cap_categories),
	DEFINE_KSFILTER_NODE_DESCRIPTORS_NULL,
	DEFINE_KSFILTER_CONNECTIONS(cap_connections),
	NULL
};
