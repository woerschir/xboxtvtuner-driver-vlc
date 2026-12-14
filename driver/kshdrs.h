/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Intestazioni kernel (mingw-w64) nell'ordine che compila in C:
 * ksmedia.h usa TCHAR, non definito in modalita' kernel.
 */
#ifndef XBT_KSHDRS_H
#define XBT_KSHDRS_H

#include <ntddk.h>
#include <windef.h>
#ifndef TCHAR
typedef WCHAR TCHAR;
#endif
#include <ks.h>
#include <ksmedia.h>
#include <bdatypes.h>
#include <bdamedia.h>
#undef STDMETHODCALLTYPE
#include <bdasup.h>
#include <usb.h>
#include <usbdlib.h>
#include <usbioctl.h>

#define XBT_POOL_TAG 'TbbX'

#endif
