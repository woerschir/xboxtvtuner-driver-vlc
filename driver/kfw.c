// SPDX-License-Identifier: GPL-2.0-only
/*
 * kfw.c - Lettura dei file firmware (PASSIVE_LEVEL).
 *
 * Percorso: \SystemRoot\System32\drivers\<nome>
 *   dvb-usb-dib0700-1.20.fw   copiato dall'INF (CopyFiles, DestinationDirs 12)
 *   dvb-demod-mn88472-02.fw   copiato a mano dall'utente (licenza non chiarita,
 *                             non ridistribuito: RISKS.md)
 */
#include "xbt_drv.h"

#define XBT_FW_MAX (256u * 1024u)

NTSTATUS xbt_load_file(const WCHAR *name, UCHAR **data, SIZE_T *size)
{
	WCHAR pathbuf[160] = L"\\SystemRoot\\System32\\drivers\\";
	UNICODE_STRING path;
	OBJECT_ATTRIBUTES oa;
	IO_STATUS_BLOCK iosb;
	FILE_STANDARD_INFORMATION fsi;
	HANDLE h;
	NTSTATUS st;
	UCHAR *buf;
	ULONG len;
	SIZE_T i, j;

	*data = NULL;
	*size = 0;
	for (i = 0; pathbuf[i]; i++)
		;
	for (j = 0; name[j] && i < 159; j++, i++)
		pathbuf[i] = name[j];
	pathbuf[i] = 0;
	RtlInitUnicodeString(&path, pathbuf);
	InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
				   NULL, NULL);
	st = ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL,
			  FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
			  FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
	if (!NT_SUCCESS(st)) {
		KLOG("firmware: impossibile aprire %wZ (0x%08X)", &path, st);
		return st;
	}
	st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
	if (!NT_SUCCESS(st))
		goto out;
	if (fsi.EndOfFile.QuadPart <= 0 || fsi.EndOfFile.QuadPart > XBT_FW_MAX) {
		KLOG("firmware: dimensione non valida per %wZ", &path);
		st = STATUS_INVALID_IMAGE_FORMAT;
		goto out;
	}
	len = (ULONG)fsi.EndOfFile.QuadPart;
	buf = ExAllocatePoolWithTag(NonPagedPoolNx, len, XBT_POOL_TAG);
	if (!buf) {
		st = STATUS_INSUFFICIENT_RESOURCES;
		goto out;
	}
	st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, len, NULL, NULL);
	if (!NT_SUCCESS(st) || iosb.Information != len) {
		KLOG("firmware: lettura incompleta di %wZ (0x%08X)", &path, st);
		ExFreePoolWithTag(buf, XBT_POOL_TAG);
		if (NT_SUCCESS(st))
			st = STATUS_END_OF_FILE;
		goto out;
	}
	*data = buf;
	*size = len;
	KLOG("firmware: %wZ letto, %lu byte", &path, len);
out:
	ZwClose(h);
	return st;
}
