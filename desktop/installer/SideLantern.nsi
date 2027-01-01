Unicode true
RequestExecutionLevel admin

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "Sections.nsh"
!include "nsDialogs.nsh"
!include "x64.nsh"
!include "${PAYLOAD_CLEANUP}"

Name "SideLantern"
OutFile "${SETUP_EXE}"
InstallDir "$PROGRAMFILES64\SideLantern"
VIProductVersion "${VERSION_NUMBER}"
VIAddVersionKey /LANG=1033 "ProductName" "SideLantern"
VIAddVersionKey /LANG=1033 "ProductVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=1033 "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=1033 "FileDescription" "SideLantern Windows Setup"
SetCompressor /SOLID lzma

Var InstallMutex
Var SetupHelper
Var IsUpgrade
Var ExistingInstallDir
Var DirectoryPageText
Var MttVddClassify
Var RemoveLegacyMttVdd
Var LegacyMttDialog
Var LegacyMttLabel
Var LegacyMttCheckbox
!define UNINSTALL_KEY "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\SideLantern"
!define SETUP_KEY "SOFTWARE\SideLantern"
!define WEBVIEW2_WOW6432_KEY "SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
!define WEBVIEW2_USER_KEY "SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
!define WEBVIEW2_DOWNLOAD_URL "https://go.microsoft.com/fwlink/p/?LinkId=2124703"
!define MUI_CUSTOMFUNCTION_ABORT CleanSetupHelper
!define MUI_ICON "${APP_ICON}"
!define MUI_UNICON "${APP_ICON}"

!define MUI_DIRECTORYPAGE_TEXT_TOP "$DirectoryPageText"
!define MUI_PAGE_CUSTOMFUNCTION_SHOW DirectoryPageShow
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE VerifyDirectory
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
Page custom LegacyMttVddPageCreate LegacyMttVddPageLeave
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Launch SideLantern"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchSideLantern
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"

LangString LegacyMttTitle ${LANG_ENGLISH} "Legacy Virtual Display Driver"
LangString LegacyMttTitle ${LANG_SIMPCHINESE} "旧版虚拟显示器驱动"
LangString LegacyMttSubtitle ${LANG_ENGLISH} "Legacy MttVDD virtual display driver detected."
LangString LegacyMttSubtitle ${LANG_SIMPCHINESE} "检测到旧版 MttVDD 虚拟显示器驱动。"
LangString LegacyMttBody ${LANG_ENGLISH} "A legacy virtual display driver (MttVDD) was detected. The new SideLantern includes a built-in on-demand dynamic virtual display. If no other apps (such as VR/OBS) use the legacy driver, you can check the option below to remove it."
LangString LegacyMttBody ${LANG_SIMPCHINESE} "检测到旧版虚拟显示器（MttVDD），新版 SideLantern 已内置按需动态虚拟屏。如无其他软件（如 VR/OBS）使用旧驱动，可勾选一并清理。"
LangString LegacyMttCheckbox ${LANG_ENGLISH} "Uninstall legacy virtual display driver (MttVDD)"
LangString LegacyMttCheckbox ${LANG_SIMPCHINESE} "卸载旧版虚拟显示器驱动（MttVDD）"

!macro AcquireSetupMutex
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\SideLantern.Windows.Setup") p .r0 ?e'
  Pop $1
  ${If} $0 == 0
  ${OrIf} $1 == 183
    MessageBox MB_OK|MB_ICONSTOP "Another SideLantern Setup operation is running." /SD IDOK
    Abort
  ${EndIf}
  StrCpy $InstallMutex $0
!macroend

!macro RegisterUninstaller
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "SideLantern"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\SideLantern.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
!macroend

Function DirectoryPageShow
  ${If} $IsUpgrade == "1"
    EnableWindow $mui.DirectoryPage.Directory 0
    EnableWindow $mui.DirectoryPage.BrowseButton 0
  ${EndIf}
FunctionEnd

Function VerifyDirectory
  ${If} $IsUpgrade == "1"
    nsExec::ExecToStack '"$SetupHelper" validate-upgrade-dir "$INSTDIR"'
  ${Else}
    nsExec::ExecToStack '"$SetupHelper" validate-dir "$INSTDIR"'
  ${EndIf}
  Pop $0
  Pop $1
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONEXCLAMATION "$1"
    Abort
  ${EndIf}
FunctionEnd

Function LegacyMttVddPageCreate
  ${If} $MttVddClassify != "11"
    Abort
  ${EndIf}
  !insertmacro MUI_HEADER_TEXT "$(LegacyMttTitle)" "$(LegacyMttSubtitle)"
  nsDialogs::Create 1018
  Pop $LegacyMttDialog
  ${If} $LegacyMttDialog == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 48u "$(LegacyMttBody)"
  Pop $LegacyMttLabel

  ${NSD_CreateCheckbox} 0 56u 100% 14u "$(LegacyMttCheckbox)"
  Pop $LegacyMttCheckbox
  ${If} $RemoveLegacyMttVdd == "1"
    ${NSD_Check} $LegacyMttCheckbox
  ${Else}
    ${NSD_Uncheck} $LegacyMttCheckbox
  ${EndIf}

  nsDialogs::Show
FunctionEnd

Function LegacyMttVddPageLeave
  ${NSD_GetState} $LegacyMttCheckbox $0
  ${If} $0 == ${BST_CHECKED}
    StrCpy $RemoveLegacyMttVdd "1"
  ${Else}
    StrCpy $RemoveLegacyMttVdd "0"
  ${EndIf}
FunctionEnd

!macro CleanLegacyElectronFiles
  RMDir /r "$INSTDIR\resources\app"
  RMDir /r "$INSTDIR\resources\app.asar.unpacked"
  Delete "$INSTDIR\resources\app.asar"
  Delete "$INSTDIR\resources\default_app.asar"
  RMDir /r "$INSTDIR\locales"
  Delete "$INSTDIR\chrome_100_percent.pak"
  Delete "$INSTDIR\chrome_200_percent.pak"
  Delete "$INSTDIR\resources.pak"
  Delete "$INSTDIR\icudtl.dat"
  Delete "$INSTDIR\v8_context_snapshot.bin"
  Delete "$INSTDIR\snapshot_blob.bin"
  Delete "$INSTDIR\d3dcompiler_47.dll"
  Delete "$INSTDIR\dxcompiler.dll"
  Delete "$INSTDIR\dxil.dll"
  Delete "$INSTDIR\ffmpeg.dll"
  Delete "$INSTDIR\libEGL.dll"
  Delete "$INSTDIR\libGLESv2.dll"
  Delete "$INSTDIR\vk_swiftshader.dll"
  Delete "$INSTDIR\vk_swiftshader_icd.json"
  Delete "$INSTDIR\vulkan-1.dll"
  Delete "$INSTDIR\LICENSE.electron.txt"
  Delete "$INSTDIR\LICENSES.chromium.html"
!macroend

Function CheckWebView2Runtime
  StrCpy $0 ""
  ReadRegStr $0 HKLM "${WEBVIEW2_WOW6432_KEY}" "pv"
  ${If} $0 != ""
  ${AndIf} $0 != "0.0.0.0"
    DetailPrint "Detected WebView2 Runtime (machine): $0"
    Return
  ${EndIf}
  ReadRegStr $0 HKCU "${WEBVIEW2_USER_KEY}" "pv"
  ${If} $0 != ""
  ${AndIf} $0 != "0.0.0.0"
    DetailPrint "Detected WebView2 Runtime (user): $0"
    Return
  ${EndIf}
  DetailPrint "Microsoft Edge WebView2 Evergreen Runtime was not detected."
  ${IfNot} ${Silent}
    MessageBox MB_OK|MB_ICONINFORMATION "SideLantern requires the Microsoft Edge WebView2 Evergreen Runtime to display its interface. If the app does not open, install it from:$\r$\n${WEBVIEW2_DOWNLOAD_URL}" /SD IDOK
  ${EndIf}
FunctionEnd

Function LaunchSideLantern
  ${IfNot} ${Silent}
    nsExec::Exec '"$INSTDIR\resources\SetupSupport.exe" launch-app'
    Pop $0
    ${If} $0 != 0
      MessageBox MB_OK|MB_ICONEXCLAMATION "SideLantern was installed, but could not be launched automatically. Launch it from the Start Menu." /SD IDOK
    ${EndIf}
  ${EndIf}
FunctionEnd

Function un.onInit
  SetRegView 64
  SetShellVarContext all
  ReadRegStr $0 HKLM "${SETUP_KEY}" "InstallLocation"
  ${If} $0 == ""
  ${OrIf} $INSTDIR != $0
    MessageBox MB_OK|MB_ICONSTOP "Run the uninstaller from the registered SideLantern installation folder." /SD IDOK
    Abort
  ${EndIf}
  !insertmacro AcquireSetupMutex
  StrCpy $2 $INSTDIR
  System::Call 'kernel32::GetFileAttributesW(w r2) i .r0'
  IntOp $1 $0 & 0x400
  ${If} $0 == -1
  ${OrIf} $1 != 0
    MessageBox MB_OK|MB_ICONSTOP "The SideLantern installation folder could not be verified." /SD IDOK
    Abort
  ${EndIf}
  StrCpy $0 "$INSTDIR\resources"
  System::Call 'kernel32::GetFileAttributesW(w r0) i .r1'
  IntOp $2 $1 & 0x400
  ${If} $1 == -1
  ${OrIf} $2 != 0
    MessageBox MB_OK|MB_ICONSTOP "SideLantern resources could not be verified." /SD IDOK
    Abort
  ${EndIf}
  StrCpy $0 "$INSTDIR\resources\SetupSupport.exe"
  System::Call 'kernel32::GetFileAttributesW(w r0) i .r1'
  IntOp $2 $1 & 0x400
  ${If} $1 == -1
  ${OrIf} $2 != 0
    MessageBox MB_OK|MB_ICONSTOP "The SideLantern Setup helper could not be verified." /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

Section "SideLantern host" HostComponent
  SectionIn RO
  ${If} $IsUpgrade == "1"
    nsExec::ExecToLog '"$SetupHelper" prepare-upgrade "$INSTDIR"'
    Pop $0
    ${If} $0 != 0
      SetErrorLevel 1
      Abort "The existing SideLantern installation could not be prepared for update. See the Setup detail log."
    ${EndIf}
  ${Else}
    nsExec::ExecToLog '"$SetupHelper" create-dir "$INSTDIR"'
    Pop $0
    ${If} $0 != 0
      SetErrorLevel 1
      Abort "The protected installation folder could not be created. See the Setup detail log."
    ${EndIf}
  ${EndIf}
  SetOutPath "$INSTDIR"
  ClearErrors
  File /r "${PAYLOAD}\*"
  ${If} ${Errors}
    Goto installFailed
  ${EndIf}
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  ${If} ${Errors}
    Goto installFailed
  ${EndIf}
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" install'
  Pop $0
  ${If} $0 == 3
    !insertmacro RegisterUninstaller
    SetErrorLevel 1
    Abort "Setup could not roll back all components. Run SideLantern Uninstall before retrying."
  ${ElseIf} $0 != 0
    Goto installFailed
  ${EndIf}

  ${If} $IsUpgrade == "1"
    !insertmacro CleanLegacyElectronFiles
  ${EndIf}

  ${If} $RemoveLegacyMttVdd == "1"
    DetailPrint "Removing legacy MttVDD virtual display driver..."
    nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" mttvdd-cleanup'
    Pop $0
    ${If} $0 == 3010
      SetRebootFlag true
    ${ElseIf} $0 != 0
      DetailPrint "Legacy MttVDD cleanup returned $0."
    ${EndIf}
  ${EndIf}

  CreateDirectory "$SMPROGRAMS\SideLantern"
  CreateShortCut "$SMPROGRAMS\SideLantern\SideLantern.lnk" "$INSTDIR\SideLantern.exe"
  !insertmacro RegisterUninstaller
  Call CheckWebView2Runtime
  Goto installDone

installFailed:
  ${If} $IsUpgrade != "1"
    Delete "$INSTDIR\Uninstall.exe"
    !insertmacro DeletePayload
    RMDir "$INSTDIR"
  ${EndIf}
  SetErrorLevel 1
  Abort "SideLantern could not be installed. See the Setup detail log."
installDone:
SectionEnd

!ifdef VIGEM_SETUP
Section "ViGEmBus virtual gamepad support" ViGemComponent
  SetOutPath "$INSTDIR\resources"
  File /oname=ViGEmBusSetup.exe "${VIGEM_SETUP}"
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" vigem'
  Pop $0
  Delete "$INSTDIR\resources\ViGEmBusSetup.exe"
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 == 21
    DetailPrint "An existing ViGEmBus installation needs manual verification. Setup left it intact."
    MessageBox MB_OK|MB_ICONINFORMATION "An existing ViGEmBus installation was left intact. Verify it separately if gamepads are unavailable." /SD IDOK
  ${ElseIf} $0 != 0
    DetailPrint "ViGEmBus Setup returned $0."
    MessageBox MB_OK|MB_ICONEXCLAMATION "ViGEmBus Setup did not complete. SideLantern remains installed." /SD IDOK
  ${EndIf}
SectionEnd
!endif

!ifdef VDD_PACKAGE
Section "Virtual display driver (SideLanternVDD)" VddComponent
  SectionIn RO
  SetOutPath "$INSTDIR\resources\vdd-driver"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.inf"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.dll"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.cat"
  Delete "$INSTDIR\resources\vdd-driver\vdd_settings.xml"
  File "${VDD_PACKAGE}\SideLanternVDD.inf"
  File "${VDD_PACKAGE}\SideLanternVDD.dll"
  File "${VDD_PACKAGE}\sidelanternvdd.cat"
  File "${VDD_PACKAGE}\SideLanternVDD.cer"
  File "${VDD_PACKAGE}\manifest.json"
  File "${VDD_PACKAGE}\LICENSE.txt"
  File "${VDD_PACKAGE}\NOTICE.txt"
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" vdd-install'
  Pop $0
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    DetailPrint "SideLanternVDD virtual display driver setup returned $0."
    MessageBox MB_OK|MB_ICONEXCLAMATION "The SideLantern virtual display driver could not be set up. SideLantern remains installed. See the Setup detail log." /SD IDOK
  ${EndIf}
  SetOutPath "$INSTDIR"
SectionEnd
!endif

!ifdef HID_PACKAGE
Section "Virtual gamepad driver (SideLanternHID)" HidComponent
  SectionIn RO
  SetOutPath "$INSTDIR\resources\hid-driver"
  File "${HID_PACKAGE}\SideLanternHID.inf"
  File "${HID_PACKAGE}\SideLanternHID.dll"
  File "${HID_PACKAGE}\sidelanternhid.cat"
  File "${HID_PACKAGE}\SideLanternHID.cer"
  File "${HID_PACKAGE}\manifest.json"
  File "${HID_PACKAGE}\LICENSE.txt"
  File "${HID_PACKAGE}\NOTICE.txt"
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" hid-install'
  Pop $0
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    DetailPrint "SideLanternHID virtual gamepad driver setup returned $0."
    MessageBox MB_OK|MB_ICONEXCLAMATION "The SideLanternHID virtual gamepad driver could not be set up. SideLantern remains installed with ViGEmBus available. See the Setup detail log." /SD IDOK
  ${EndIf}
  SetOutPath "$INSTDIR"
SectionEnd
!endif

Section -StartService
  ; Start the persistent Windows service only after all driver sections (ViGEmBus,
  ; SideLanternVDD, SideLanternHID) have finished installing or upgrading.
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" start-service'
  Pop $0
SectionEnd

Function .onInit
  ${IfNot} ${IsNativeAMD64}
    MessageBox MB_OK|MB_ICONSTOP "This SideLantern package requires x64 Windows." /SD IDOK
    Abort
  ${EndIf}
  SetRegView 64
  SetShellVarContext all
  !insertmacro AcquireSetupMutex
  StrCpy $IsUpgrade "0"
  StrCpy $ExistingInstallDir ""
  StrCpy $MttVddClassify "0"
  StrCpy $RemoveLegacyMttVdd "0"
  ReadRegStr $0 HKLM "${SETUP_KEY}" "SetupIdentifier"
  ReadRegStr $1 HKLM "${SETUP_KEY}" "InstallLocation"
  ${If} $0 == "SideLantern.Windows.x64"
  ${AndIf} $1 != ""
  ${AndIf} ${FileExists} "$1"
    StrCpy $IsUpgrade "1"
    StrCpy $ExistingInstallDir $1
    StrCpy $INSTDIR $1
    StrCpy $DirectoryPageText "An existing SideLantern installation was found and will be updated in place. Uninstall SideLantern first to move it to a different folder (user settings are kept)."
  ${ElseIf} $0 != ""
    MessageBox MB_OK|MB_ICONSTOP "An existing SideLantern installation was found. Exit and uninstall it before continuing. User settings are kept." /SD IDOK
    Abort
  ${Else}
    StrCpy $DirectoryPageText "Choose a new or empty folder on a fixed local NTFS drive to install SideLantern."
  ${EndIf}
  ; Keep elevated preflight code under the system-protected directory.
  System::Call 'kernel32::GetTempFileNameW(w "$PROGRAMFILES64", w "SLN", i 0, w .r0) i .r1'
  ${If} $1 == 0
    MessageBox MB_OK|MB_ICONSTOP "Setup could not create its protected preflight helper." /SD IDOK
    Abort
  ${EndIf}
  StrCpy $SetupHelper $0
  ClearErrors
  File "/oname=$SetupHelper" "${PAYLOAD}\resources\SetupSupport.exe"
  ${If} ${Errors}
    Delete "$SetupHelper"
    Abort "Setup could not extract its protected preflight helper."
  ${EndIf}
  nsExec::ExecToLog '"$SetupHelper" mttvdd-classify'
  Pop $MttVddClassify
  ${If} $MttVddClassify == "10"
    StrCpy $RemoveLegacyMttVdd "1"
  ${EndIf}
  !ifdef VIGEM_SETUP
    nsExec::ExecToLog '"$SetupHelper" vigem-status'
    Pop $0
    ${If} $0 == 0
      SectionSetText ${ViGemComponent} "ViGEmBus (already installed, will be reused)"
      SectionSetFlags ${ViGemComponent} ${SF_RO}
    ${ElseIf} $0 != 10
      SectionSetText ${ViGemComponent} "ViGEmBus (existing or unverified, preserved)"
      SectionSetFlags ${ViGemComponent} ${SF_RO}
    ${EndIf}
  !endif
  !ifdef VDD_PACKAGE
    nsExec::ExecToLog '"$SetupHelper" vdd-status'
    Pop $0
    ${If} $0 == 0
      SectionSetText ${VddComponent} "Virtual display driver (SideLanternVDD, installed - will update)"
    ${ElseIf} $0 == 21
      SectionSetText ${VddComponent} "Virtual display driver (SideLanternVDD, disabled - will repair)"
    ${EndIf}
  !endif
  !ifdef HID_PACKAGE
    nsExec::ExecToLog '"$SetupHelper" hid-status'
    Pop $0
    ${If} $0 == 0
      SectionSetText ${HidComponent} "Virtual gamepad driver (SideLanternHID, installed - will update)"
    ${ElseIf} $0 == 21
      SectionSetText ${HidComponent} "Virtual gamepad driver (SideLanternHID, disabled - will repair)"
    ${EndIf}
  !endif
FunctionEnd

Function .onInstSuccess
  Delete "$SetupHelper"
FunctionEnd

Function .onInstFailed
  Delete "$SetupHelper"
FunctionEnd

Function CleanSetupHelper
  Delete "$SetupHelper"
FunctionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${HostComponent} "Installs the SideLantern app and Windows service for Moonlight streaming."
  !ifdef VIGEM_SETUP
    !insertmacro MUI_DESCRIPTION_TEXT ${ViGemComponent} "Enables virtual gamepad input from Moonlight. A compatible installed copy is reused."
  !endif
  !ifdef VDD_PACKAGE
    !insertmacro MUI_DESCRIPTION_TEXT ${VddComponent} "Installs SideLanternVDD, an on-demand dynamic virtual Windows monitor for wireless second-screen streaming."
  !endif
  !ifdef HID_PACKAGE
    !insertmacro MUI_DESCRIPTION_TEXT ${HidComponent} "Installs SideLanternHID, a user-mode VHF virtual gamepad driver supporting DualSense and Switch Pro controllers alongside ViGEmBus."
  !endif
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" uninstall'
  Pop $0
  ${If} $0 != 0
    SetErrorLevel 1
    Abort "SideLantern could not be uninstalled. Exit SideLantern from the tray and see the Setup detail log."
  ${EndIf}
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" vdd-uninstall'
  Pop $0
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    DetailPrint "SideLanternVDD uninstall returned $0."
  ${EndIf}
  nsExec::ExecToLog '"$INSTDIR\resources\SetupSupport.exe" hid-uninstall'
  Pop $0
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    DetailPrint "SideLanternHID uninstall returned $0."
  ${EndIf}
  DeleteRegKey /ifempty HKLM "${SETUP_KEY}"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"
  Delete "$SMPROGRAMS\SideLantern\SideLantern.lnk"
  RMDir "$SMPROGRAMS\SideLantern"
  Delete "$INSTDIR\resources\ViGEmBusSetup.exe"
  Delete "$INSTDIR\resources\vdd-driver\SideLanternVDD.inf"
  Delete "$INSTDIR\resources\vdd-driver\SideLanternVDD.dll"
  Delete "$INSTDIR\resources\vdd-driver\sidelanternvdd.cat"
  Delete "$INSTDIR\resources\vdd-driver\SideLanternVDD.cer"
  Delete "$INSTDIR\resources\vdd-driver\manifest.json"
  Delete "$INSTDIR\resources\vdd-driver\LICENSE.txt"
  Delete "$INSTDIR\resources\vdd-driver\NOTICE.txt"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.inf"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.dll"
  Delete "$INSTDIR\resources\vdd-driver\MttVDD.cat"
  Delete "$INSTDIR\resources\vdd-driver\vdd_settings.xml"
  RMDir "$INSTDIR\resources\vdd-driver"
  Delete "$INSTDIR\resources\hid-driver\SideLanternHID.inf"
  Delete "$INSTDIR\resources\hid-driver\SideLanternHID.dll"
  Delete "$INSTDIR\resources\hid-driver\sidelanternhid.cat"
  Delete "$INSTDIR\resources\hid-driver\SideLanternHID.cer"
  Delete "$INSTDIR\resources\hid-driver\manifest.json"
  Delete "$INSTDIR\resources\hid-driver\LICENSE.txt"
  Delete "$INSTDIR\resources\hid-driver\NOTICE.txt"
  RMDir "$INSTDIR\resources\hid-driver"
  Delete "$INSTDIR\Uninstall.exe"
  !insertmacro DeletePayload
  ; Remove files the payload list cannot know about, because Setup refuses to
  ; install into a folder that still exists after a previous uninstall.
  RMDir /r "$INSTDIR"
SectionEnd
