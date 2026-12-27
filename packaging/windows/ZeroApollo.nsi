; ZeroApollo installer. One click: no components to pick, nothing else to download.
;
; makensis -DSTAGE=<installed files> -DVERSION=1.2.3 -DOUTFILE=<installer> ZeroApollo.nsi

Unicode true
SetCompressor /SOLID lzma
ManifestDPIAware true
RequestExecutionLevel admin

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\ZeroApollo"

Name "ZeroApollo"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\ZeroApollo"
BrandingText " "
ShowInstDetails show
ShowUninstDetails show

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "ZeroApollo"
VIAddVersionKey "FileDescription" "ZeroApollo Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GPL-3.0-only"

!define MUI_ICON "..\..\apollo.ico"
!define MUI_UNICON "..\..\apollo.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "welcome.bmp"
!define MUI_BGCOLOR "0B0C0E"
!define MUI_TEXTCOLOR "E9EBEE"

!define MUI_WELCOMEPAGE_TITLE "ZeroApollo"
!define MUI_WELCOMEPAGE_TEXT "Stream this PC to your phone or tablet over Wi-Fi or a hotspot. No internet needed.$\r$\n$\r$\nThis installs everything in one go: controller support, the virtual display, and the Windows settings for local streaming.$\r$\n$\r$\nIf Apollo or Sunshine is installed, it is turned off because it uses the same ports. Uninstalling ZeroApollo turns it back on."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "ZeroApollo is ready"
!define MUI_FINISHPAGE_TEXT "Open ZeroApollo to connect your phone or tablet."
!define MUI_FINISHPAGE_TEXT_REBOOT "Restart the PC to finish installing the drivers."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Open ZeroApollo"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenZeroApollo
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; 64-bit PowerShell, no matter if this installer is a 32-bit or 64-bit program
!macro RunSetup ARGUMENTS
  StrCpy $1 "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
  ${IfNot} ${FileExists} "$1"
    StrCpy $1 "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  ${EndIf}
  nsExec::ExecToLog '"$1" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\scripts\zeroapollo-setup.ps1" ${ARGUMENTS}'
  Pop $0
!macroend

; Release the files of a running copy
!macro StopRunning
  nsExec::Exec 'taskkill.exe /F /IM ZeroApollo.exe'
  Pop $0
  nsExec::Exec 'net.exe stop ZeroApolloService'
  Pop $0
!macroend

Function .onInit
  SetRegView 64
  SetShellVarContext all
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "ZeroApollo needs 64-bit Windows 10 or 11." /SD IDOK
    Abort
  ${EndIf}
  ; Update in place
  ReadRegStr $0 HKLM "${UNINSTALL_KEY}" "InstallLocation"
  ${If} $0 != ""
    StrCpy $INSTDIR $0
  ${EndIf}
FunctionEnd

; Through Explorer, so that the window doesn't run as administrator
Function OpenZeroApollo
  Exec '"$WINDIR\explorer.exe" "$SMPROGRAMS\ZeroApollo.lnk"'
FunctionEnd

Section
  DetailPrint "Copying files..."
  SetDetailsPrint textonly
  !insertmacro StopRunning
  RMDir /r "$INSTDIR\assets"  ; File names in there change with every version
  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  CreateShortCut "$SMPROGRAMS\ZeroApollo.lnk" "$INSTDIR\ZeroApollo.exe"
  CreateShortCut "$DESKTOP\ZeroApollo.lnk" "$INSTDIR\ZeroApollo.exe"

  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "ZeroApollo"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "ZeroApollo"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\ZeroApollo.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" "$0"
  SetDetailsPrint both

  !insertmacro RunSetup "-Action Install"
  ${If} $0 == 3010
    SetRebootFlag true
    SetErrorLevel 3010
  ${ElseIf} $0 != 0
    SetErrorLevel 1
    MessageBox MB_OK|MB_ICONEXCLAMATION "ZeroApollo is installed, but Windows refused one of the steps. Restart the PC, open ZeroApollo and press Fix.$\r$\n$\r$\nThe failed step is in the list behind this message." /SD IDOK
  ${EndIf}
SectionEnd

Function un.onInit
  SetRegView 64
  SetShellVarContext all
FunctionEnd

Section "Uninstall"
  nsExec::Exec 'taskkill.exe /F /IM ZeroApollo.exe'
  Pop $0

  StrCpy $2 ""
  MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also remove the controller and virtual display drivers?$\r$\n$\r$\nChoose No if you still use Apollo, Sunshine or another app that needs them." /SD IDNO IDNO +2
    StrCpy $2 " -RemoveDrivers"
  !insertmacro RunSetup "-Action Undo$2"

  Delete "$SMPROGRAMS\ZeroApollo.lnk"
  Delete "$DESKTOP\ZeroApollo.lnk"
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\drivers"
  RMDir /r "$INSTDIR\scripts"
  RMDir /r "$INSTDIR\tools"
  Delete "$INSTDIR\*.*"

  MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also remove your settings and connected devices?" /SD IDNO IDNO +2
    RMDir /r "$INSTDIR\config"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"
SectionEnd
