; RECKO — Mr. Recko MR303 Windows 11 64-bit Installer (NSIS MUI2)
Unicode True

!include "MUI2.nsh"
!include "x64.nsh"

!ifndef APP_VERSION
  !define APP_VERSION "1.7.1"
!endif
!ifndef EXE_PATH
  !define EXE_PATH "../dist/MrRecko-MR303.exe"
!endif
!ifndef ICO_PATH
  !define ICO_PATH "../assets/recko_mr303.ico"
!endif
!ifndef OUT_PATH
  !define OUT_PATH "../dist/Recko-MrRecko-MR303-Setup.exe"
!endif

!define APP_NAME       "Mr. Recko MR303"
!define APP_FULL_NAME  "RECKO — Mr. Recko MR303"
!define APP_PUBLISHER  "Recko"
!define APP_EXE        "MrRecko-MR303.exe"
!define APP_ICON_FILE  "recko_mr303.ico"
!define UNINST_KEY     "Software\Microsoft\Windows\CurrentVersion\Uninstall\ReckoMrReckoMR303"

Name "${APP_FULL_NAME}"
OutFile "${OUT_PATH}"
InstallDir "$PROGRAMFILES64\Recko\Mr. Recko MR303"
InstallDirRegKey HKLM "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUninstDetails show

VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey "ProductName"     "${APP_NAME}"
VIAddVersionKey "CompanyName"     "${APP_PUBLISHER}"
VIAddVersionKey "FileDescription" "${APP_FULL_NAME} Windows 11 Installer"
VIAddVersionKey "FileVersion"     "${APP_VERSION}"
VIAddVersionKey "ProductVersion"  "${APP_VERSION}"
VIAddVersionKey "LegalCopyright"  "© Recko"

; Modern UI2 settings with [R] RECKO hardware icon
!define MUI_ABORTWARNING
!define MUI_ICON   "${ICO_PATH}"
!define MUI_UNICON "${ICO_PATH}"
!define MUI_WELCOMEPAGE_TITLE "Welcome to ${APP_FULL_NAME} Setup"
!define MUI_WELCOMEPAGE_TEXT "This wizard will install ${APP_FULL_NAME} (v${APP_VERSION}) on your Windows 11 PC.$\r$\n$\r$\n• Standalone 64-bit Phrase Sampler (zero external DLL dependencies)$\r$\n• Dedicated My Documents\Mr. Recko MR303\ folder (Projects, auto-copied Samples & Exports)$\r$\n• ASIO 2.x, WASAPI & PC Loopback Recording + Universal MIDI Support$\r$\n• Sample Browser with Auto-Preview, Waveform & Favorites + Precision MARK$\r$\n• 256-Step Song Arranger with WAV & 320 kbps MP3 Export$\r$\n$\r$\nClick Next to continue."
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "Launch ${APP_NAME}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Croatian"

Function .onInit
  SetRegView 64
  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "${APP_FULL_NAME} requires 64-bit Windows 10/11."
    Abort
  ${EndIf}
FunctionEnd

Section "Mr. Recko MR303 Application (Required)" SecMain
  SectionIn RO
  SetRegView 64
  SetShellVarContext all

  SetOutPath "$INSTDIR"
  File "/oname=${APP_EXE}" "${EXE_PATH}"
  File "/oname=${APP_ICON_FILE}" "${ICO_PATH}"

  ; Write clean Uninstaller
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; Start Menu Shortcuts with [R] RECKO Icon
  CreateDirectory "$SMPROGRAMS\Recko"
  CreateShortcut "$SMPROGRAMS\Recko\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_ICON_FILE}" 0
  CreateShortcut "$SMPROGRAMS\Recko\Uninstall ${APP_NAME}.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\${APP_ICON_FILE}" 0

  ; Register in Windows 11 Settings -> Installed Apps
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayName"     "${APP_FULL_NAME}"
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayVersion"  "${APP_VERSION}"
  WriteRegStr   HKLM "${UNINST_KEY}" "Publisher"       "${APP_PUBLISHER}"
  WriteRegStr   HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayIcon"     "$INSTDIR\${APP_ICON_FILE}"
  WriteRegStr   HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify"        1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair"        1
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize"   10240
SectionEnd

Section "My Documents Workspace (Projects & Samples)" SecDocsWorkspace
  SetShellVarContext current
  CreateDirectory "$DOCUMENTS\${APP_NAME}"
  CreateDirectory "$DOCUMENTS\${APP_NAME}\Projects"
  CreateDirectory "$DOCUMENTS\${APP_NAME}\Samples"
  CreateDirectory "$DOCUMENTS\${APP_NAME}\Exports"
SectionEnd

Section "Desktop Shortcut ([R] RECKO Icon)" SecDesktop
  SetShellVarContext all
  CreateShortcut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_ICON_FILE}" 0
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "Installs ${APP_FULL_NAME} standalone 64-bit sampler, Start Menu shortcuts, and Windows 11 uninstaller."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDocsWorkspace} "Creates My Documents\${APP_NAME}\ with Projects, Samples (auto-copied used samples), and Exports subfolders. Preserved on uninstall."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "Creates a Desktop shortcut with the [R] RECKO icon."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  SetRegView 64
  SetShellVarContext all

  Delete "$DESKTOP\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\Recko\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\Recko\Uninstall ${APP_NAME}.lnk"
  RMDir  "$SMPROGRAMS\Recko"

  Delete "$INSTDIR\${APP_EXE}"
  Delete "$INSTDIR\${APP_ICON_FILE}"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir  "$INSTDIR"
  RMDir  "$PROGRAMFILES64\Recko"

  DeleteRegKey HKLM "${UNINST_KEY}"
SectionEnd
