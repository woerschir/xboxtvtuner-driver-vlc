; SPDX-License-Identifier: GPL-2.0-only
; installer.nsi - Setup del plugin VLC per la Xbox One Digital TV Tuner.
; Italiano e inglese (scelta all'avvio, predefinita la lingua di Windows).
;
; Cosa fa, in una sola procedura guidata:
;   - trova VLC 3.0 a 64 bit;
;   - copia il plugin e il firmware DiB0700 in <VLC>\plugins\access;
;   - copia il firmware MN88472, cercato prima accanto al setup (stessa
;     cartella), solo se riconosciuto (SHA-256);
;   - associa il driver Microsoft WinUSB alla chiavetta (xbt-setup.exe),
;     al posto di Zadig;
;   - registra la disinstallazione in "App installate".
;
; Compilazione: make -C vlc setup   (makensis, NSIS 3)

Unicode true
!include "MUI2.nsh"
!include "nsDialogs.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "0.0.0"
!endif
!ifndef OUTFILE
  !define OUTFILE "xboxtuner-vlc-setup.exe"
!endif
!define NAME      "Xbox One TV Tuner for VLC"
!define UNINSTKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\XboxTunerVLC"
!define FWNAME    "dvb-demod-mn88472-02.fw"

Name "${NAME} ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\Xbox One TV Tuner VLC"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUninstDetails show
BrandingText "${NAME} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=1033 "ProductName" "${NAME}"
VIAddVersionKey /LANG=1033 "FileDescription" "${NAME} setup"
VIAddVersionKey /LANG=1033 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "LegalCopyright" "GPL-2.0-only"

Var VlcDir
Var FwPath
Var FwNote
Var FwField
Var FinishText
Var DriverRc

!define MUI_ICON   "${NSISDIR}\Contrib\Graphics\Icons\modern-install.ico"
!define MUI_UNICON "${NSISDIR}\Contrib\Graphics\Icons\modern-uninstall.ico"
!define MUI_ABORTWARNING

; La lingua scelta viene ricordata per la disinstallazione.
!define MUI_LANGDLL_REGISTRY_ROOT "HKLM"
!define MUI_LANGDLL_REGISTRY_KEY "${UNINSTKEY}"
!define MUI_LANGDLL_REGISTRY_VALUENAME "InstallerLanguage"
!define MUI_LANGDLL_ALLLANGUAGES

!define MUI_WELCOMEPAGE_TITLE "$(S_WelcomeTitle)"
!define MUI_WELCOMEPAGE_TEXT "$(S_WelcomeText)"
!insertmacro MUI_PAGE_WELCOME

!define MUI_LICENSEPAGE_TEXT_TOP "$(S_LicenseTop)"
!define MUI_LICENSEPAGE_BUTTON "$(S_Next)"
!define MUI_LICENSEPAGE_TEXT_BOTTOM "$(S_LicenseBottom)"
!insertmacro MUI_PAGE_LICENSE "GPL-2.0.txt"

Page custom FirmwarePage FirmwarePageLeave

!insertmacro MUI_PAGE_INSTFILES

!define MUI_PAGE_CUSTOMFUNCTION_PRE FinishPre
!define MUI_FINISHPAGE_TITLE "$(S_FinishTitle)"
!define MUI_FINISHPAGE_TEXT "$FinishText"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "$(S_RunVlc)"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchVlc
; Le istruzioni sono facoltative: senza README.txt/LEGGIMI.txt il setup si
; compila lo stesso (pacchetto sorgente senza documentazione).
!if /FileExists "README.txt"
!if /FileExists "LEGGIMI.txt"
  !define HAVE_README
!endif
!endif
!ifdef HAVE_README
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\$(S_ReadmeFile)"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "$(S_ShowReadme)"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!endif
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Italian"
!insertmacro MUI_RESERVEFILE_LANGDLL

; ------------------------------------------------------------------ testi

LangString S_WelcomeTitle ${LANG_ENGLISH} "Xbox One Digital TV Tuner for VLC"
LangString S_WelcomeTitle ${LANG_ITALIAN} "Xbox One Digital TV Tuner per VLC"
LangString S_WelcomeText ${LANG_ENGLISH} "This wizard adds support for the Xbox One TV tuner \
(Microsoft, USB 045E:02D5) to VLC 3.0.$\r$\n$\r$\n\
Afterwards you watch TV in VLC: Media → Open Capture Device → TV - digital.$\r$\n$\r$\n\
No Zadig needed: the USB driver (WinUSB, by Microsoft) is assigned to the tuner automatically.$\r$\n$\r$\n\
Tip: put ${FWNAME} in the same folder as this setup and it will be picked up automatically.$\r$\n$\r$\n\
Close VLC before continuing."
LangString S_WelcomeText ${LANG_ITALIAN} "Questa procedura installa il supporto per la chiavetta TV Xbox One \
(Microsoft, USB 045E:02D5) in VLC 3.0.$\r$\n$\r$\n\
Al termine si guarda la TV da VLC: Media → Apri dispositivo di acquisizione → TV - digitale.$\r$\n$\r$\n\
Non serve Zadig: il driver USB (WinUSB, di Microsoft) viene associato alla chiavetta automaticamente.$\r$\n$\r$\n\
Suggerimento: mettere ${FWNAME} nella stessa cartella di questo setup e verrà trovato da solo.$\r$\n$\r$\n\
Chiudere VLC prima di continuare."
LangString S_LicenseTop ${LANG_ENGLISH} "The plugin is free software (GPL-2.0). There is nothing to accept in order to use it."
LangString S_LicenseTop ${LANG_ITALIAN} "Il plugin è software libero (GPL-2.0). Non c'è nulla da accettare per usarlo."
LangString S_Next ${LANG_ENGLISH} "Next >"
LangString S_Next ${LANG_ITALIAN} "Avanti >"
LangString S_LicenseBottom ${LANG_ENGLISH} "Click Next to continue."
LangString S_LicenseBottom ${LANG_ITALIAN} "Premere Avanti per continuare."
LangString S_FinishTitle ${LANG_ENGLISH} "Installation complete"
LangString S_FinishTitle ${LANG_ITALIAN} "Installazione completata"
LangString S_RunVlc ${LANG_ENGLISH} "Open VLC"
LangString S_RunVlc ${LANG_ITALIAN} "Apri VLC"
LangString S_ReadmeFile ${LANG_ENGLISH} "README.txt"
LangString S_ReadmeFile ${LANG_ITALIAN} "LEGGIMI.txt"
LangString S_ShowReadme ${LANG_ENGLISH} "Read the instructions"
LangString S_ShowReadme ${LANG_ITALIAN} "Leggi le istruzioni"

LangString S_Need64 ${LANG_ENGLISH} "A 64-bit Windows is required."
LangString S_Need64 ${LANG_ITALIAN} "Serve Windows a 64 bit."
LangString S_NoVlc ${LANG_ENGLISH} "64-bit VLC is not installed.$\r$\n$\r$\nOpen the VLC download page?"
LangString S_NoVlc ${LANG_ITALIAN} "VLC a 64 bit non è installato.$\r$\n$\r$\nAprire la pagina di download di VLC?"
LangString S_VlcVer ${LANG_ENGLISH} "VLC $0 is installed. The plugin only works with VLC 3.0.x.$\r$\nContinue anyway?"
LangString S_VlcVer ${LANG_ITALIAN} "È installato VLC $0. Il plugin funziona solo con VLC 3.0.x.$\r$\nContinuare comunque?"
LangString S_VlcOpen ${LANG_ENGLISH} "VLC is running. Close it and click Retry."
LangString S_VlcOpen ${LANG_ITALIAN} "VLC è aperto. Chiuderlo e premere Riprova."
LangString S_VlcOpenAbort ${LANG_ENGLISH} "Cancelled: VLC is running."
LangString S_VlcOpenAbort ${LANG_ITALIAN} "Operazione annullata: VLC è aperto."

LangString S_FwHeader ${LANG_ENGLISH} "Demodulator firmware"
LangString S_FwHeader ${LANG_ITALIAN} "Firmware del demodulatore"
LangString S_FwSub ${LANG_ENGLISH} "File ${FWNAME} (needed to watch TV)"
LangString S_FwSub ${LANG_ITALIAN} "File ${FWNAME} (necessario per vedere la TV)"
LangString S_FwText ${LANG_ENGLISH} "The firmware of the Panasonic MN88472 demodulator cannot be shipped with the \
plugin. It can be found, for example, in the LibreELEC or Armbian firmware packages.$\r$\n$\r$\n\
By default it is taken from the folder this setup was started from. You can pick another file; it is checked \
and copied into the VLC folder. You can also leave it empty and copy it later into <VLC>\plugins\access."
LangString S_FwText ${LANG_ITALIAN} "Il firmware del demodulatore Panasonic MN88472 non può essere distribuito \
con il plugin. Si trova per esempio nei pacchetti firmware di LibreELEC o Armbian.$\r$\n$\r$\n\
Di norma viene preso dalla cartella da cui è stato avviato questo setup. Si può scegliere un altro file: viene \
controllato e copiato nella cartella di VLC. Si può anche lasciare vuoto e copiarlo dopo in <VLC>\plugins\access."
LangString S_Browse ${LANG_ENGLISH} "Browse..."
LangString S_Browse ${LANG_ITALIAN} "Sfoglia..."
LangString S_FwFilter ${LANG_ENGLISH} "Firmware (*.fw)|*.fw|All files|*.*"
LangString S_FwFilter ${LANG_ITALIAN} "Firmware (*.fw)|*.fw|Tutti i file|*.*"
LangString S_FwFoundSetup ${LANG_ENGLISH} "Found next to the setup and recognised."
LangString S_FwFoundSetup ${LANG_ITALIAN} "Trovato accanto al setup e riconosciuto."
LangString S_FwFoundVlc ${LANG_ENGLISH} "Already installed and recognised."
LangString S_FwFoundVlc ${LANG_ITALIAN} "Già installato e riconosciuto."
LangString S_FwNotFound ${LANG_ENGLISH} "Not found next to the setup ($EXEDIR)."
LangString S_FwNotFound ${LANG_ITALIAN} "Non trovato accanto al setup ($EXEDIR)."
LangString S_FwSkip ${LANG_ENGLISH} "Without the demodulator firmware the plugin is installed but cannot tune.$\r$\nContinue without it?"
LangString S_FwSkip ${LANG_ITALIAN} "Senza il firmware del demodulatore il plugin si installa ma non sintonizza.$\r$\nContinuare senza?"
LangString S_FwMissing ${LANG_ENGLISH} "The selected file does not exist."
LangString S_FwMissing ${LANG_ITALIAN} "Il file indicato non esiste."
LangString S_FwBad ${LANG_ENGLISH} "This file is not a recognised MN88472 firmware (size or SHA-256 differ).$\r$\nPick ${FWNAME} (2005 bytes)."
LangString S_FwBad ${LANG_ITALIAN} "Questo file non è un firmware MN88472 riconosciuto (dimensione o SHA-256 diversi).$\r$\nScegliere ${FWNAME} (2005 byte)."

LangString S_CopyPlugin ${LANG_ENGLISH} "Copying the plugin to $VlcDir\plugins\access"
LangString S_CopyPlugin ${LANG_ITALIAN} "Copia del plugin in $VlcDir\plugins\access"
LangString S_Driver ${LANG_ENGLISH} "Assigning the Microsoft WinUSB driver to the tuner..."
LangString S_Driver ${LANG_ITALIAN} "Associazione del driver Microsoft WinUSB alla chiavetta..."
LangString S_DriverOk ${LANG_ENGLISH} "WinUSB driver ready."
LangString S_DriverOk ${LANG_ITALIAN} "Driver WinUSB pronto."
LangString S_DriverReboot ${LANG_ENGLISH} "WinUSB driver installed: a restart is required."
LangString S_DriverReboot ${LANG_ITALIAN} "Driver WinUSB installato: serve un riavvio."
LangString S_DriverFail ${LANG_ENGLISH} "Driver assignment failed (code $DriverRc): see $INSTDIR\setup.log"
LangString S_DriverFail ${LANG_ITALIAN} "Associazione del driver non riuscita (codice $DriverRc): vedere $INSTDIR\setup.log"

LangString S_FinFail ${LANG_ENGLISH} "The plugin is installed, but assigning the WinUSB driver failed (code $DriverRc).$\r$\n$\r$\nDetails are in $INSTDIR\setup.log."
LangString S_FinFail ${LANG_ITALIAN} "Il plugin è installato, ma l'associazione del driver WinUSB non è riuscita (codice $DriverRc).$\r$\n$\r$\nI dettagli sono in $INSTDIR\setup.log."
LangString S_FinReady ${LANG_ENGLISH} "The tuner is ready (WinUSB driver active).$\r$\n$\r$\nIn VLC: Media → Open Capture Device → TV - digital, choose DVB-T, DVB-T2 or DVB-C and the frequency."
LangString S_FinReady ${LANG_ITALIAN} "La chiavetta è pronta (driver WinUSB attivo).$\r$\n$\r$\nIn VLC: Media → Apri dispositivo di acquisizione → TV - digitale, scegliere DVB-T, DVB-T2 o DVB-C e la frequenza."
LangString S_FinPlug ${LANG_ENGLISH} "The plugin is installed. Plug in the tuner: Windows will assign the WinUSB driver by itself.$\r$\n$\r$\nIn VLC: Media → Open Capture Device → TV - digital."
LangString S_FinPlug ${LANG_ITALIAN} "Il plugin è installato. Collegare la chiavetta: Windows le assegnerà il driver WinUSB da solo.$\r$\n$\r$\nIn VLC: Media → Apri dispositivo di acquisizione → TV - digitale."
LangString S_FinReplug ${LANG_ENGLISH} "The plugin is installed. Unplug and replug the tuner to activate the WinUSB driver.$\r$\n$\r$\nIn VLC: Media → Open Capture Device → TV - digital."
LangString S_FinReplug ${LANG_ITALIAN} "Il plugin è installato. Scollegare e ricollegare la chiavetta per attivare il driver WinUSB.$\r$\n$\r$\nIn VLC: Media → Apri dispositivo di acquisizione → TV - digitale."
LangString S_FinReboot ${LANG_ENGLISH} "Windows asks for a restart to complete."
LangString S_FinReboot ${LANG_ITALIAN} "Windows chiede di riavviare il computer per completare."
LangString S_FinNoFw ${LANG_ENGLISH} "The firmware ${FWNAME} is still missing: copy it into $VlcDir\plugins\access."
LangString S_FinNoFw ${LANG_ITALIAN} "Manca ancora il firmware ${FWNAME}: copiarlo in $VlcDir\plugins\access."
LangString S_UnDriver ${LANG_ENGLISH} "Removing the WinUSB driver and the local certificate..."
LangString S_UnDriver ${LANG_ITALIAN} "Rimozione del driver WinUSB e del certificato locale..."

; ---------------------------------------------------------------- funzioni

!macro WaitVlcClosed HELPER
  ${Do}
    ClearErrors
    ExecWait '"${HELPER}" vlc-running' $0
    ${If} $0 != 1
      ${Break}
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(S_VlcOpen)" IDRETRY +2
    Abort "$(S_VlcOpenAbort)"
  ${Loop}
!macroend

; Restituisce in $0 il codice di fw-check (0 = riconosciuto).
!macro FwCheck FILE
  ExecWait '"$PLUGINSDIR\xbt-setup.exe" fw-check "${FILE}"' $0
!macroend

Function .onInit
  !insertmacro MUI_LANGDLL_DISPLAY
  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "$(S_Need64)"
    Abort
  ${EndIf}
  SetRegView 64

  ; VLC: chiave scritta dall'installer ufficiale di VideoLAN.
  ReadRegStr $VlcDir HKLM "Software\VideoLAN\VLC" "InstallDir"
  ${If} $VlcDir == ""
  ${OrIfNot} ${FileExists} "$VlcDir\vlc.exe"
    StrCpy $VlcDir "$PROGRAMFILES64\VideoLAN\VLC"
  ${EndIf}
  ${IfNot} ${FileExists} "$VlcDir\vlc.exe"
    MessageBox MB_YESNO|MB_ICONSTOP "$(S_NoVlc)" IDNO +2
    ExecShell "open" "https://www.videolan.org/vlc/"
    Abort
  ${EndIf}
  ReadRegStr $0 HKLM "Software\VideoLAN\VLC" "Version"
  StrCpy $1 $0 2
  ${If} $0 != ""
  ${AndIf} $1 != "3."
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION "$(S_VlcVer)" IDOK +2
    Abort
  ${EndIf}

  InitPluginsDir
  File "/oname=$PLUGINSDIR\xbt-setup.exe" "xbt-setup.exe"

  ; Firmware: prima accanto al setup, poi quello gia' installato.
  StrCpy $FwPath ""
  StrCpy $FwNote "$(S_FwNotFound)"
  ${If} ${FileExists} "$EXEDIR\${FWNAME}"
    !insertmacro FwCheck "$EXEDIR\${FWNAME}"
    ${If} $0 == 0
      StrCpy $FwPath "$EXEDIR\${FWNAME}"
      StrCpy $FwNote "$(S_FwFoundSetup)"
    ${EndIf}
  ${EndIf}
  ${If} $FwPath == ""
  ${AndIf} ${FileExists} "$VlcDir\plugins\access\${FWNAME}"
    !insertmacro FwCheck "$VlcDir\plugins\access\${FWNAME}"
    ${If} $0 == 0
      StrCpy $FwPath "$VlcDir\plugins\access\${FWNAME}"
      StrCpy $FwNote "$(S_FwFoundVlc)"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function FirmwarePage
  !insertmacro MUI_HEADER_TEXT "$(S_FwHeader)" "$(S_FwSub)"
  nsDialogs::Create 1018
  Pop $0
  ${NSD_CreateLabel} 0 0 100% 72u "$(S_FwText)"
  Pop $0
  ${NSD_CreateText} 0 78u 78% 13u "$FwPath"
  Pop $FwField
  ${NSD_CreateBrowseButton} 80% 77u 20% 15u "$(S_Browse)"
  Pop $0
  ${NSD_OnClick} $0 FirmwareBrowse
  ${NSD_CreateLabel} 0 98u 100% 24u "$FwNote"
  Pop $0
  nsDialogs::Show
FunctionEnd

Function FirmwareBrowse
  ${NSD_GetText} $FwField $0
  ${If} $0 == ""
    StrCpy $0 "$EXEDIR\${FWNAME}"
  ${EndIf}
  nsDialogs::SelectFileDialog open "$0" "$(S_FwFilter)"
  Pop $0
  ${If} $0 != ""
    ${NSD_SetText} $FwField $0
  ${EndIf}
FunctionEnd

Function FirmwarePageLeave
  ${NSD_GetText} $FwField $FwPath
  ${If} $FwPath == ""
    MessageBox MB_YESNO|MB_ICONQUESTION "$(S_FwSkip)" IDYES +2
    Abort
    Return
  ${EndIf}
  ${IfNot} ${FileExists} "$FwPath"
    MessageBox MB_OK|MB_ICONEXCLAMATION "$(S_FwMissing)"
    Abort
  ${EndIf}
  !insertmacro FwCheck "$FwPath"
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONEXCLAMATION "$(S_FwBad)"
    Abort
  ${EndIf}
FunctionEnd

Function FinishPre
  ExecWait '"$INSTDIR\xbt-setup.exe" device-status' $0
  ${If} $DriverRc != 0
  ${AndIf} $DriverRc != 3
    StrCpy $FinishText "$(S_FinFail)"
  ${ElseIf} $0 == 0
    StrCpy $FinishText "$(S_FinReady)"
  ${ElseIf} $0 == 2
    StrCpy $FinishText "$(S_FinPlug)"
  ${Else}
    StrCpy $FinishText "$(S_FinReplug)"
  ${EndIf}
  ${If} $DriverRc == 3
    StrCpy $FinishText "$FinishText$\r$\n$\r$\n$(S_FinReboot)"
  ${EndIf}
  ${If} $FwPath == ""
    StrCpy $FinishText "$FinishText$\r$\n$\r$\n$(S_FinNoFw)"
  ${EndIf}
FunctionEnd

Function LaunchVlc
  ; Tramite Explorer, cosi' VLC non parte con i diritti di amministratore.
  Exec '"$WINDIR\explorer.exe" "$VlcDir\vlc.exe"'
FunctionEnd

; ----------------------------------------------------------------- sezioni

Section "Install"
  SetRegView 64
  !insertmacro WaitVlcClosed "$PLUGINSDIR\xbt-setup.exe"

  SetOutPath "$INSTDIR"
  File "xbt-setup.exe"
!ifdef HAVE_README
  File "README.txt"
  File "LEGGIMI.txt"
!endif
  File "GPL-2.0.txt"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  DetailPrint "$(S_CopyPlugin)"
  SetOutPath "$VlcDir\plugins\access"
  File "..\bin\libxboxtuner_plugin.dll"
  File "..\..\firmware\dvb-usb-dib0700-1.20.fw"
  File "..\..\firmware\LICENSE.dib0700"
  ${If} $FwPath != ""
  ${AndIf} $FwPath != "$VlcDir\plugins\access\${FWNAME}"
    CopyFiles /SILENT "$FwPath" "$VlcDir\plugins\access\${FWNAME}"
  ${EndIf}

  DetailPrint "$(S_Driver)"
  ExecWait '"$INSTDIR\xbt-setup.exe" driver-install' $DriverRc
  ${If} $DriverRc == 0
    DetailPrint "$(S_DriverOk)"
  ${ElseIf} $DriverRc == 3
    DetailPrint "$(S_DriverReboot)"
    SetRebootFlag true
  ${Else}
    DetailPrint "$(S_DriverFail)"
  ${EndIf}

  WriteRegStr HKLM "${UNINSTKEY}" "DisplayName" "${NAME}"
  WriteRegStr HKLM "${UNINSTKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTKEY}" "Publisher" "xboxtuner-bda"
  WriteRegStr HKLM "${UNINSTKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${UNINSTKEY}" "DisplayIcon" "$VlcDir\vlc.exe"
  WriteRegStr HKLM "${UNINSTKEY}" "VlcDir" "$VlcDir"
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKLM "${UNINSTKEY}" "EstimatedSize" $0
SectionEnd

Function un.onInit
  SetRegView 64
  !insertmacro MUI_UNGETLANGUAGE
  ReadRegStr $VlcDir HKLM "${UNINSTKEY}" "VlcDir"
FunctionEnd

Section "Uninstall"
  SetRegView 64
  !insertmacro WaitVlcClosed "$INSTDIR\xbt-setup.exe"

  DetailPrint "$(S_UnDriver)"
  ExecWait '"$INSTDIR\xbt-setup.exe" driver-uninstall' $0

  ${If} $VlcDir != ""
    Delete "$VlcDir\plugins\access\libxboxtuner_plugin.dll"
    Delete "$VlcDir\plugins\access\dvb-usb-dib0700-1.20.fw"
    Delete "$VlcDir\plugins\access\LICENSE.dib0700"
    Delete "$VlcDir\plugins\access\${FWNAME}"
  ${EndIf}

  Delete "$INSTDIR\xbt-setup.exe"
  Delete "$INSTDIR\README.txt"
  Delete "$INSTDIR\LEGGIMI.txt"
  Delete "$INSTDIR\GPL-2.0.txt"
  Delete "$INSTDIR\setup.log"
  RMDir /r "$INSTDIR\driver"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "${UNINSTKEY}"
SectionEnd
