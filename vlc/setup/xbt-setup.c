// SPDX-License-Identifier: GPL-2.0-only
/*
 * xbt-setup.c - Helper dell'installer del plugin VLC (Windows x64).
 *
 * Associa il driver Microsoft WinUSB (winusb.sys, firmato da Microsoft e
 * presente in Windows) alla chiavetta 045E:02D5, cioe' quello che prima
 * l'utente faceva a mano con Zadig.
 *
 * Perche' serve un pacchetto driver:
 *   Windows non permette a un programma utente di parlare con un dispositivo
 *   USB che non ha un driver di funzione. La chiavetta non dichiara i
 *   descrittori Microsoft OS che fanno caricare WinUSB da solo (non verificato
 *   sul dispositivo: comunque il descrittore viene dalla ROM del DiB0700, non
 *   da noi), quindi serve un INF che dica "per USB\VID_045E&PID_02D5 usa
 *   winusb.inf". Windows installa un INF solo se il suo catalogo (.cat) e'
 *   firmato da un certificato di cui si fida.
 *
 * Come si ottiene la fiducia senza test-signing (stessa sequenza di libwdi /
 * Zadig, pki.c: CreateCat, SelfSignFile, DeletePrivateKey; qui riscritta da
 * zero sulle API documentate, nessun codice LGPL copiato):
 *   1. INF generato al momento (DriverVer = oggi) secondo il modello
 *      Microsoft "Writing a custom INF for WinUSB installation" (usbcon/
 *      winusb-installation.md): Include/Needs = winusb.inf / WINUSB.NT.
 *   2. Catalogo con l'hash dell'INF (CryptCATOpen, CryptCATPutMemberInfo...).
 *   3. Certificato autofirmato, solo "firma del codice", creato su QUESTO PC.
 *   4. Certificato aggiunto a "Autorita' radice" e "Autori attendibili" del
 *      computer locale; catalogo firmato (SignerSignEx).
 *   5. Chiave privata distrutta subito: il certificato non puo' firmare
 *      nient'altro, ne' qui ne' altrove.
 *   6. SetupCopyOEMInf + UpdateDriverForPlugAndPlayDevices.
 * Nessun file kernel nostro viene installato: winusb.sys e' quello di
 * Microsoft, quindi Secure Boot e firma dei driver restano attivi.
 *
 * Comandi (codice di uscita 0 = OK):
 *   xbt-setup driver-install     installa e associa WinUSB
 *   xbt-setup driver-uninstall   rimuove pacchetto, certificato e nodo
 *   xbt-setup fw-check <file>    0 = firmware MN88472 riconosciuto, 2 = no
 *   xbt-setup vlc-running        1 = vlc.exe in esecuzione
 *   xbt-setup device-status      0 = su WinUSB, 1 = altro driver/nessuno,
 *                                2 = non collegata
 * Il registro delle operazioni va in setup.log accanto all'eseguibile.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <mscat.h>
#include <mssip.h>
#include <setupapi.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#include "../../core/sha256.h"

#define HWID          L"USB\\VID_045E&PID_02D5"
#define DEVICE_NAME   L"Xbox One Digital TV Tuner (WinUSB)"
#define PROVIDER      L"xboxtuner-bda"
#define INF_NAME      L"xboxtuner-winusb.inf"
#define CAT_NAME      L"xboxtuner-winusb.cat"
/* GUID d'interfaccia proprio del progetto (generato a caso). Il plugin apre
 * comunque il dispositivo con GUID_DEVINTERFACE_USB_DEVICE (hal_winusb.c). */
#define IFACE_GUID    L"{6c0a3d52-8f1e-4b7a-9d35-2e4f7a1c9b60}"
#define REG_KEY       L"SOFTWARE\\XboxTunerVLC"
#define CERT_FRIENDLY L"Xbox One TV Tuner - WinUSB (certificato locale)"

/* ------------------------------------------------------------------ log */

static FILE *g_log;

static void log_open(void)
{
	wchar_t path[MAX_PATH], *s;

	if (!GetModuleFileNameW(NULL, path, MAX_PATH))
		return;
	s = wcsrchr(path, L'\\');
	if (!s)
		return;
	wcscpy(s + 1, L"setup.log");
	g_log = _wfopen(path, L"a, ccs=UTF-8");
}

static void xlog(const wchar_t *fmt, ...)
{
	va_list ap;
	SYSTEMTIME st;

	if (!g_log)
		return;
	GetLocalTime(&st);
	fwprintf(g_log, L"%04u-%02u-%02u %02u:%02u:%02u  ", st.wYear, st.wMonth, st.wDay,
		 st.wHour, st.wMinute, st.wSecond);
	va_start(ap, fmt);
	vfwprintf(g_log, fmt, ap);
	va_end(ap);
	fputwc(L'\n', g_log);
	fflush(g_log);
}

static void log_err(const wchar_t *what)
{
	DWORD e = GetLastError();
	wchar_t msg[256] = L"";

	FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0,
		       msg, 256, NULL);
	xlog(L"ERRORE %ls: 0x%08lx %ls", what, (unsigned long)e, msg);
}

/* ------------------------------------------------------------- registro */

static void reg_set(const wchar_t *name, const wchar_t *val)
{
	HKEY k;

	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
			    NULL, &k, NULL) == ERROR_SUCCESS) {
		RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)val,
			       (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
		RegCloseKey(k);
	}
}

static int reg_get(const wchar_t *name, wchar_t *out, DWORD cch)
{
	DWORD cb = cch * sizeof(wchar_t), type;
	HKEY k;
	LONG r;

	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k))
		return -1;
	r = RegQueryValueExW(k, name, NULL, &type, (BYTE *)out, &cb);
	RegCloseKey(k);
	if (r || type != REG_SZ)
		return -1;
	out[cch - 1] = 0;
	return 0;
}

/* --------------------------------------------------------------- utilita' */

static int exe_dir(wchar_t *out, size_t cch)
{
	wchar_t *s;

	if (!GetModuleFileNameW(NULL, out, (DWORD)cch))
		return -1;
	s = wcsrchr(out, L'\\');
	if (!s)
		return -1;
	*s = 0;
	return 0;
}

static int write_utf16_file(const wchar_t *path, const wchar_t *text)
{
	HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD n;
	static const BYTE bom[2] = { 0xff, 0xfe };
	BOOL ok;

	if (h == INVALID_HANDLE_VALUE) {
		log_err(L"CreateFile INF");
		return -1;
	}
	ok = WriteFile(h, bom, 2, &n, NULL) &&
	     WriteFile(h, text, (DWORD)(wcslen(text) * sizeof(wchar_t)), &n, NULL);
	CloseHandle(h);
	return ok ? 0 : -1;
}

/* ------------------------------------------------------------------ INF */

static int make_inf(const wchar_t *path)
{
	SYSTEMTIME st;
	wchar_t buf[4096];

	GetLocalTime(&st);
	/* DriverVer con la data di oggi: in caso di piu' pacchetti per lo stesso
	 * ID (per esempio il driver BDA di prova) Windows preferisce il piu'
	 * recente, a parita' di firma. */
	swprintf(buf, sizeof(buf) / sizeof(buf[0]),
		L"; " INF_NAME L" - generato da xbt-setup su questo computer\r\n"
		L"; Associa il driver Microsoft WinUSB alla Xbox One Digital TV Tuner.\r\n"
		L"; Modello: Microsoft, \"Writing a custom INF for WinUSB installation\".\r\n"
		L"\r\n"
		L"[Version]\r\n"
		L"Signature   = \"$Windows NT$\"\r\n"
		L"Class       = USBDevice\r\n"
		L"ClassGUID   = {88BAE032-5A81-49f0-BC3D-A4FF138216D6}\r\n"
		L"Provider    = %%ProviderName%%\r\n"
		L"CatalogFile = " CAT_NAME L"\r\n"
		L"DriverVer   = %02u/%02u/%04u,0.4.0.0\r\n"
		L"PnpLockdown = 1\r\n"
		L"\r\n"
		L"[Manufacturer]\r\n"
		L"%%ProviderName%% = Standard,NTamd64,NTarm64\r\n"
		L"\r\n"
		L"[Standard.NTamd64]\r\n"
		L"%%DeviceName%% = USB_Install, " HWID L"\r\n"
		L"\r\n"
		L"[Standard.NTarm64]\r\n"
		L"%%DeviceName%% = USB_Install, " HWID L"\r\n"
		L"\r\n"
		L"[USB_Install]\r\n"
		L"Include = winusb.inf\r\n"
		L"Needs   = WINUSB.NT\r\n"
		L"\r\n"
		L"[USB_Install.Services]\r\n"
		L"Include = winusb.inf\r\n"
		L"Needs   = WINUSB.NT.Services\r\n"
		L"\r\n"
		L"[USB_Install.HW]\r\n"
		L"AddReg = Dev_AddReg\r\n"
		L"\r\n"
		L"[Dev_AddReg]\r\n"
		L"HKR,,DeviceInterfaceGUIDs,0x10000,\"" IFACE_GUID L"\"\r\n"
		L"\r\n"
		L"[Strings]\r\n"
		L"ProviderName = \"" PROVIDER L"\"\r\n"
		L"DeviceName   = \"" DEVICE_NAME L"\"\r\n",
		st.wMonth, st.wDay, st.wYear);
	return write_utf16_file(path, buf);
}

/* -------------------------------------------------------------- catalogo */

/* Tipo di soggetto "file piatto" (INF) e versione 0x200 dei membri: valori
 * dei cataloghi prodotti da Inf2Cat, gli stessi che usa libwdi. */
static const GUID SUBJ_FLAT = { 0xDE351A42, 0x8E59, 0x11D0,
				{ 0x8C, 0x47, 0x00, 0xC0, 0x4F, 0xC2, 0x95, 0xEE } };

static int put_attr_cat(HANDLE cat, const wchar_t *name, const wchar_t *val)
{
	return CryptCATPutCatAttrInfo(cat, (LPWSTR)name,
		CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
		(DWORD)((wcslen(val) + 1) * sizeof(wchar_t)), (BYTE *)val) ? 0 : -1;
}

static int put_attr_member(HANDLE cat, CRYPTCATMEMBER *m, const wchar_t *name, const wchar_t *val)
{
	return CryptCATPutAttrInfo(cat, m, (LPWSTR)name,
		CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
		(DWORD)((wcslen(val) + 1) * sizeof(wchar_t)), (BYTE *)val) ? 0 : -1;
}

static int make_cat(const wchar_t *cat_path, const wchar_t *inf_path)
{
	/* OSAttr: l'elenco di libwdi (in uso da anni anche su Windows 10/11)
	 * piu' 6.2, 6.3 e 10.0 come li scrive Inf2Cat. */
	static const wchar_t os_attr[] = L"2:5.1,2:5.2,2:6.0,2:6.1,2:6.2,2:6.3,2:10.0";
	static const wchar_t os_list[] = L"10_X64,10_ARM64";
	wchar_t hwid_lc[64], tag[41], fname[] = INF_NAME;
	BYTE hash[20], link_enc[64];
	DWORD cb_hash = sizeof(hash), cb_link = sizeof(link_enc);
	HCRYPTPROV prov = 0;
	HANDLE cat = INVALID_HANDLE_VALUE, f;
	SPC_LINK link;
	SIP_INDIRECT_DATA sip;
	CRYPTCATMEMBER *m;
	int ret = -1, i;

	f = CreateFileW(inf_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		log_err(L"apertura INF");
		return -1;
	}
	if (!CryptCATAdminCalcHashFromFileHandle(f, &cb_hash, hash, 0) || cb_hash != 20) {
		log_err(L"hash INF");
		CloseHandle(f);
		return -1;
	}
	CloseHandle(f);
	for (i = 0; i < 20; i++)
		swprintf(tag + 2 * i, 3, L"%02X", hash[i]);

	if (!CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
		log_err(L"CryptAcquireContext (catalogo)");
		return -1;
	}
	DeleteFileW(cat_path);
	cat = CryptCATOpen((LPWSTR)cat_path, CRYPTCAT_OPEN_CREATENEW, prov, 0, 0);
	if (cat == INVALID_HANDLE_VALUE) {
		log_err(L"CryptCATOpen");
		goto out;
	}
	wcscpy(hwid_lc, HWID);
	_wcslwr(hwid_lc);
	if (put_attr_cat(cat, L"HWID1", hwid_lc) || put_attr_cat(cat, L"OS", os_list)) {
		log_err(L"attributi del catalogo");
		goto out;
	}

	/* Membro per l'INF: hash SHA-1 del file, collegamento "<<<Obsolete>>>"
	 * codificato come SPC_CAB_DATA (formato dei cataloghi di Inf2Cat). */
	link.dwLinkChoice = SPC_FILE_LINK_CHOICE;
	link.pwszFile = (LPWSTR)L"<<<Obsolete>>>";
	if (!CryptEncodeObject(X509_ASN_ENCODING, SPC_CAB_DATA_OBJID, &link, link_enc, &cb_link)) {
		log_err(L"codifica SPC_LINK");
		goto out;
	}
	memset(&sip, 0, sizeof(sip));
	sip.Data.pszObjId = (LPSTR)SPC_CAB_DATA_OBJID;
	sip.Data.Value.cbData = cb_link;
	sip.Data.Value.pbData = link_enc;
	sip.DigestAlgorithm.pszObjId = (LPSTR)szOID_OIWSEC_sha1;
	sip.Digest.cbData = cb_hash;
	sip.Digest.pbData = hash;
	_wcslwr(fname);
	m = CryptCATPutMemberInfo(cat, NULL, tag, (GUID *)&SUBJ_FLAT, 0x200, sizeof(sip), (BYTE *)&sip);
	if (!m || put_attr_member(cat, m, L"File", fname) || put_attr_member(cat, m, L"OSAttr", os_attr)) {
		log_err(L"membro del catalogo");
		goto out;
	}
	if (!CryptCATPersistStore(cat)) {
		log_err(L"CryptCATPersistStore");
		goto out;
	}
	xlog(L"catalogo creato (hash INF %ls)", tag);
	ret = 0;
out:
	if (cat != INVALID_HANDLE_VALUE)
		CryptCATClose(cat);
	if (prov)
		CryptReleaseContext(prov, 0);
	return ret;
}

/* --------------------------------------------------- firma (mssign32.dll)
 * Strutture e costanti da learn.microsoft.com, "SignerSignEx function" e
 * strutture collegate (mingw-w64 ha la libreria ma non l'header). */
typedef struct {
	DWORD cbSize;
	LPCWSTR pwszFileName;
	HANDLE hFile;
} XSIGNER_FILE_INFO;

typedef struct {
	DWORD cbSize;
	DWORD *pdwIndex;
	DWORD dwSubjectChoice;
	union {
		XSIGNER_FILE_INFO *pSignerFileInfo;
		void *pSignerBlobInfo;
	};
} XSIGNER_SUBJECT_INFO;

typedef struct {
	DWORD cbSize;
	PCCERT_CONTEXT pSigningCert;
	DWORD dwCertPolicy;
	HCERTSTORE hCertStore;
} XSIGNER_CERT_STORE_INFO;

typedef struct {
	DWORD cbSize;
	DWORD dwCertChoice;
	union {
		LPCWSTR pwszSpcFile;
		XSIGNER_CERT_STORE_INFO *pCertStoreInfo;
		void *pSpcChainInfo;
	};
	HWND hwnd;
} XSIGNER_CERT;

typedef struct {
	DWORD cbSize;
	ALG_ID algidHash;
	DWORD dwAttrChoice;
	union {
		void *pAttrAuthcode;
	};
	PCRYPT_ATTRIBUTES psAuthenticated;
	PCRYPT_ATTRIBUTES psUnauthenticated;
} XSIGNER_SIGNATURE_INFO;

typedef struct {
	DWORD cbSize;
	DWORD cbBlob;
	BYTE *pbBlob;
} XSIGNER_CONTEXT;

#define XSIGNER_SUBJECT_FILE      0x01
#define XSIGNER_CERT_STORE        0x02
#define XSIGNER_CERT_POLICY_CHAIN 0x02
#define XSIGNER_NO_ATTR           0x00

typedef HRESULT (WINAPI *SignerSignEx_t)(DWORD, XSIGNER_SUBJECT_INFO *, XSIGNER_CERT *,
	XSIGNER_SIGNATURE_INFO *, void *, LPCWSTR, PCRYPT_ATTRIBUTES, void *, XSIGNER_CONTEXT **);
typedef HRESULT (WINAPI *SignerFreeSignerContext_t)(XSIGNER_CONTEXT *);

static wchar_t g_container[64];

static PCCERT_CONTEXT make_cert(void)
{
	wchar_t subject[160], host[MAX_COMPUTERNAME_LENGTH + 1] = L"PC";
	DWORD cch = MAX_COMPUTERNAME_LENGTH + 1;
	LPSTR eku_oid = (LPSTR)szOID_PKIX_KP_CODE_SIGNING;
	CERT_ENHKEY_USAGE eku = { 1, &eku_oid };
	CERT_BASIC_CONSTRAINTS2_INFO bc = { FALSE, FALSE, 0 };
	BYTE eku_enc[64], bc_enc[32];
	DWORD cb_eku = sizeof(eku_enc), cb_bc = sizeof(bc_enc);
	CERT_EXTENSION ext[2];
	CERT_EXTENSIONS exts = { 2, ext };
	CERT_NAME_BLOB name = { 0, NULL };
	CRYPT_KEY_PROV_INFO kpi;
	CRYPT_ALGORITHM_IDENTIFIER alg;
	SYSTEMTIME start, end;
	HCRYPTPROV prov = 0;
	HCRYPTKEY key = 0;
	PCCERT_CONTEXT cert = NULL;
	GUID g;

	GetComputerNameW(host, &cch);
	CoCreateGuid(&g);
	swprintf(g_container, 64, L"xboxtuner-setup-%08lx%04x", (unsigned long)g.Data1, g.Data2);
	/* Il nome distingue i certificati di computer diversi: non serve a
	 * nient'altro che a riconoscerlo in certlm.msc. */
	swprintf(subject, 160, L"CN=\"Xbox One TV Tuner WinUSB (%ls)\", O=xboxtuner-bda", host);

	if (!CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, eku_enc, &cb_eku) ||
	    !CryptEncodeObject(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &bc, bc_enc, &cb_bc)) {
		log_err(L"codifica estensioni");
		return NULL;
	}
	/* Solo firma del codice (critica), e non e' una CA. */
	ext[0].pszObjId = (LPSTR)szOID_ENHANCED_KEY_USAGE;
	ext[0].fCritical = TRUE;
	ext[0].Value.cbData = cb_eku;
	ext[0].Value.pbData = eku_enc;
	ext[1].pszObjId = (LPSTR)szOID_BASIC_CONSTRAINTS2;
	ext[1].fCritical = TRUE;
	ext[1].Value.cbData = cb_bc;
	ext[1].Value.pbData = bc_enc;

	if (!CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, NULL, &name.cbData, NULL) ||
	    !(name.pbData = malloc(name.cbData)) ||
	    !CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, name.pbData, &name.cbData, NULL)) {
		log_err(L"CertStrToName");
		goto out;
	}
	if (!CryptAcquireContextW(&prov, g_container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES,
				  CRYPT_NEWKEYSET | CRYPT_MACHINE_KEYSET | CRYPT_SILENT)) {
		log_err(L"creazione contenitore chiave");
		goto out;
	}
	if (!CryptGenKey(prov, AT_SIGNATURE, (3072u << 16), &key)) {
		log_err(L"CryptGenKey");
		goto out;
	}
	memset(&kpi, 0, sizeof(kpi));
	kpi.pwszContainerName = g_container;
	kpi.pwszProvName = (LPWSTR)MS_ENH_RSA_AES_PROV_W;
	kpi.dwProvType = PROV_RSA_AES;
	kpi.dwFlags = CRYPT_MACHINE_KEYSET;
	kpi.dwKeySpec = AT_SIGNATURE;
	memset(&alg, 0, sizeof(alg));
	alg.pszObjId = (LPSTR)szOID_RSA_SHA256RSA;
	GetSystemTime(&start);
	start.wYear -= 1;      /* margine per orologi indietro */
	if (start.wMonth == 2 && start.wDay == 29)
		start.wDay = 28;
	end = start;
	end.wYear += 31;       /* senza marca temporale la firma vale finche' vale il certificato */
	cert = CertCreateSelfSignCertificate(0, &name, 0, &kpi, &alg, &start, &end, &exts);
	if (!cert)
		log_err(L"CertCreateSelfSignCertificate");
	else
		xlog(L"certificato creato: %ls", subject);
out:
	free(name.pbData);
	if (key)
		CryptDestroyKey(key);
	if (prov)
		CryptReleaseContext(prov, 0);
	return cert;
}

static void delete_private_key(void)
{
	HCRYPTPROV p;

	if (!g_container[0])
		return;
	if (CryptAcquireContextW(&p, g_container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES,
				 CRYPT_DELETEKEYSET | CRYPT_MACHINE_KEYSET | CRYPT_SILENT))
		xlog(L"chiave privata distrutta");
	else
		log_err(L"distruzione chiave privata");
	g_container[0] = 0;
}

static int add_to_store(PCCERT_CONTEXT cert, const wchar_t *store_name)
{
	HCERTSTORE s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
				     CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
	PCCERT_CONTEXT added = NULL;
	CRYPT_DATA_BLOB fn = { (DWORD)sizeof(CERT_FRIENDLY), (BYTE *)CERT_FRIENDLY };
	int ret = -1;

	if (!s) {
		log_err(store_name);
		return -1;
	}
	/* Solo i byte del certificato: la copia nell'archivio non punta alla chiave. */
	if (CertAddEncodedCertificateToStore(s, X509_ASN_ENCODING, cert->pbCertEncoded,
					     cert->cbCertEncoded, CERT_STORE_ADD_REPLACE_EXISTING, &added)) {
		CertSetCertificateContextProperty(added, CERT_FRIENDLY_NAME_PROP_ID, 0, &fn);
		CertFreeCertificateContext(added);
		ret = 0;
	} else {
		log_err(store_name);
	}
	CertCloseStore(s, 0);
	return ret;
}

static void remove_from_store(const BYTE thumb[20], const wchar_t *store_name)
{
	HCERTSTORE s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
				     CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
	CRYPT_HASH_BLOB hb = { 20, (BYTE *)thumb };
	PCCERT_CONTEXT c;

	if (!s)
		return;
	while ((c = CertFindCertificateInStore(s, X509_ASN_ENCODING, 0, CERT_FIND_SHA1_HASH, &hb, NULL))) {
		if (CertDeleteCertificateFromStore(c))  /* libera anche c */
			xlog(L"certificato rimosso da %ls", store_name);
		else
			break;
	}
	CertCloseStore(s, 0);
}

static int sign_file(PCCERT_CONTEXT cert, const wchar_t *path)
{
	HMODULE m = LoadLibraryExW(L"mssign32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	SignerSignEx_t sign;
	SignerFreeSignerContext_t freectx;
	XSIGNER_FILE_INFO fi = { sizeof(fi), path, NULL };
	DWORD index = 0;
	XSIGNER_SUBJECT_INFO si;
	XSIGNER_CERT_STORE_INFO csi = { sizeof(csi), cert, XSIGNER_CERT_POLICY_CHAIN, NULL };
	XSIGNER_CERT sc;
	XSIGNER_SIGNATURE_INFO sig;
	XSIGNER_CONTEXT *ctx = NULL;
	/* Attributi Authenticode come signtool: tipo "individuale" e nome. */
	LPSTR purpose = (LPSTR)SPC_INDIVIDUAL_SP_KEY_PURPOSE_OBJID;
	SPC_STATEMENT_TYPE stype = { 1, &purpose };
	SPC_SP_OPUS_INFO opus = { L"Xbox One TV Tuner WinUSB", NULL, NULL };
	BYTE stype_enc[64], opus_enc[128];
	DWORD cb_stype = sizeof(stype_enc), cb_opus = sizeof(opus_enc);
	CRYPT_ATTR_BLOB b_stype, b_opus;
	CRYPT_ATTRIBUTE attrs[2];
	CRYPT_ATTRIBUTES aa = { 2, attrs };
	HRESULT hr;

	if (!m) {
		log_err(L"mssign32.dll");
		return -1;
	}
	sign = (SignerSignEx_t)(void *)GetProcAddress(m, "SignerSignEx");
	freectx = (SignerFreeSignerContext_t)(void *)GetProcAddress(m, "SignerFreeSignerContext");
	if (!sign || !freectx) {
		log_err(L"SignerSignEx");
		FreeLibrary(m);
		return -1;
	}
	if (!CryptEncodeObject(X509_ASN_ENCODING, SPC_STATEMENT_TYPE_OBJID, &stype, stype_enc, &cb_stype) ||
	    !CryptEncodeObject(X509_ASN_ENCODING, SPC_SP_OPUS_INFO_OBJID, &opus, opus_enc, &cb_opus)) {
		log_err(L"codifica attributi Authenticode");
		FreeLibrary(m);
		return -1;
	}
	b_stype.cbData = cb_stype;
	b_stype.pbData = stype_enc;
	b_opus.cbData = cb_opus;
	b_opus.pbData = opus_enc;
	attrs[0].pszObjId = (LPSTR)SPC_STATEMENT_TYPE_OBJID;
	attrs[0].cValue = 1;
	attrs[0].rgValue = &b_stype;
	attrs[1].pszObjId = (LPSTR)SPC_SP_OPUS_INFO_OBJID;
	attrs[1].cValue = 1;
	attrs[1].rgValue = &b_opus;

	memset(&si, 0, sizeof(si));
	si.cbSize = sizeof(si);
	si.pdwIndex = &index;
	si.dwSubjectChoice = XSIGNER_SUBJECT_FILE;
	si.pSignerFileInfo = &fi;
	memset(&sc, 0, sizeof(sc));
	sc.cbSize = sizeof(sc);
	sc.dwCertChoice = XSIGNER_CERT_STORE;
	sc.pCertStoreInfo = &csi;
	memset(&sig, 0, sizeof(sig));
	sig.cbSize = sizeof(sig);
	sig.algidHash = CALG_SHA_256;
	sig.dwAttrChoice = XSIGNER_NO_ATTR;
	sig.psAuthenticated = &aa;

	hr = sign(0, &si, &sc, &sig, NULL, NULL, NULL, NULL, &ctx);
	if (ctx)
		freectx(ctx);
	FreeLibrary(m);
	if (hr != S_OK) {
		SetLastError((DWORD)hr);
		log_err(L"SignerSignEx");
		return -1;
	}
	xlog(L"catalogo firmato");
	return 0;
}

/* ------------------------------------------------------------ dispositivi */

/* Visita i dispositivi (anche scollegati se all != 0) con il nostro ID. */
typedef int (*dev_cb)(HDEVINFO set, SP_DEVINFO_DATA *d, void *arg);

static int has_our_hwid(HDEVINFO set, SP_DEVINFO_DATA *d)
{
	wchar_t ids[1024];
	DWORD type;
	const wchar_t *p;

	memset(ids, 0, sizeof(ids));
	if (!SetupDiGetDeviceRegistryPropertyW(set, d, SPDRP_HARDWAREID, &type, (BYTE *)ids,
					       sizeof(ids) - 2 * sizeof(wchar_t), NULL))
		return 0;
	for (p = ids; *p; p += wcslen(p) + 1)
		if (!_wcsicmp(p, HWID) || !_wcsnicmp(p, HWID L"&", wcslen(HWID) + 1))
			return 1;
	return 0;
}

static int for_each_dev(int all, dev_cb cb, void *arg)
{
	HDEVINFO set = SetupDiGetClassDevsW(NULL, L"USB", NULL, DIGCF_ALLCLASSES | (all ? 0 : DIGCF_PRESENT));
	SP_DEVINFO_DATA d;
	DWORD i;
	int n = 0;

	if (set == INVALID_HANDLE_VALUE)
		return 0;
	d.cbSize = sizeof(d);
	for (i = 0; SetupDiEnumDeviceInfo(set, i, &d); i++)
		if (has_our_hwid(set, &d)) {
			n++;
			if (cb && cb(set, &d, arg))
				break;
		}
	SetupDiDestroyDeviceInfoList(set);
	return n;
}

static int get_service(HDEVINFO set, SP_DEVINFO_DATA *d, wchar_t *out, DWORD cch)
{
	DWORD type;

	out[0] = 0;
	return SetupDiGetDeviceRegistryPropertyW(set, d, SPDRP_SERVICE, &type, (BYTE *)out,
						 cch * sizeof(wchar_t), NULL) ? 0 : -1;
}

static int get_inf_path(HDEVINFO set, SP_DEVINFO_DATA *d, wchar_t *out, DWORD cch)
{
	HKEY k = SetupDiOpenDevRegKey(set, d, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
	DWORD cb = cch * sizeof(wchar_t), type;
	LONG r;

	out[0] = 0;
	if (k == INVALID_HANDLE_VALUE)
		return -1;
	r = RegQueryValueExW(k, L"InfPath", NULL, &type, (BYTE *)out, &cb);
	RegCloseKey(k);
	out[cch - 1] = 0;
	return r ? -1 : 0;
}

static int cb_log(HDEVINFO set, SP_DEVINFO_DATA *d, void *arg)
{
	wchar_t svc[64], inf[MAX_PATH];

	(void)arg;
	get_service(set, d, svc, 64);
	get_inf_path(set, d, inf, MAX_PATH);
	xlog(L"dispositivo collegato: servizio \"%ls\", INF \"%ls\"", svc, inf);
	return 0;
}

static int cb_status(HDEVINFO set, SP_DEVINFO_DATA *d, void *arg)
{
	wchar_t svc[64];

	get_service(set, d, svc, 64);
	if (!_wcsicmp(svc, L"WinUSB"))
		*(int *)arg = 1;
	return 0;
}

static int cb_remove_ours(HDEVINFO set, SP_DEVINFO_DATA *d, void *arg)
{
	wchar_t inf[MAX_PATH];
	BOOL reboot = FALSE;

	if (get_inf_path(set, d, inf, MAX_PATH) || _wcsicmp(inf, (const wchar_t *)arg))
		return 0;
	/* DiUninstallDevice (newdev.dll, Windows 7+): manca nella libreria di mingw. */
	typedef BOOL (WINAPI *DiUninstallDevice_t)(HWND, HDEVINFO, PSP_DEVINFO_DATA, DWORD, PBOOL);
	HMODULE nd = LoadLibraryExW(L"newdev.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	DiUninstallDevice_t uninst = nd ? (DiUninstallDevice_t)(void *)GetProcAddress(nd, "DiUninstallDevice") : NULL;
	BOOL ok = uninst && uninst(NULL, set, d, 0, &reboot);

	if (nd)
		FreeLibrary(nd);
	if (ok)
		xlog(L"nodo del dispositivo rimosso (verra' ricreato al prossimo collegamento)");
	else
		log_err(L"DiUninstallDevice");
	return 0;
}

static void rescan(void)
{
	DEVINST root;

	if (CM_Locate_DevNodeW(&root, NULL, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
		CM_Reenumerate_DevNode(root, CM_REENUMERATE_SYNCHRONOUS);
}

/* --------------------------------------------------------------- comandi */

static int cmd_driver_uninstall(void);

static int cmd_driver_install(void)
{
	wchar_t dir[MAX_PATH], inf[MAX_PATH], cat[MAX_PATH], oem[MAX_PATH], thumb_hex[41];
	BYTE thumb[20];
	DWORD cb = sizeof(thumb);
	PCCERT_CONTEXT cert = NULL;
	BOOL reboot = FALSE;
	int ret = 1, i, n, trusted = 0, staged = 0;

	xlog(L"=== installazione driver WinUSB per 045E:02D5 ===");
	/* Una installazione precedente (certificato e pacchetto) va tolta prima,
	 * cosi' non restano certificati orfani. */
	if (!reg_get(L"OemInf", oem, MAX_PATH) || !reg_get(L"CertThumbprint", thumb_hex, 41))
		cmd_driver_uninstall();

	if (exe_dir(dir, MAX_PATH))
		return 1;
	wcscat(dir, L"\\driver");
	CreateDirectoryW(dir, NULL);
	swprintf(inf, MAX_PATH, L"%ls\\%ls", dir, INF_NAME);
	swprintf(cat, MAX_PATH, L"%ls\\%ls", dir, CAT_NAME);

	if (make_inf(inf) || make_cat(cat, inf))
		goto out;
	cert = make_cert();
	if (!cert)
		goto out;
	if (!CertGetCertificateContextProperty(cert, CERT_HASH_PROP_ID, thumb, &cb) || cb != 20) {
		log_err(L"impronta del certificato");
		goto out;
	}
	for (i = 0; i < 20; i++)
		swprintf(thumb_hex + 2 * i, 3, L"%02X", thumb[i]);
	reg_set(L"CertThumbprint", thumb_hex);  /* prima di toccare gli archivi */
	trusted = 1;
	if (add_to_store(cert, L"Root") || add_to_store(cert, L"TrustedPublisher"))
		goto out;
	xlog(L"certificato %ls aggiunto a Root e TrustedPublisher (computer locale)", thumb_hex);
	if (sign_file(cert, cat))
		goto out;
	delete_private_key();

	if (!SetupCopyOEMInfW(inf, NULL, SPOST_PATH, 0, oem, MAX_PATH, NULL, NULL)) {
		log_err(L"SetupCopyOEMInf (firma del pacchetto rifiutata?)");
		goto out;
	}
	{
		const wchar_t *base = wcsrchr(oem, L'\\');
		staged = 1;
		reg_set(L"OemInf", base ? base + 1 : oem);
		xlog(L"pacchetto nel driver store: %ls", base ? base + 1 : oem);
	}

	n = for_each_dev(0, NULL, NULL);
	if (!n) {
		xlog(L"chiavetta non collegata: WinUSB verra' usato al prossimo collegamento");
		ret = 0;
		goto out;
	}
	if (UpdateDriverForPlugAndPlayDevicesW(NULL, HWID, inf, INSTALLFLAG_FORCE, &reboot)) {
		xlog(L"driver WinUSB associato alla chiavetta%ls", reboot ? L" (serve riavvio)" : L"");
		ret = reboot ? 3 : 0;
	} else {
		log_err(L"UpdateDriverForPlugAndPlayDevices");
	}
	for_each_dev(0, cb_log, NULL);
out:
	delete_private_key();   /* in ogni caso, anche dopo un errore */
	if (trusted && !staged) {
		/* Pacchetto non accettato: il certificato non serve, via subito. */
		remove_from_store(thumb, L"TrustedPublisher");
		remove_from_store(thumb, L"Root");
		RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, KEY_WOW64_64KEY, 0);
		xlog(L"certificato rimosso perche' l'installazione non e' riuscita");
	}
	if (cert)
		CertFreeCertificateContext(cert);
	return ret;
}

static int hex20(const wchar_t *s, BYTE out[20])
{
	int i;

	if (wcslen(s) != 40)
		return -1;
	for (i = 0; i < 20; i++) {
		unsigned v;
		if (swscanf(s + 2 * i, L"%2x", &v) != 1)
			return -1;
		out[i] = (BYTE)v;
	}
	return 0;
}

static int cmd_driver_uninstall(void)
{
	wchar_t oem[MAX_PATH], thumb_hex[64];
	BYTE thumb[20];

	xlog(L"=== rimozione driver WinUSB ===");
	if (!reg_get(L"OemInf", oem, MAX_PATH)) {
		for_each_dev(1, cb_remove_ours, oem);
		if (SetupUninstallOEMInfW(oem, SUOI_FORCEDELETE, NULL))
			xlog(L"pacchetto %ls rimosso dal driver store", oem);
		else
			log_err(L"SetupUninstallOEMInf");
	}
	if (!reg_get(L"CertThumbprint", thumb_hex, 64) && !hex20(thumb_hex, thumb)) {
		remove_from_store(thumb, L"TrustedPublisher");
		remove_from_store(thumb, L"Root");
	}
	RegDeleteKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, KEY_WOW64_64KEY, 0);
	rescan();
	return 0;
}

static int cmd_fw_check(const wchar_t *path)
{
	static const struct { size_t size; const char *sha256; } known[] = {
		{ 2005, "7c5f7cd2675d0c69cae61bc4f0a442d9a0f7907fdc16fbd4c2ca34ab6c8cb94e" },
		{ 2012, "7be4b8304b5fbf5330b7565b82a7bbc16c46850278782c639643056c2e9c6196" },
	};
	uint8_t buf[4096], d[32];
	FILE *f = _wfopen(path, L"rb");
	size_t n, i;

	if (!f)
		return 1;
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	xbt_sha256(buf, n, d);
	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		if (n == known[i].size && xbt_sha256_matches(d, known[i].sha256)) {
			xlog(L"firmware MN88472 riconosciuto (%u byte)", (unsigned)n);
			return 0;
		}
	xlog(L"firmware MN88472 non riconosciuto: %ls (%u byte)", path, (unsigned)n);
	return 2;
}

static int cmd_vlc_running(void)
{
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	PROCESSENTRY32W pe;
	int found = 0;

	if (snap == INVALID_HANDLE_VALUE)
		return 0;
	pe.dwSize = sizeof(pe);
	if (Process32FirstW(snap, &pe))
		do {
			if (!_wcsicmp(pe.szExeFile, L"vlc.exe"))
				found = 1;
		} while (!found && Process32NextW(snap, &pe));
	CloseHandle(snap);
	return found;
}

static int cmd_device_status(void)
{
	int winusb = 0;

	if (!for_each_dev(0, cb_status, &winusb))
		return 2;
	return winusb ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
	int argc, ret = 64;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

	(void)inst; (void)prev; (void)cmdline; (void)show;
	SetDllDirectoryW(L"");
	log_open();
	if (!argv || argc < 2)
		ret = 64;
	else if (!wcscmp(argv[1], L"driver-install"))
		ret = cmd_driver_install();
	else if (!wcscmp(argv[1], L"driver-uninstall"))
		ret = cmd_driver_uninstall();
	else if (!wcscmp(argv[1], L"fw-check") && argc >= 3)
		ret = cmd_fw_check(argv[2]);
	else if (!wcscmp(argv[1], L"vlc-running"))
		ret = cmd_vlc_running();
	else if (!wcscmp(argv[1], L"device-status"))
		ret = cmd_device_status();
	if (argc >= 2 && wcscmp(argv[1], L"vlc-running"))
		xlog(L"%ls -> %d", argv[1], ret);
	if (g_log)
		fclose(g_log);
	LocalFree(argv);
	return ret;
}
