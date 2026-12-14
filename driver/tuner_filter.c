// SPDX-License-Identifier: GPL-2.0-only
/*
 * tuner_filter.c - Filtro BDA "Xbox One TV Tuner" (KSCATEGORY_BDA_NETWORK_TUNER).
 *
 *   [Antenna in] -> nodo 0 RF tuner -> nodo 1 COFDM demod -> [Transport out]
 *
 * Struttura secondo la documentazione Microsoft "Starting a BDA Minidriver",
 * "Mapping Connection Topology", "Configuring a BDA Filter", "Changing BDA
 * Filter Properties" (windows-driver-docs, CC-BY 4.0): descrittore iniziale con
 * il solo pin d'antenna, descrittore template con antenna + transport, pin
 * creati dal network provider con KSMETHOD_BDA_CREATE_PIN_FACTORY e collegati
 * con KSMETHOD_BDA_CREATE_TOPOLOGY.
 *
 * Le proprieta' dei nodi arrivano al pin che controlla il nodo (KSP_NODE):
 * frequenza/banda al pin antenna (nodo 0), demodulatore al pin transport
 * (nodo 1). Le impostazioni restano "in sospeso" fino a COMMIT_CHANGES, che
 * chiede la sintonia al thread di lavoro del dispositivo (device.c).
 */
#include "xbt_drv.h"

#define NODE_RF     0
#define NODE_DEMOD  1
#define PIN_ANTENNA 0
#define PIN_TRANSPORT 1

/*
 * ⚠️ IPOTESI (BDA_DESIGN.md §5): l'header bdamedia.h del WDK definirebbe
 * KSPROPERTY_BDA_PLP_NUMBER subito dopo KSPROPERTY_BDA_SIGNALTIMEOUTS (11).
 * Non verificato su un header ufficiale: se l'id reale e' diverso, questa voce
 * semplicemente non viene mai usata e il PLP resta automatico.
 */
#define XBT_KSPROPERTY_BDA_PLP_NUMBER_GUESS 12

#define N_DEMOD_PROPS 9   /* MODULATION_TYPE .. TRANSMISSION_MODE */

struct xbt_tuner_ctx {
	struct xbt_dev *dev;
	/* valori in sospeso (proprieta') */
	ULONG freq;               /* in unita' del moltiplicatore */
	ULONG mult;               /* Hz per unita'; 0/-1 = kHz */
	ULONG bw;                 /* MHz */
	ULONG plp;
	LONG demod[N_DEMOD_PROPS];
	BOOLEAN dirty;
	/* ultima richiesta inviata */
	BOOLEAN committed;
	struct xbt_tune_req last;
};

static struct xbt_tuner_ctx *ctx_from_irp(PIRP irp)
{
	PKSFILTER f = KsGetFilterFromIrp(irp);

	return f ? (struct xbt_tuner_ctx *)f->Context : NULL;
}

/* ------------------------------------------------------------ filtro */

static NTSTATUS tuner_create(PKSFILTER filter, PIRP irp)
{
	struct xbt_tuner_ctx *c;
	NTSTATUS st;
	int i;

	(void)irp;
	c = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*c), XBT_POOL_TAG);
	if (!c)
		return STATUS_INSUFFICIENT_RESOURCES;
	RtlZeroMemory(c, sizeof(*c));
	c->dev = xbt_dev_from_ks(KsFilterGetDevice(filter));
	c->freq = (ULONG)BDA_FREQUENCY_NOT_SET;
	c->mult = (ULONG)BDA_FREQUENCY_MULTIPLIER_NOT_SET;
	c->bw = (ULONG)-1;
	c->plp = XBT_PLP_AUTO;
	for (i = 0; i < N_DEMOD_PROPS; i++)
		c->demod[i] = -1;
	st = KsAddItemToObjectBag(filter->Bag, c, NULL);
	if (!NT_SUCCESS(st)) {
		ExFreePoolWithTag(c, XBT_POOL_TAG);
		return st;
	}
	filter->Context = c;
	st = BdaInitFilter(filter, &xbt_tuner_template);
	KLOG("filtro tuner creato: BdaInitFilter 0x%08X", st);
	return st;
}

static const KSFILTER_DISPATCH tuner_filter_dispatch = {
	tuner_create, NULL, NULL, NULL
};

/* ------------------------------------------------- change sync (metodi) */

static NTSTATUS m_start_changes(PIRP irp, PKSMETHOD m, PVOID data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	NTSTATUS st;

	(void)m;
	(void)data;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	st = BdaStartChanges(irp);
	c->dirty = FALSE;
	return st;
}

static NTSTATUS m_check_changes(PIRP irp, PKSMETHOD m, PVOID data)
{
	(void)m;
	(void)data;
	return BdaCheckChanges(irp);
}

static ULONG freq_khz_of(const struct xbt_tuner_ctx *c)
{
	ULONGLONG hz;
	ULONG mult = c->mult;

	if (c->freq == (ULONG)BDA_FREQUENCY_NOT_SET || c->freq == BDA_FREQUENCY_NOT_DEFINED)
		return 0;
	if (mult == (ULONG)BDA_FREQUENCY_MULTIPLIER_NOT_SET ||
	    mult == BDA_FREQUENCY_MULTIPLIER_NOT_DEFINED)
		mult = 1000;      /* default documentato: kHz */
	hz = (ULONGLONG)c->freq * mult;
	return (ULONG)(hz / 1000u);
}

static NTSTATUS m_commit_changes(PIRP irp, PKSMETHOD m, PVOID data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	struct xbt_tune_req r;
	NTSTATUS st;

	(void)m;
	(void)data;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	st = BdaCommitChanges(irp);
	if (!NT_SUCCESS(st))
		return st;
	c->dirty = FALSE;
	r.freq_khz = freq_khz_of(c);
	r.bw_mhz = (c->bw >= 5 && c->bw <= 8) ? c->bw : 8;
	r.plp = c->plp;
	if (r.freq_khz < 42000 || r.freq_khz > 1002000) {
		/* fuori dalla gamma del TDA18250 (42..1002 MHz): niente da sintonizzare */
		if (r.freq_khz)
			KLOG("commit: frequenza %lu kHz fuori gamma, ignorata", r.freq_khz);
		return STATUS_SUCCESS;
	}
	if (c->committed && RtlEqualMemory(&r, &c->last, sizeof(r)) && c->dev->tuned) {
		/* stessa sintonia: non si interrompe lo stream */
		return STATUS_SUCCESS;
	}
	c->last = r;
	c->committed = TRUE;
	KLOG("commit: %lu kHz, %lu MHz", r.freq_khz, r.bw_mhz);
	xbt_dev_request_tune(c->dev, &r);
	return STATUS_SUCCESS;
}

static NTSTATUS m_get_change_state(PIRP irp, PKSMETHOD m, PVOID data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	BDA_CHANGE_STATE *out = data;
	NTSTATUS st;

	(void)m;
	if (!c || !out)
		return STATUS_INVALID_PARAMETER;
	st = BdaGetChangeState(irp, out);
	if (NT_SUCCESS(st) && c->dirty)
		*out = BDA_CHANGES_PENDING;
	irp->IoStatus.Information = sizeof(*out);
	return st;
}

/* ------------------------------------------------------- proprieta' */

static NTSTATUS ret_ulong(PIRP irp, PVOID data, ULONG v)
{
	*(ULONG *)data = v;
	irp->IoStatus.Information = sizeof(ULONG);
	return STATUS_SUCCESS;
}

static NTSTATUS p_get_freq(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	return c ? ret_ulong(irp, data, c->freq) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS p_set_freq(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	c->freq = *data;
	c->dirty = TRUE;
	return STATUS_SUCCESS;
}

static NTSTATUS p_get_mult(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	return c ? ret_ulong(irp, data, c->mult) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS p_set_mult(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	c->mult = *data;
	c->dirty = TRUE;
	return STATUS_SUCCESS;
}

static NTSTATUS p_get_bw(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	return c ? ret_ulong(irp, data, c->bw) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS p_set_bw(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	c->bw = *data;
	c->dirty = TRUE;
	return STATUS_SUCCESS;
}

/* Proprieta' del demodulatore: memorizzate e restituite; il MN88472 rileva da
 * solo modulazione, FEC, guard interval e modo (TPS / L1). */
static NTSTATUS p_get_demod(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	ULONG id = p->Property.Id;

	if (!c || id >= N_DEMOD_PROPS)
		return STATUS_INVALID_PARAMETER;
	return ret_ulong(irp, data, (ULONG)c->demod[id]);
}

static NTSTATUS p_set_demod(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	ULONG id = p->Property.Id;

	if (!c || id >= N_DEMOD_PROPS)
		return STATUS_INVALID_PARAMETER;
	c->demod[id] = (LONG)*data;
	return STATUS_SUCCESS;
}

static NTSTATUS p_get_plp(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);

	(void)p;
	return c ? ret_ulong(irp, data, c->plp) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS p_set_plp(PIRP irp, PKSP_NODE p, PULONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	ULONG v = *data;

	(void)p;
	if (!c)
		return STATUS_INVALID_PARAMETER;
	/* BDA_PLP_ID_NOT_SET (-1) = automatico, come XBT_PLP_AUTO */
	c->plp = (v <= 255) ? v : XBT_PLP_AUTO;
	c->dirty = TRUE;
	KLOG("PLP impostato (proprieta' sperimentale id %d): %ld",
	     XBT_KSPROPERTY_BDA_PLP_NUMBER_GUESS, (LONG)v);
	return STATUS_SUCCESS;
}

/* Statistiche: nodo RF (0), demod (1) o pin (-1). */
static NTSTATUS p_get_stat(PIRP irp, PKSP_NODE p, PLONG data)
{
	struct xbt_tuner_ctx *c = ctx_from_irp(irp);
	struct xbt_status_cache s;
	LONG v;

	if (!c)
		return STATUS_INVALID_PARAMETER;
	xbt_dev_get_status(c->dev, &s);
	switch (p->Property.Id) {
	case KSPROPERTY_BDA_SIGNAL_STRENGTH:
		v = s.strength_pct;
		break;
	case KSPROPERTY_BDA_SIGNAL_QUALITY:
		v = s.quality_pct;
		break;
	case KSPROPERTY_BDA_SIGNAL_PRESENT:
		v = s.present || s.locked;
		break;
	case KSPROPERTY_BDA_SIGNAL_LOCKED:
		v = s.locked;
		break;
	case KSPROPERTY_BDA_SAMPLE_TIME:
		v = 500;       /* periodo di aggiornamento del thread di lavoro */
		break;
	default:
		return STATUS_NOT_SUPPORTED;
	}
	*data = v;
	irp->IoStatus.Information = sizeof(LONG);
	return STATUS_SUCCESS;
}

#define NODE_ITEM(id, get, set, size) \
	DEFINE_KSPROPERTY_ITEM(id, get, sizeof(KSP_NODE), size, set, NULL, 0, NULL, NULL, 0)

static DEFINE_KSPROPERTY_TABLE(rf_freq_props) {
	NODE_ITEM(KSPROPERTY_BDA_RF_TUNER_FREQUENCY, p_get_freq, p_set_freq, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_RF_TUNER_BANDWIDTH, p_get_bw, p_set_bw, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_RF_TUNER_FREQUENCY_MULTIPLIER, p_get_mult, p_set_mult, sizeof(ULONG)),
};

static DEFINE_KSPROPERTY_TABLE(rf_stat_props) {
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_STRENGTH, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_PRESENT, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_LOCKED, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SAMPLE_TIME, p_get_stat, NULL, sizeof(LONG)),
};

static DEFINE_KSPROPERTY_TABLE(demod_props) {
	NODE_ITEM(KSPROPERTY_BDA_MODULATION_TYPE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_INNER_FEC_TYPE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_INNER_FEC_RATE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_OUTER_FEC_TYPE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_OUTER_FEC_RATE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_SYMBOL_RATE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_SPECTRAL_INVERSION, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_GUARD_INTERVAL, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(KSPROPERTY_BDA_TRANSMISSION_MODE, p_get_demod, p_set_demod, sizeof(ULONG)),
	NODE_ITEM(XBT_KSPROPERTY_BDA_PLP_NUMBER_GUESS, p_get_plp, p_set_plp, sizeof(ULONG)),
};

static DEFINE_KSPROPERTY_TABLE(demod_stat_props) {
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_STRENGTH, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_QUALITY, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_PRESENT, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SIGNAL_LOCKED, p_get_stat, NULL, sizeof(LONG)),
	NODE_ITEM(KSPROPERTY_BDA_SAMPLE_TIME, p_get_stat, NULL, sizeof(LONG)),
};

static DEFINE_KSPROPERTY_SET_TABLE(rf_sets) {
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaFrequencyFilter, SIZEOF_ARRAY(rf_freq_props),
			      rf_freq_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaSignalStats, SIZEOF_ARRAY(rf_stat_props),
			      rf_stat_props, 0, NULL),
};

static DEFINE_KSPROPERTY_SET_TABLE(demod_sets) {
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaDigitalDemodulator, SIZEOF_ARRAY(demod_props),
			      demod_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaSignalStats, SIZEOF_ARRAY(demod_stat_props),
			      demod_stat_props, 0, NULL),
};

/* Tabelle dei nodi (elenco per il proxy BDA); gli stessi set sono sul pin che
 * controlla il nodo, dove arrivano davvero le richieste KSP_NODE. */
static DEFINE_KSAUTOMATION_TABLE(rf_automation) {
	DEFINE_KSAUTOMATION_PROPERTIES(rf_sets),
	DEFINE_KSAUTOMATION_METHODS_NULL,
	DEFINE_KSAUTOMATION_EVENTS_NULL
};

static DEFINE_KSAUTOMATION_TABLE(demod_automation) {
	DEFINE_KSAUTOMATION_PROPERTIES(demod_sets),
	DEFINE_KSAUTOMATION_METHODS_NULL,
	DEFINE_KSAUTOMATION_EVENTS_NULL
};

/* I pin espongono anche KSPROPSETID_BdaPinControl (id e tipo del pin), gestito
 * da bdasup; per i pin creati con BdaCreatePin la libreria lo aggiunge da se'. */
static DEFINE_KSPROPERTY_TABLE(pin_control_props) {
	DEFINE_KSPROPERTY_ITEM_BDA_PIN_ID(BdaPropertyGetPinControl, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_PIN_TYPE(BdaPropertyGetPinControl, NULL),
};

static DEFINE_KSPROPERTY_SET_TABLE(rf_pin_sets) {
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaFrequencyFilter, SIZEOF_ARRAY(rf_freq_props),
			      rf_freq_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaSignalStats, SIZEOF_ARRAY(rf_stat_props),
			      rf_stat_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaPinControl, SIZEOF_ARRAY(pin_control_props),
			      pin_control_props, 0, NULL),
};

static DEFINE_KSPROPERTY_SET_TABLE(demod_pin_sets) {
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaDigitalDemodulator, SIZEOF_ARRAY(demod_props),
			      demod_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaSignalStats, SIZEOF_ARRAY(demod_stat_props),
			      demod_stat_props, 0, NULL),
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaPinControl, SIZEOF_ARRAY(pin_control_props),
			      pin_control_props, 0, NULL),
};

static DEFINE_KSAUTOMATION_TABLE(rf_pin_automation) {
	DEFINE_KSAUTOMATION_PROPERTIES(rf_pin_sets),
	DEFINE_KSAUTOMATION_METHODS_NULL,
	DEFINE_KSAUTOMATION_EVENTS_NULL
};

static DEFINE_KSAUTOMATION_TABLE(demod_pin_automation) {
	DEFINE_KSAUTOMATION_PROPERTIES(demod_pin_sets),
	DEFINE_KSAUTOMATION_METHODS_NULL,
	DEFINE_KSAUTOMATION_EVENTS_NULL
};

/* ------------------------------------------------ automazione del filtro */

static DEFINE_KSPROPERTY_TABLE(topology_props) {
	DEFINE_KSPROPERTY_ITEM_BDA_NODE_TYPES(BdaPropertyNodeTypes, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_PIN_TYPES(BdaPropertyPinTypes, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_TEMPLATE_CONNECTIONS(BdaPropertyTemplateConnections, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_NODE_METHODS(BdaPropertyNodeMethods, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_NODE_PROPERTIES(BdaPropertyNodeProperties, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_NODE_EVENTS(BdaPropertyNodeEvents, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_CONTROLLING_PIN_ID(BdaPropertyGetControllingPinId, NULL),
	DEFINE_KSPROPERTY_ITEM_BDA_NODE_DESCRIPTORS(BdaPropertyNodeDescriptors, NULL),
};

static DEFINE_KSPROPERTY_SET_TABLE(filter_prop_sets) {
	DEFINE_KSPROPERTY_SET(&KSPROPSETID_BdaTopology, SIZEOF_ARRAY(topology_props),
			      topology_props, 0, NULL),
};

static DEFINE_KSMETHOD_TABLE(change_sync_methods) {
	DEFINE_KSMETHOD_ITEM_BDA_START_CHANGES(m_start_changes, NULL),
	DEFINE_KSMETHOD_ITEM_BDA_CHECK_CHANGES(m_check_changes, NULL),
	DEFINE_KSMETHOD_ITEM_BDA_COMMIT_CHANGES(m_commit_changes, NULL),
	DEFINE_KSMETHOD_ITEM_BDA_GET_CHANGE_STATE(m_get_change_state, NULL),
};

static DEFINE_KSMETHOD_TABLE(device_config_methods) {
	DEFINE_KSMETHOD_ITEM_BDA_CREATE_PIN_FACTORY(BdaMethodCreatePin, NULL),
	DEFINE_KSMETHOD_ITEM_BDA_DELETE_PIN_FACTORY(BdaMethodDeletePin, NULL),
	DEFINE_KSMETHOD_ITEM_BDA_CREATE_TOPOLOGY(BdaMethodCreateTopology, NULL),
};

static DEFINE_KSMETHOD_SET_TABLE(filter_method_sets) {
	DEFINE_KSMETHOD_SET(&KSMETHODSETID_BdaChangeSync, SIZEOF_ARRAY(change_sync_methods),
			    change_sync_methods, 0, NULL),
	DEFINE_KSMETHOD_SET(&KSMETHODSETID_BdaDeviceConfiguration,
			    SIZEOF_ARRAY(device_config_methods), device_config_methods, 0, NULL),
};

static DEFINE_KSAUTOMATION_TABLE(tuner_filter_automation) {
	DEFINE_KSAUTOMATION_PROPERTIES(filter_prop_sets),
	DEFINE_KSAUTOMATION_METHODS(filter_method_sets),
	DEFINE_KSAUTOMATION_EVENTS_NULL
};

/* ---------------------------------------------------------- pin e range */

static const KSDATARANGE antenna_range = {
	{
		sizeof(KSDATARANGE), 0, 0, 0,
		{ STATICGUIDOF(KSDATAFORMAT_TYPE_BDA_ANTENNA) },
		{ STATICGUIDOF(KSDATAFORMAT_SUBTYPE_NONE) },
		{ STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) }
	}
};

static const PKSDATARANGE antenna_ranges[] = { (PKSDATARANGE)&antenna_range };

/* Formato fra tuner e capture (documentazione "Connecting Between Pins of
 * Filters for BDA Minidrivers"): STREAM / TYPE_MPEG2_TRANSPORT / BDA_TRANSPORT. */
const KS_DATARANGE_BDA_TRANSPORT xbt_transport_range = {
	{ {
		sizeof(KS_DATARANGE_BDA_TRANSPORT), 0, 0, 0,
		{ STATICGUIDOF(KSDATAFORMAT_TYPE_STREAM) },
		{ STATICGUIDOF(KSDATAFORMAT_TYPE_MPEG2_TRANSPORT) },
		{ STATICGUIDOF(KSDATAFORMAT_SPECIFIER_BDA_TRANSPORT) }
	} },
	{ 188, XBT_TS_FRAME_SIZE, 0, 0 }
};

static const PKSDATARANGE transport_ranges[] = { (PKSDATARANGE)&xbt_transport_range };

const KSPIN_MEDIUM xbt_transport_medium = {
	{ { { STATIC_XBT_MEDIUM_TRANSPORT }, 0, 0 } }
};

/*
 * Intersezione dei formati. La documentazione di KSPIN_DESCRIPTOR_EX dice che,
 * con IntersectHandler NULL, AVStream gestisce da solo solo i range con
 * specifier KSDATAFORMAT_SPECIFIER_NONE: il range di trasporto BDA usa
 * KSDATAFORMAT_SPECIFIER_BDA_TRANSPORT, quindi serve un handler esplicito.
 * Tipo, sottotipo e specifier sono gia' garantiti uguali dal chiamante; il
 * formato restituito e' il nostro range (stessa disposizione in memoria di
 * KSDATAFORMAT, seguita da BDA_TRANSPORT_INFO per il trasporto).
 */
NTSTATUS xbt_pin_intersect(PVOID ctx, PIRP irp, PKSP_PIN pin, PKSDATARANGE range,
			   PKSDATARANGE ours, ULONG bufsz, PVOID data, PULONG datasz)
{
	ULONG need = ours->FormatSize;

	(void)ctx; (void)irp; (void)range;
	KLOG("intersezione: pin %lu, sottotipo %08lX, specifier %08lX, buffer %lu/%lu",
	     pin->PinId, ours->SubFormat.Data1, ours->Specifier.Data1, bufsz, need);
	*datasz = need;
	if (bufsz == 0)
		return STATUS_BUFFER_OVERFLOW;   /* richiesta della sola dimensione */
	if (bufsz < need)
		return STATUS_BUFFER_TOO_SMALL;
	RtlCopyMemory(data, ours, need);
	((PKSDATAFORMAT)data)->Flags = 0;
	((PKSDATAFORMAT)data)->Reserved = 0;
	return STATUS_SUCCESS;
}

static NTSTATUS tuner_pin_create(PKSPIN pin, PIRP irp)
{
	(void)irp;
	KLOG("tuner: pin %lu creato (%s)", pin->Id, pin->Id ? "transport" : "antenna");
	return STATUS_SUCCESS;
}

static NTSTATUS tuner_pin_close(PKSPIN pin, PIRP irp)
{
	(void)irp;
	KLOG("tuner: pin %lu chiuso", pin->Id);
	return STATUS_SUCCESS;
}

static const KSPIN_DISPATCH tuner_pin_dispatch = {
	tuner_pin_create, tuner_pin_close, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

#define BDA_PIN_FLAGS (KSPIN_FLAG_DO_NOT_USE_STANDARD_TRANSPORT | \
		       KSPIN_FLAG_FRAMES_NOT_REQUIRED_FOR_PROCESSING | \
		       KSPIN_FLAG_FIXED_FORMAT)

#define ANTENNA_PIN { \
	&tuner_pin_dispatch, &rf_pin_automation, \
	{ 0, NULL, 0, NULL, SIZEOF_ARRAY(antenna_ranges), antenna_ranges, \
	  KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_BOTH, NULL, NULL, { 0 } }, \
	BDA_PIN_FLAGS, 1, 0, NULL, xbt_pin_intersect }

#define TRANSPORT_PIN { \
	&tuner_pin_dispatch, &demod_pin_automation, \
	{ 0, NULL, 1, &xbt_transport_medium, SIZEOF_ARRAY(transport_ranges), transport_ranges, \
	  KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_BOTH, \
	  &XBT_PINNAME_BDA_TRANSPORT, &XBT_PINNAME_BDA_TRANSPORT, { 0 } }, \
	BDA_PIN_FLAGS, 1, 1, NULL, xbt_pin_intersect }

static const KSPIN_DESCRIPTOR_EX initial_pins[] = { ANTENNA_PIN };
static const KSPIN_DESCRIPTOR_EX template_pins[] = { ANTENNA_PIN, TRANSPORT_PIN };

static const KSNODE_DESCRIPTOR nodes[] = {
	{ &rf_automation, &XBT_KSNODE_BDA_RF_TUNER, NULL },             /* tipo 0 */
	{ &demod_automation, &XBT_KSNODE_BDA_COFDM_DEMODULATOR, NULL }, /* tipo 1 */
};

static const KSTOPOLOGY_CONNECTION template_connections[] = {
	{ KSFILTER_NODE, 0, NODE_RF, 0 },          /* antenna -> RF */
	{ NODE_RF, 1, NODE_DEMOD, 0 },             /* RF -> demod (giunto) */
	{ NODE_DEMOD, 1, KSFILTER_NODE, 1 },       /* demod -> transport */
};

static const ULONG antenna_transport_joints[] = { 1 };

static const BDA_PIN_PAIRING pin_pairings[] = {
	{ PIN_ANTENNA, PIN_TRANSPORT, 1, 1, 1, 1,
	  SIZEOF_ARRAY(antenna_transport_joints), antenna_transport_joints },
};

static const GUID tuner_categories[] = {
	{ STATIC_XBT_KSCATEGORY_BDA_NETWORK_TUNER },
};

const KSFILTER_DESCRIPTOR xbt_tuner_initial_descriptor = {
	&tuner_filter_dispatch,
	&tuner_filter_automation,
	KSFILTER_DESCRIPTOR_VERSION,
	0,
	&XBT_REF_TUNER,
	DEFINE_KSFILTER_PIN_DESCRIPTORS(initial_pins),
	DEFINE_KSFILTER_CATEGORIES(tuner_categories),
	DEFINE_KSFILTER_NODE_DESCRIPTORS_NULL,
	DEFINE_KSFILTER_DEFAULT_CONNECTIONS,
	NULL
};

static const KSFILTER_DESCRIPTOR tuner_template_descriptor = {
	&tuner_filter_dispatch,
	&tuner_filter_automation,
	KSFILTER_DESCRIPTOR_VERSION,
	0,
	&XBT_REF_TUNER,
	DEFINE_KSFILTER_PIN_DESCRIPTORS(template_pins),
	DEFINE_KSFILTER_CATEGORIES(tuner_categories),
	DEFINE_KSFILTER_NODE_DESCRIPTORS(nodes),
	DEFINE_KSFILTER_CONNECTIONS(template_connections),
	NULL
};

const BDA_FILTER_TEMPLATE xbt_tuner_template = {
	&tuner_template_descriptor,
	SIZEOF_ARRAY(pin_pairings),
	pin_pairings
};
