// SPDX-License-Identifier: GPL-2.0-only
/*
 * klog.c - Log del driver.
 *
 * - Sempre: DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL) -> visibile con
 *   DebugView (Capture Kernel) o WinDbg senza modificare il registro.
 * - A PASSIVE_LEVEL: anche in coda al file \SystemRoot\Temp\xboxtuner.log
 *   (aperto e chiuso a ogni riga: robusto rispetto a crash e rimozioni).
 */
#include <stdarg.h>
#include "xbt_drv.h"

int __cdecl _vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int __cdecl _snprintf(char *buf, size_t n, const char *fmt, ...);

static KMUTEX g_log_lock;
static BOOLEAN g_log_ready;

void xbt_klog_init(void)
{
	KeInitializeMutex(&g_log_lock, 0);
	g_log_ready = TRUE;
}

void xbt_klog_close(void)
{
	g_log_ready = FALSE;
}

static void log_to_file(const char *line, ULONG len)
{
	UNICODE_STRING path;
	OBJECT_ATTRIBUTES oa;
	IO_STATUS_BLOCK iosb;
	HANDLE h;
	NTSTATUS st;

	RtlInitUnicodeString(&path, L"\\SystemRoot\\Temp\\xboxtuner.log");
	InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
				   NULL, NULL);
	st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
			  FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN_IF,
			  FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
	if (!NT_SUCCESS(st))
		return;
	ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)line, len, NULL, NULL);
	ZwClose(h);
}

static void vlog(const char *fmt, va_list ap)
{
	char line[512];
	int pre = 0, n;
	ULONG len;

	if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
		LARGE_INTEGER now, local;
		TIME_FIELDS tf;

		KeQuerySystemTime(&now);
		ExSystemTimeToLocalTime(&now, &local);
		RtlTimeToTimeFields(&local, &tf);
		pre = _snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u ",
				tf.Hour, tf.Minute, tf.Second, tf.Milliseconds);
		if (pre < 0)
			pre = 0;
	}
	n = _vsnprintf(line + pre, sizeof(line) - pre - 2, fmt, ap);
	if (n < 0 || n > (int)(sizeof(line) - pre - 2))
		n = (int)(sizeof(line) - pre - 2);     /* troncato */
	len = (ULONG)(pre + n);
	line[len] = 0;
	/* le righe del nucleo terminano gia' con \n; le altre no */
	if (len == 0 || line[len - 1] != '\n') {
		line[len++] = '\n';
		line[len] = 0;
	}
	DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "xboxtuner: %s", line + pre);

	if (g_log_ready && KeGetCurrentIrql() == PASSIVE_LEVEL) {
		KeWaitForSingleObject(&g_log_lock, Executive, KernelMode, FALSE, NULL);
		log_to_file(line, len);
		KeReleaseMutex(&g_log_lock, FALSE);
	}
}

void xbt_klog(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(fmt, ap);
	va_end(ap);
}

void xbt_klog_hal(void *ctx, const char *fmt, ...)
{
	va_list ap;

	(void)ctx;
	va_start(ap, fmt);
	vlog(fmt, ap);
	va_end(ap);
}
