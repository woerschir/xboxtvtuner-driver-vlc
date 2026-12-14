// SPDX-License-Identifier: GPL-2.0-only
/*
 * guids.c - Istanze dei GUID.
 *
 * 1) ksguid.h fa si' che ogni DEFINE_GUIDSTRUCT degli header ks/ksmedia/bdamedia
 *    (mingw-w64) diventi una definizione (selectany) in questa unita'.
 * 2) GUID BDA pubblici assenti negli header mingw-w64. Valori incrociati su due
 *    fonti indipendenti (DirectShowLib Uuids.cs; header SDK citati dalla ricerca
 *    codice di GitHub; per COFDM anche Homer-Conferencing):
 *      KSNODE_BDA_RF_TUNER                71985F4C-1CA1-11D3-9CC8-00C04F7971E0
 *      KSNODE_BDA_COFDM_DEMODULATOR       2DAC6E05-EDBE-4B9C-B387-1B6FAD7D6495
 *      PINNAME_BDA_TRANSPORT              78216A81-CFA8-493E-9711-36A61C08BD9D
 *      KSCATEGORY_BDA_NETWORK_TUNER       71985F48-1CA1-11D3-9CC8-00C04F7971E0
 *      KSCATEGORY_BDA_RECEIVER_COMPONENT  FD0A5AF4-B41D-11D2-9C95-00C04F7971E0
 * 3) GUID del progetto (generati casualmente per questo driver; devono
 *    coincidere con quelli dell'INF).
 */
#include "xbt_drv.h"

const GUID XBT_KSNODE_BDA_RF_TUNER =
	{ 0x71985f4c, 0x1ca1, 0x11d3, { 0x9c, 0xc8, 0x00, 0xc0, 0x4f, 0x79, 0x71, 0xe0 } };
const GUID XBT_KSNODE_BDA_COFDM_DEMODULATOR =
	{ 0x2dac6e05, 0xedbe, 0x4b9c, { 0xb3, 0x87, 0x1b, 0x6f, 0xad, 0x7d, 0x64, 0x95 } };
const GUID XBT_PINNAME_BDA_TRANSPORT =
	{ 0x78216a81, 0xcfa8, 0x493e, { 0x97, 0x11, 0x36, 0xa6, 0x1c, 0x08, 0xbd, 0x9d } };
const GUID XBT_KSCATEGORY_BDA_NETWORK_TUNER =
	{ 0x71985f48, 0x1ca1, 0x11d3, { 0x9c, 0xc8, 0x00, 0xc0, 0x4f, 0x79, 0x71, 0xe0 } };
const GUID XBT_KSCATEGORY_BDA_RECEIVER_COMPONENT =
	{ 0xfd0a5af4, 0xb41d, 0x11d2, { 0x9c, 0x95, 0x00, 0xc0, 0x4f, 0x79, 0x71, 0xe0 } };

/* Medium che lega il pin Transport del tuner al pin d'ingresso del capture. */
const GUID XBT_MEDIUM_TRANSPORT =      /* 7CE1CAF8-9844-4C69-A9AF-A43529A9549A */
	{ 0x7ce1caf8, 0x9844, 0x4c69, { 0xa9, 0xaf, 0xa4, 0x35, 0x29, 0xa9, 0x54, 0x9a } };
/* Reference GUID (stringa di riferimento dell'interfaccia) dei due filtri. */
const GUID XBT_REF_TUNER =             /* C68E44B6-6AB6-4F48-AD9D-922473CAF313 */
	{ 0xc68e44b6, 0x6ab6, 0x4f48, { 0xad, 0x9d, 0x92, 0x24, 0x73, 0xca, 0xf3, 0x13 } };
const GUID XBT_REF_CAPTURE =           /* DB30446B-69AD-4BE3-9B93-6155D10E3611 */
	{ 0xdb30446b, 0x69ad, 0x4be3, { 0x9b, 0x93, 0x61, 0x55, 0xd1, 0x0e, 0x36, 0x11 } };

/* GUID dichiarati (extern) da bdamedia.h e usati nelle tabelle di automazione:
 * istanziati qui dalle forme STATIC_ dello stesso header. */
const GUID KSPROPSETID_BdaFrequencyFilter = { STATIC_KSPROPSETID_BdaFrequencyFilter };
const GUID KSPROPSETID_BdaSignalStats = { STATIC_KSPROPSETID_BdaSignalStats };
const GUID KSPROPSETID_BdaDigitalDemodulator = { STATIC_KSPROPSETID_BdaDigitalDemodulator };
const GUID KSPROPSETID_BdaTopology = { STATIC_KSPROPSETID_BdaTopology };
const GUID KSMETHODSETID_BdaChangeSync = { STATIC_KSMETHODSETID_BdaChangeSync };
const GUID KSMETHODSETID_BdaDeviceConfiguration = { STATIC_KSMETHODSETID_BdaDeviceConfiguration };
const GUID KSPROPSETID_BdaPinControl = { STATIC_KSPROPSETID_BdaPinControl };
