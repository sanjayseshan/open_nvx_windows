; NVX OpenRM Universal Windows Driver Installer (NSIS 3.x)
; Single self-packaged .exe supporting:
;   - Windows 95 / 98 / ME (9x VxD/DRV)
;   - Windows NT 4.0 (NT4 miniport/DDI)
;   - Windows 2000 / XP / 2003 x86 & x64 (XDDM + OpenGL + DirectX via WineD3D)
;   - Windows Vista / 7 / 8 / 10 / 11 x86 & x64 (WDDM)
; Handles fresh installs, upgrades (/REBOOTOK for locked files), PnP updates,
; Add/Remove Programs uninstallation, and reboot prompting / silent /REBOOT.

!ifndef VERSION
  !define VERSION "620.85.02.600"
!endif
!ifndef VI_VERSION
  !define VI_VERSION "620.85.2.600"
!endif
!ifndef STAGE_DIR
  !error "STAGE_DIR must be defined"
!endif
!ifndef PNP_HELPER_X86
  !error "PNP_HELPER_X86 must be defined"
!endif
!ifndef PNP_HELPER_X64
  !error "PNP_HELPER_X64 must be defined"
!endif
!ifndef OUT_FILE
  !define OUT_FILE "NVX-Setup-Universal-v${VERSION}.exe"
!endif

!define PRODUCT_NAME "NVIDIA OpenRM Universal Driver"
!define PRODUCT_PUBLISHER "NVIDIA Corporation (Community Port)"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\NVX_OpenRM_XDDM"

Name "${PRODUCT_NAME} v${VERSION}"
OutFile "${OUT_FILE}"
InstallDir "C:\nvx_driver"
RequestExecutionLevel admin
SetCompressor lzma
ShowInstDetails show
ShowUninstDetails show

VIProductVersion "${VI_VERSION}"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "CompanyName" "${PRODUCT_PUBLISHER}"
VIAddVersionKey "FileDescription" "NVX OpenRM Universal Driver Installer (9x/NT4/XDDM/WDDM x86/x64)"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "OpenRM 535 / Community Port"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

Var SysDrive
Var BackupDir
Var Target
Var TargetLabel
Var PrevVersion
Var DriverWasActive
Var NoReboot

!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_NOAUTOCLOSE

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "English"

;------------------------------------------------------------------------------
; Helper Macros
;------------------------------------------------------------------------------
!macro BackupIfMissing src dst
  IfFileExists "${dst}" +3 0
    IfFileExists "${src}" 0 +2
      CopyFiles /SILENT "${src}" "${dst}"
!macroend

!macro InstallFileRebootOk src_file dst_dir dst_name
  SetOutPath "${dst_dir}"
  File "/oname=${dst_name}.nvxnew" "${src_file}"
  ClearErrors
  Delete "${dst_dir}\${dst_name}"
  ${If} ${Errors}
    DetailPrint "Locked in use: scheduling ${dst_dir}\${dst_name} for replacement on reboot."
    Rename /REBOOTOK "${dst_dir}\${dst_name}.nvxnew" "${dst_dir}\${dst_name}"
    SetRebootFlag true
  ${Else}
    Rename "${dst_dir}\${dst_name}.nvxnew" "${dst_dir}\${dst_name}"
  ${EndIf}
!macroend

;------------------------------------------------------------------------------
; Initialization: OS/Arch Auto-Detection, Privileges, Upgrade Detection
;------------------------------------------------------------------------------
Function .onInit
  StrCpy $SysDrive $WINDIR 2
  StrCpy $NoReboot "0"
  StrCpy $Target ""

  ${GetParameters} $0
  ${GetOptions} $0 "/NOREBOOT" $1
  ${IfNot} ${Errors}
    StrCpy $NoReboot "1"
  ${EndIf}
  ${GetOptions} $0 "/NORESTART" $1
  ${IfNot} ${Errors}
    StrCpy $NoReboot "1"
  ${EndIf}
  ${GetOptions} $0 "/TARGET=" $1
  ${IfNot} ${Errors}
    StrCpy $Target $1
  ${EndIf}

  ; Auto-detect OS and CPU architecture unless /TARGET= was explicitly supplied
  ${If} $Target == ""
    ${If} ${IsWin95}
    ${OrIf} ${IsWin98}
    ${OrIf} ${IsWinME}
      StrCpy $Target "win9x"
    ${ElseIf} ${IsWinNT4}
      StrCpy $Target "nt4"
    ${ElseIf} ${AtLeastWinVista}
      ${If} ${RunningX64}
        StrCpy $Target "wddm_x64"
      ${Else}
        StrCpy $Target "wddm_x86"
      ${EndIf}
    ${Else}
      ${If} ${RunningX64}
        StrCpy $Target "xddm_x64"
      ${Else}
        StrCpy $Target "xddm_x86"
      ${EndIf}
    ${EndIf}
  ${EndIf}

  ${If} $Target == "win9x"
    StrCpy $TargetLabel "Windows 95/98/ME (9x VxD/DRV)"
    StrCpy $INSTDIR "$SysDrive\DRIVERS\NVX"
    StrCpy $BackupDir "$SysDrive\nvx_backup_9x"
  ${ElseIf} $Target == "nt4"
    StrCpy $TargetLabel "Windows NT 4.0 (XDDM/NT4)"
    StrCpy $INSTDIR "$SysDrive\nvx_driver_nt4"
    StrCpy $BackupDir "$SysDrive\nvx_backup_nt4"
  ${ElseIf} $Target == "xddm_x86"
    StrCpy $TargetLabel "Windows 2000/XP/2003 x86 (XDDM)"
    StrCpy $INSTDIR "$SysDrive\nvx_driver_x86"
    StrCpy $BackupDir "$SysDrive\nvx_backup_x86"
  ${ElseIf} $Target == "xddm_x64"
    StrCpy $TargetLabel "Windows XP/2003 x64 (XDDM + WoW64)"
    StrCpy $INSTDIR "$SysDrive\nvx_driver"
    StrCpy $BackupDir "$SysDrive\nvx_backup"
  ${ElseIf} $Target == "wddm_x86"
    StrCpy $TargetLabel "Windows Vista+ x86 (WDDM)"
    StrCpy $INSTDIR "$SysDrive\nvx_driver_wddm"
    StrCpy $BackupDir "$SysDrive\nvx_backup_wddm"
  ${ElseIf} $Target == "wddm_x64"
    StrCpy $TargetLabel "Windows Vista+ x64 (WDDM)"
    StrCpy $INSTDIR "$SysDrive\nvx_driver_wddm"
    StrCpy $BackupDir "$SysDrive\nvx_backup_wddm"
  ${Else}
    MessageBox MB_ICONSTOP|MB_OK "Unsupported /TARGET=$Target. Valid: win9x, nt4, xddm_x86, xddm_x64, wddm_x86, wddm_x64."
    Abort
  ${EndIf}

  ; Admin check on NT-based Windows
  ${If} $Target != "win9x"
    UserInfo::GetAccountType
    Pop $0
    ${If} $0 != "Admin"
    ${AndIf} $0 != "Power"
      MessageBox MB_ICONSTOP|MB_OK "Administrator privileges are required to install the NVX display driver."
      Abort
    ${EndIf}
  ${EndIf}

  ${If} $Target == "xddm_x64"
  ${OrIf} $Target == "wddm_x64"
    SetRegView 64
  ${Else}
    SetRegView 32
  ${EndIf}

  ReadRegStr $PrevVersion HKLM "${UNINST_KEY}" "DisplayVersion"
  StrCpy $DriverWasActive "0"

  ${If} $Target != "win9x"
    InitPluginsDir
    ${If} $Target == "xddm_x64"
    ${OrIf} $Target == "wddm_x64"
      File "/oname=$PLUGINSDIR\nvx_pnp.exe" "${PNP_HELPER_X64}"
      ${DisableX64FSRedirection}
    ${Else}
      File "/oname=$PLUGINSDIR\nvx_pnp.exe" "${PNP_HELPER_X86}"
    ${EndIf}
    nsExec::Exec '"$PLUGINSDIR\nvx_pnp.exe" is-driver-active'
    Pop $0
    ${If} $Target == "xddm_x64"
    ${OrIf} $Target == "wddm_x64"
      ${EnableX64FSRedirection}
    ${EndIf}
    ${If} $0 == 1
      StrCpy $DriverWasActive "1"
    ${EndIf}
  ${EndIf}
FunctionEnd

Function .onInstSuccess
  ; Auto-reboot by default after install since loading/binding the display driver
  ; can turn the screen black; pass /NOREBOOT or /NORESTART to opt out.
  ${If} $NoReboot == "0"
    Reboot
  ${ElseIf} ${Silent}
    ${If} ${RebootFlag}
      SetErrorLevel 3010
    ${EndIf}
  ${EndIf}
FunctionEnd

Function EnsureTestSigningVistaPlus
  ${If} $Target == "wddm_x64"
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$PLUGINSDIR\nvx_pnp.exe" check-testsign'
  Pop $0
  ${If} $Target == "wddm_x64"
    ${EnableX64FSRedirection}
  ${EndIf}

  ${If} $0 != 0
    ${If} ${Silent}
      DetailPrint "Test Signing is disabled; enabling via bcdedit /set testsigning on..."
      ${If} $Target == "wddm_x64"
        ${DisableX64FSRedirection}
      ${EndIf}
      nsExec::ExecToLog '"$SYSDIR\bcdedit.exe" /set testsigning on'
      Pop $1
      ${If} $Target == "wddm_x64"
        ${EnableX64FSRedirection}
      ${EndIf}
      ${If} $1 != 0
        DetailPrint "WARNING: bcdedit /set testsigning on failed (exit=$1). Secure Boot may be enabled."
      ${EndIf}
    ${Else}
      MessageBox MB_ICONEXCLAMATION|MB_YESNO "Windows Test Signing is not enabled.$\r$\nUnsigned WDDM drivers require Test Signing on Vista and newer.$\r$\n$\r$\nEnable Test Signing now (bcdedit /set testsigning on)?" IDYES enable_ts IDNO skip_ts
      enable_ts:
        DetailPrint "Enabling Test Signing via bcdedit /set testsigning on..."
        ${If} $Target == "wddm_x64"
          ${DisableX64FSRedirection}
        ${EndIf}
        nsExec::ExecToLog '"$SYSDIR\bcdedit.exe" /set testsigning on'
        Pop $1
        ${If} $Target == "wddm_x64"
          ${EnableX64FSRedirection}
        ${EndIf}
        ${If} $1 != 0
          MessageBox MB_ICONEXCLAMATION|MB_YESNO "Failed to enable Test Signing (bcdedit exit=$1). Secure Boot may be enabled.$\r$\nDisable Secure Boot in BIOS/UEFI and run 'bcdedit /set testsigning on' as Administrator.$\r$\n$\r$\nContinue installation anyway?" IDYES skip_ts IDNO abort_ts
          abort_ts:
            Abort "Installation cancelled: Test Signing could not be enabled."
        ${EndIf}
      skip_ts:
    ${EndIf}
  ${EndIf}
FunctionEnd

;------------------------------------------------------------------------------
; Main Driver Section (Auto-Dispatched by Detected OS & Architecture)
;------------------------------------------------------------------------------
Section "NVX Display Driver (Auto-Detected)" SecCore
  SectionIn RO

  DetailPrint "Detected target: $TargetLabel ($Target)"
  ${If} $PrevVersion != ""
    DetailPrint "Upgrading existing NVX installation (v$PrevVersion -> v${VERSION})..."
  ${Else}
    DetailPrint "Performing fresh NVX installation (v${VERSION})..."
  ${EndIf}

  ; =========================================================================
  ; TARGET: Windows 95 / 98 / ME (9x)
  ; =========================================================================
  ${If} $Target == "win9x"
    DetailPrint "Backing up existing Windows 9x graphics files to $BackupDir..."
    CreateDirectory "$BackupDir\SYSTEM"
    !insertmacro BackupIfMissing "$WINDIR\SYSTEM\d3d9.dll" "$BackupDir\SYSTEM\d3d9.dll"
    !insertmacro BackupIfMissing "$WINDIR\SYSTEM\d3d8.dll" "$BackupDir\SYSTEM\d3d8.dll"
    !insertmacro BackupIfMissing "$WINDIR\SYSTEM\ddraw.dll" "$BackupDir\SYSTEM\ddraw.dll"
    !insertmacro BackupIfMissing "$BackupDir\SYSTEM\d3d9.dll" "$WINDIR\SYSTEM\msd3d9.dll"
    !insertmacro BackupIfMissing "$BackupDir\SYSTEM\d3d8.dll" "$WINDIR\SYSTEM\msd3d8.dll"
    !insertmacro BackupIfMissing "$BackupDir\SYSTEM\ddraw.dll" "$WINDIR\SYSTEM\ddsys.dll"

    DetailPrint "Staging Windows 9x driver and 3D stack to $INSTDIR..."
    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\win9x\nvx.inf"
    File "${STAGE_DIR}\win9x\nvx.drv"
    File "${STAGE_DIR}\win9x\nvx.vxd"
    File "${STAGE_DIR}\win9x\nvxrm.dll"
    File "${STAGE_DIR}\win9x\GSPGA10X.BIN"
    File "${STAGE_DIR}\win9x\UCGA10X.BIN"
    File /nonfatal "${STAGE_DIR}\win9x\nvxogl32.dll"
    File /nonfatal "${STAGE_DIR}\win9x\README.txt"
    !if /FileExists "${STAGE_DIR}\win9x\d3d\d3d9.dll"
      SetOutPath "$INSTDIR\D3D"
      File "${STAGE_DIR}\win9x\d3d\*.*"
    !endif

    DetailPrint "Installing Windows 9x driver, firmware, OpenGL, and DirectX globally..."
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\nvx.inf" "$WINDIR\INF" "NVX.INF"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\nvx.drv" "$WINDIR\SYSTEM" "NVX.DRV"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\nvx.vxd" "$WINDIR\SYSTEM" "NVX.VXD"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\nvxrm.dll" "$WINDIR\SYSTEM" "NVXRM.DLL"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\GSPGA10X.BIN" "$WINDIR\SYSTEM" "GSPGA10X.BIN"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\UCGA10X.BIN" "$WINDIR\SYSTEM" "UCGA10X.BIN"
    !if /FileExists "${STAGE_DIR}\win9x\nvxogl32.dll"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\nvxogl32.dll" "$WINDIR\SYSTEM" "NVXOGL32.DLL"
      WriteRegStr HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\OpenGLDrivers" "NVX" "nvxogl32.dll"
    !endif
    !if /FileExists "${STAGE_DIR}\win9x\d3d\d3d9.dll"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\nvx_nvk.dll" "$WINDIR\SYSTEM" "NVX_NVK.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\d3d9.dll" "$WINDIR\SYSTEM" "D3D9.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\d3d8.dll" "$WINDIR\SYSTEM" "D3D8.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\ddraw.dll" "$WINDIR\SYSTEM" "DDRAW.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\wined3d.dll" "$WINDIR\SYSTEM" "WINED3D.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\wined9.dll" "$WINDIR\SYSTEM" "WINED9.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\wined8.dll" "$WINDIR\SYSTEM" "WINED8.DLL"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\win9x\d3d\winedd.dll" "$WINDIR\SYSTEM" "WINEDD.DLL"
      WriteRegStr HKLM "SOFTWARE\D9Switcher" "global" "wine"
    !endif
    DetailPrint "Win9x driver and 3D stack installed globally. If not bound automatically, use Device Manager -> Have Disk -> $INSTDIR\nvx.inf."
    SetRebootFlag true

  ; =========================================================================
  ; TARGET: Windows NT 4.0
  ; =========================================================================
  ${ElseIf} $Target == "nt4"
    CreateDirectory "$BackupDir\drivers"
    CreateDirectory "$BackupDir\System32"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\nvxmp.sys" "$BackupDir\drivers\nvxmp.sys"
    !insertmacro BackupIfMissing "$SYSDIR\nvxdisp.dll" "$BackupDir\System32\nvxdisp.dll"

    !insertmacro InstallFileRebootOk "${STAGE_DIR}\nt4\nvxmp.sys" "$SYSDIR\drivers" "nvxmp.sys"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\nt4\gsp_ga10x.bin" "$SYSDIR\drivers" "gsp_ga10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\nt4\gsp_tu10x.bin" "$SYSDIR\drivers" "gsp_tu10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\nt4\nvxdisp.dll" "$SYSDIR" "nvxdisp.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\nt4\nvx_nt4.inf" "$WINDIR\inf" "nvx_nt4.inf"

    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\nt4\nvx_nt4.inf"
    File "${STAGE_DIR}\nt4\nvxmp.sys"
    File "${STAGE_DIR}\nt4\nvxdisp.dll"
    File "${STAGE_DIR}\nt4\gsp_ga10x.bin"
    File "${STAGE_DIR}\nt4\gsp_tu10x.bin"
    File "/oname=nvx_pnp.exe" "${PNP_HELPER_X86}"

    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Type" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Start" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ErrorControl" 0
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ImagePath" "system32\DRIVERS\nvxmp.sys"
    WriteRegStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Group" "Video"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "VgaCompatible" 0
    nsExec::ExecToLog '"$INSTDIR\nvx_pnp.exe" install "$INSTDIR\nvx_nt4.inf"'
    Pop $0
    SetRebootFlag true

  ; =========================================================================
  ; TARGET: Windows 2000 / XP / 2003 x86 (XDDM)
  ; =========================================================================
  ${ElseIf} $Target == "xddm_x86"
    CreateDirectory "$BackupDir\drivers"
    CreateDirectory "$BackupDir\System32"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\nvxmp.sys" "$BackupDir\drivers\nvxmp.sys"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\gsp_ga10x.bin" "$BackupDir\drivers\gsp_ga10x.bin"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\gsp_tu10x.bin" "$BackupDir\drivers\gsp_tu10x.bin"
    !insertmacro BackupIfMissing "$SYSDIR\nvxdisp.dll" "$BackupDir\System32\nvxdisp.dll"
    !insertmacro BackupIfMissing "$SYSDIR\nvxogl32.dll" "$BackupDir\System32\nvxogl32.dll"
    !insertmacro BackupIfMissing "$SYSDIR\d3d9.dll" "$BackupDir\System32\d3d9.dll"
    !insertmacro BackupIfMissing "$SYSDIR\d3d8.dll" "$BackupDir\System32\d3d8.dll"
    !insertmacro BackupIfMissing "$SYSDIR\ddraw.dll" "$BackupDir\System32\ddraw.dll"
    !insertmacro BackupIfMissing "$SYSDIR\wined3d.dll" "$BackupDir\System32\wined3d.dll"
    !insertmacro BackupIfMissing "$SYSDIR\wined8.dll" "$BackupDir\System32\wined8.dll"
    !insertmacro BackupIfMissing "$SYSDIR\wined9.dll" "$BackupDir\System32\wined9.dll"
    !insertmacro BackupIfMissing "$SYSDIR\winedd.dll" "$BackupDir\System32\winedd.dll"
    !insertmacro BackupIfMissing "$SYSDIR\nvx_nvk.dll" "$BackupDir\System32\nvx_nvk.dll"
    !insertmacro BackupIfMissing "$BackupDir\System32\d3d9.dll" "$SYSDIR\msd3d9.dll"

    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\nvxmp.sys" "$SYSDIR\drivers" "nvxmp.sys"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\gsp_ga10x.bin" "$SYSDIR\drivers" "gsp_ga10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\gsp_tu10x.bin" "$SYSDIR\drivers" "gsp_tu10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\nvxdisp.dll" "$SYSDIR" "nvxdisp.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\nvxogl32.dll" "$SYSDIR" "nvxogl32.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\d3d9.dll" "$SYSDIR" "d3d9.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\d3d8.dll" "$SYSDIR" "d3d8.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\ddraw.dll" "$SYSDIR" "ddraw.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\wined3d.dll" "$SYSDIR" "wined3d.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\wined8.dll" "$SYSDIR" "wined8.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\wined9.dll" "$SYSDIR" "wined9.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\winedd.dll" "$SYSDIR" "winedd.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\nvx_nvk.dll" "$SYSDIR" "nvx_nvk.dll"
    !if /FileExists "${STAGE_DIR}\xddm_x86\ucrtbase.dll"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\ucrtbase.dll" "$SYSDIR" "ucrtbase.dll"
    !endif
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x86\nvx.inf" "$WINDIR\inf" "nvx.inf"

    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\xddm_x86\*.*"
    File "/oname=nvx_pnp.exe" "${PNP_HELPER_X86}"

    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Type" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Start" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ErrorControl" 0
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Tag" 2
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ImagePath" "system32\DRIVERS\nvxmp.sys"
    WriteRegStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Group" "Video"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "MultiFunctionSupported" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "VgaCompatible" 0
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "OpenRmEnableUnsupportedGpus" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.BitsPerPel" 32
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.XResolution" 1920
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.YResolution" 1080
    WriteRegStr HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Dll" "nvxogl32.dll"
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "DriverVersion" 65536
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Flags" 1
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Version" 2
    WriteRegStr HKLM "SOFTWARE\D9Switcher" "global" "wine"

    nsExec::ExecToLog '"$INSTDIR\nvx_pnp.exe" install "$INSTDIR\nvx.inf"'
    Pop $0
    ${If} $0 == 10
    ${OrIf} $DriverWasActive == "1"
      SetRebootFlag true
    ${EndIf}

  ; =========================================================================
  ; TARGET: Windows XP / 2003 x64 (XDDM + WoW64)
  ; =========================================================================
  ${ElseIf} $Target == "xddm_x64"
    CreateDirectory "$BackupDir\drivers"
    CreateDirectory "$BackupDir\System32"
    CreateDirectory "$BackupDir\SysWOW64"
    ${DisableX64FSRedirection}
    !insertmacro BackupIfMissing "$SYSDIR\drivers\nvxmp.sys" "$BackupDir\drivers\nvxmp.sys"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\gsp_ga10x.bin" "$BackupDir\drivers\gsp_ga10x.bin"
    !insertmacro BackupIfMissing "$SYSDIR\drivers\gsp_tu10x.bin" "$BackupDir\drivers\gsp_tu10x.bin"
    !insertmacro BackupIfMissing "$SYSDIR\nvxdisp.dll" "$BackupDir\System32\nvxdisp.dll"
    !insertmacro BackupIfMissing "$SYSDIR\nvxmesa.dll" "$BackupDir\System32\nvxmesa.dll"
    !insertmacro BackupIfMissing "$SYSDIR\nvxogl64.dll" "$BackupDir\System32\nvxogl64.dll"
    !insertmacro BackupIfMissing "$SYSDIR\nvx_nvk.dll" "$BackupDir\System32\nvx_nvk.dll"
    !insertmacro BackupIfMissing "$SYSDIR\d3d9.dll" "$BackupDir\System32\d3d9.dll"
    !insertmacro BackupIfMissing "$SYSDIR\d3d8.dll" "$BackupDir\System32\d3d8.dll"
    !insertmacro BackupIfMissing "$SYSDIR\ddraw.dll" "$BackupDir\System32\ddraw.dll"
    !insertmacro BackupIfMissing "$SYSDIR\wined3d.dll" "$BackupDir\System32\wined3d.dll"
    !insertmacro BackupIfMissing "$SYSDIR\libwine.dll" "$BackupDir\System32\libwine.dll"
    ${EnableX64FSRedirection}

    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\nvxogl32.dll" "$BackupDir\SysWOW64\nvxogl32.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\d3d9.dll" "$BackupDir\SysWOW64\d3d9.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\d3d8.dll" "$BackupDir\SysWOW64\d3d8.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\ddraw.dll" "$BackupDir\SysWOW64\ddraw.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\wined3d.dll" "$BackupDir\SysWOW64\wined3d.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\wined8.dll" "$BackupDir\SysWOW64\wined8.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\wined9.dll" "$BackupDir\SysWOW64\wined9.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\winedd.dll" "$BackupDir\SysWOW64\winedd.dll"
    !insertmacro BackupIfMissing "$WINDIR\SysWOW64\nvx_nvk.dll" "$BackupDir\SysWOW64\nvx_nvk.dll"
    !insertmacro BackupIfMissing "$BackupDir\SysWOW64\d3d9.dll" "$WINDIR\SysWOW64\msd3d9.dll"

    ${DisableX64FSRedirection}
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvxmp.sys" "$SYSDIR\drivers" "nvxmp.sys"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\gsp_ga10x.bin" "$SYSDIR\drivers" "gsp_ga10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\gsp_tu10x.bin" "$SYSDIR\drivers" "gsp_tu10x.bin"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvxdisp.dll" "$SYSDIR" "nvxdisp.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvxmesa.dll" "$SYSDIR" "nvxmesa.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvxogl64.dll" "$SYSDIR" "nvxogl64.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvx_nvk.dll" "$SYSDIR" "nvx_nvk.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\d3d9.dll" "$SYSDIR" "d3d9.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\d3d8.dll" "$SYSDIR" "d3d8.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\ddraw.dll" "$SYSDIR" "ddraw.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\wined3d.dll" "$SYSDIR" "wined3d.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\libwine.dll" "$SYSDIR" "libwine.dll"
    !if /FileExists "${STAGE_DIR}\xddm_x64\ucrtbase.dll"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\ucrtbase.dll" "$SYSDIR" "ucrtbase.dll"
    !endif
    ${EnableX64FSRedirection}

    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvxogl32.dll" "$WINDIR\SysWOW64" "nvxogl32.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\d3d9.dll" "$WINDIR\SysWOW64" "d3d9.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\d3d8.dll" "$WINDIR\SysWOW64" "d3d8.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\ddraw.dll" "$WINDIR\SysWOW64" "ddraw.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\wined3d.dll" "$WINDIR\SysWOW64" "wined3d.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\wined8.dll" "$WINDIR\SysWOW64" "wined8.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\wined9.dll" "$WINDIR\SysWOW64" "wined9.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\winedd.dll" "$WINDIR\SysWOW64" "winedd.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\nvx_nvk.dll" "$WINDIR\SysWOW64" "nvx_nvk.dll"
    !if /FileExists "${STAGE_DIR}\xddm_x64\x86\ucrtbase.dll"
      !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\x86\ucrtbase.dll" "$WINDIR\SysWOW64" "ucrtbase.dll"
    !endif
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\xddm_x64\nvx.inf" "$WINDIR\inf" "nvx.inf"

    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\xddm_x64\*.*"
    File "/oname=nvx_pnp.exe" "${PNP_HELPER_X64}"
    SetOutPath "$INSTDIR\x86"
    File "${STAGE_DIR}\xddm_x64\x86\*.*"

    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Type" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Start" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ErrorControl" 0
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Tag" 2
    WriteRegExpandStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "ImagePath" "system32\DRIVERS\nvxmp.sys"
    WriteRegStr HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "Group" "Video"
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp" "MultiFunctionSupported" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "VgaCompatible" 0
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "OpenRmEnableUnsupportedGpus" 1
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.BitsPerPel" 32
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.XResolution" 1920
    WriteRegDWORD HKLM "SYSTEM\CurrentControlSet\Services\nvxmp\Device0" "DefaultSettings.YResolution" 1080
    WriteRegStr HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Dll" "nvxogl64.dll"
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "DriverVersion" 65536
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Flags" 1
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Version" 2
    SetRegView 32
    WriteRegStr HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Dll" "nvxogl32.dll"
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "DriverVersion" 65536
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Flags" 1
    WriteRegDWORD HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp" "Version" 2
    WriteRegStr HKLM "SOFTWARE\D9Switcher" "global" "wine"
    SetRegView 64

    ${DisableX64FSRedirection}
    nsExec::ExecToLog '"$INSTDIR\nvx_pnp.exe" install "$INSTDIR\nvx.inf"'
    Pop $0
    ${EnableX64FSRedirection}
    ${If} $0 == 10
    ${OrIf} $DriverWasActive == "1"
      SetRebootFlag true
    ${EndIf}

  ; =========================================================================
  ; TARGET: Windows Vista+ x86 (WDDM)
  ; =========================================================================
  ${ElseIf} $Target == "wddm_x86"
    Call EnsureTestSigningVistaPlus
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_wddm32.sys" "$SYSDIR\drivers" "nvx_wddm32.sys"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_umd32.dll" "$SYSDIR" "nvx_umd32.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_wddm.inf" "$WINDIR\inf" "nvx_wddm.inf"

    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\wddm\nvx_wddm.inf"
    File "${STAGE_DIR}\wddm\nvx_wddm32.sys"
    File "${STAGE_DIR}\wddm\nvx_umd32.dll"
    ; 3D runtime the INF copies during PnP install (WineD3D on the Zink ICD).
    File /nonfatal "${STAGE_DIR}\wddm\nvxogl32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_nvk32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_d3d9w32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\wined3d32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_test.cer"
    File "/oname=nvx_pnp.exe" "${PNP_HELPER_X86}"

    !if /FileExists "${STAGE_DIR}\wddm\nvx_test.cer"
      nsExec::ExecToLog '"$SYSDIR\certutil.exe" -addstore -f Root "$INSTDIR\nvx_test.cer"'
      Pop $0
      nsExec::ExecToLog '"$SYSDIR\certutil.exe" -addstore -f TrustedPublisher "$INSTDIR\nvx_test.cer"'
      Pop $0
    !endif

    nsExec::ExecToLog '"$INSTDIR\nvx_pnp.exe" install-pnp "$INSTDIR\nvx_wddm.inf"'
    Pop $0
    ${If} $0 == 10
    ${OrIf} $DriverWasActive == "1"
      SetRebootFlag true
    ${EndIf}

  ; =========================================================================
  ; TARGET: Windows Vista+ x64 (WDDM)
  ; =========================================================================
  ${ElseIf} $Target == "wddm_x64"
    Call EnsureTestSigningVistaPlus
    ${DisableX64FSRedirection}
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_wddm64.sys" "$SYSDIR\drivers" "nvx_wddm64.sys"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_umd64.dll" "$SYSDIR" "nvx_umd64.dll"
    ${EnableX64FSRedirection}
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_umd32.dll" "$WINDIR\SysWOW64" "nvx_umd32.dll"
    !insertmacro InstallFileRebootOk "${STAGE_DIR}\wddm\nvx_wddm.inf" "$WINDIR\inf" "nvx_wddm.inf"

    SetOutPath "$INSTDIR"
    File "${STAGE_DIR}\wddm\nvx_wddm.inf"
    File "${STAGE_DIR}\wddm\nvx_wddm64.sys"
    File "${STAGE_DIR}\wddm\nvx_umd64.dll"
    File "${STAGE_DIR}\wddm\nvx_umd32.dll"
    ; 3D runtime the INF copies during PnP install (WineD3D on the Zink ICD).
    File /nonfatal "${STAGE_DIR}\wddm\nvxogl64.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvxogl32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_nvk.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_nvk32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_d3d9w.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_d3d9w32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\wined3d.dll"
    File /nonfatal "${STAGE_DIR}\wddm\wined3d32.dll"
    File /nonfatal "${STAGE_DIR}\wddm\libwine.dll"
    File /nonfatal "${STAGE_DIR}\wddm\nvx_test.cer"
    File "/oname=nvx_pnp.exe" "${PNP_HELPER_X64}"

    !if /FileExists "${STAGE_DIR}\wddm\nvx_test.cer"
      ${DisableX64FSRedirection}
      nsExec::ExecToLog '"$SYSDIR\certutil.exe" -addstore -f Root "$INSTDIR\nvx_test.cer"'
      Pop $0
      nsExec::ExecToLog '"$SYSDIR\certutil.exe" -addstore -f TrustedPublisher "$INSTDIR\nvx_test.cer"'
      Pop $0
      ${EnableX64FSRedirection}
    !endif

    ${DisableX64FSRedirection}
    nsExec::ExecToLog '"$INSTDIR\nvx_pnp.exe" install-pnp "$INSTDIR\nvx_wddm.inf"'
    Pop $0
    ${EnableX64FSRedirection}
    ${If} $0 == 10
    ${OrIf} $DriverWasActive == "1"
      SetRebootFlag true
    ${EndIf}
  ${EndIf}

  ; Always mark reboot required (display driver binding may blank the screen)
  SetRebootFlag true

  ; Write Uninstaller & Add/Remove Programs metadata
  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${PRODUCT_NAME} ($TargetLabel)"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "InstalledTarget" "$Target"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
SectionEnd

;------------------------------------------------------------------------------
; Optional Diagnostic & Test Tools Section (XDDM x86 / x64)
;------------------------------------------------------------------------------
Section "Diagnostic & Acceleration Test Tools (C:\test_accel)" SecTests
  ${If} $Target == "xddm_x64"
    DetailPrint "Staging x64/x86 diagnostic tools to $SysDrive\test_accel..."
    SetOutPath "$SysDrive\test_accel"
    File "${STAGE_DIR}\xddm_x64\nvxmesa.dll"
    File "${STAGE_DIR}\xddm_x64\d3d9.dll"
    File "${STAGE_DIR}\xddm_x64\d3d8.dll"
    File "${STAGE_DIR}\xddm_x64\ddraw.dll"
    File "${STAGE_DIR}\xddm_x64\wined3d.dll"
    File "${STAGE_DIR}\xddm_x64\libwine.dll"
    SetOutPath "$SysDrive\test_accel\opengl"
    File /nonfatal "${STAGE_DIR}\xddm_x64\test_gpu_accel.exe"
    File /nonfatal "${STAGE_DIR}\xddm_x64\wglgears.exe"
    SetOutPath "$SysDrive\test_accel\x86"
    File "${STAGE_DIR}\xddm_x64\x86\d3d9.dll"
    File "${STAGE_DIR}\xddm_x64\x86\d3d8.dll"
    File "${STAGE_DIR}\xddm_x64\x86\ddraw.dll"
    File "${STAGE_DIR}\xddm_x64\x86\wined3d.dll"
    File "${STAGE_DIR}\xddm_x64\x86\wined8.dll"
    File "${STAGE_DIR}\xddm_x64\x86\wined9.dll"
    File "${STAGE_DIR}\xddm_x64\x86\winedd.dll"
    File "${STAGE_DIR}\xddm_x64\x86\nvx_nvk.dll"
    File /nonfatal "${STAGE_DIR}\xddm_x64\x86\test_gpu_accel32.exe"
    SetOutPath "$SysDrive\test_accel\x86\opengl"
    File /nonfatal "${STAGE_DIR}\xddm_x64\x86\test_gpu_accel32.exe"
    File /nonfatal "${STAGE_DIR}\xddm_x64\x86\wglgears32.exe"
  ${ElseIf} $Target == "xddm_x86"
    DetailPrint "Staging x86 diagnostic tools to $SysDrive\test_accel..."
    SetOutPath "$SysDrive\test_accel"
    File /nonfatal "${STAGE_DIR}\xddm_x86\test_3dmark_launch_diag.exe"
    SetOutPath "$SysDrive\test_accel\x86\opengl"
    File /nonfatal "${STAGE_DIR}\xddm_x86\test_gpu_accel32.exe"
    File /nonfatal "${STAGE_DIR}\xddm_x86\wglgears32.exe"
  ${Else}
    DetailPrint "Diagnostic test tools are for XDDM targets; skipping for $Target."
  ${EndIf}
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCore} "Auto-detects Windows 9x, NT 4.0, 2000/XP/2003 (XDDM x86/x64), or Vista+ (WDDM x86/x64) and installs or upgrades the matching driver."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecTests} "Stages optional OpenGL/Direct3D verification tools into C:\test_accel (XDDM targets only)."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

;------------------------------------------------------------------------------
; Uninstaller
;------------------------------------------------------------------------------
Section "Uninstall"
  StrCpy $SysDrive $WINDIR 2
  ${If} ${RunningX64}
    SetRegView 64
    ReadRegStr $Target HKLM "${UNINST_KEY}" "InstalledTarget"
    ${If} $Target == ""
      SetRegView 32
      ReadRegStr $Target HKLM "${UNINST_KEY}" "InstalledTarget"
    ${EndIf}
  ${Else}
    SetRegView 32
    ReadRegStr $Target HKLM "${UNINST_KEY}" "InstalledTarget"
  ${EndIf}

  ${If} $Target == "xddm_x64"
    StrCpy $BackupDir "$SysDrive\nvx_backup"
    SetRegView 64
    ${DisableX64FSRedirection}
    Delete /REBOOTOK "$SYSDIR\drivers\nvxmp.sys"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_ga10x.bin"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_tu10x.bin"
    Delete /REBOOTOK "$SYSDIR\nvxdisp.dll"
    Delete /REBOOTOK "$SYSDIR\nvxmesa.dll"
    Delete /REBOOTOK "$SYSDIR\nvxogl64.dll"
    Delete /REBOOTOK "$SYSDIR\nvx_nvk.dll"
    IfFileExists "$BackupDir\System32\d3d9.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\d3d9.dll" "$SYSDIR\d3d9.dll"
    IfFileExists "$BackupDir\System32\d3d8.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\d3d8.dll" "$SYSDIR\d3d8.dll"
    IfFileExists "$BackupDir\System32\ddraw.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\ddraw.dll" "$SYSDIR\ddraw.dll"
    Delete /REBOOTOK "$SYSDIR\wined3d.dll"
    Delete /REBOOTOK "$SYSDIR\libwine.dll"
    ${EnableX64FSRedirection}
    Delete /REBOOTOK "$WINDIR\SysWOW64\nvxogl32.dll"
    IfFileExists "$BackupDir\SysWOW64\d3d9.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SysWOW64\d3d9.dll" "$WINDIR\SysWOW64\d3d9.dll"
    IfFileExists "$BackupDir\SysWOW64\d3d8.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SysWOW64\d3d8.dll" "$WINDIR\SysWOW64\d3d8.dll"
    IfFileExists "$BackupDir\SysWOW64\ddraw.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SysWOW64\ddraw.dll" "$WINDIR\SysWOW64\ddraw.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\msd3d9.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\wined3d.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\wined8.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\wined9.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\winedd.dll"
    Delete /REBOOTOK "$WINDIR\SysWOW64\nvx_nvk.dll"
    DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp"
    SetRegView 32
    DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp"
    DeleteRegKey HKLM "SOFTWARE\D9Switcher"
    SetRegView 64
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\nvxmp"
    Delete /REBOOTOK "$WINDIR\inf\nvx.inf"
  ${ElseIf} $Target == "xddm_x86"
    StrCpy $BackupDir "$SysDrive\nvx_backup_x86"
    Delete /REBOOTOK "$SYSDIR\drivers\nvxmp.sys"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_ga10x.bin"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_tu10x.bin"
    Delete /REBOOTOK "$SYSDIR\nvxdisp.dll"
    Delete /REBOOTOK "$SYSDIR\nvxogl32.dll"
    IfFileExists "$BackupDir\System32\d3d9.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\d3d9.dll" "$SYSDIR\d3d9.dll"
    IfFileExists "$BackupDir\System32\d3d8.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\d3d8.dll" "$SYSDIR\d3d8.dll"
    IfFileExists "$BackupDir\System32\ddraw.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\System32\ddraw.dll" "$SYSDIR\ddraw.dll"
    Delete /REBOOTOK "$SYSDIR\msd3d9.dll"
    Delete /REBOOTOK "$SYSDIR\wined3d.dll"
    Delete /REBOOTOK "$SYSDIR\wined8.dll"
    Delete /REBOOTOK "$SYSDIR\wined9.dll"
    Delete /REBOOTOK "$SYSDIR\winedd.dll"
    Delete /REBOOTOK "$SYSDIR\nvx_nvk.dll"
    DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows NT\CurrentVersion\OpenGLDrivers\nvxdisp"
    DeleteRegKey HKLM "SOFTWARE\D9Switcher"
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\nvxmp"
    Delete /REBOOTOK "$WINDIR\inf\nvx.inf"
  ${ElseIf} $Target == "nt4"
    Delete /REBOOTOK "$SYSDIR\drivers\nvxmp.sys"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_ga10x.bin"
    Delete /REBOOTOK "$SYSDIR\drivers\gsp_tu10x.bin"
    Delete /REBOOTOK "$SYSDIR\nvxdisp.dll"
    Delete /REBOOTOK "$WINDIR\inf\nvx_nt4.inf"
    DeleteRegKey HKLM "SYSTEM\CurrentControlSet\Services\nvxmp"
  ${ElseIf} $Target == "wddm_x64"
    SetRegView 64
    ${DisableX64FSRedirection}
    Delete /REBOOTOK "$SYSDIR\drivers\nvx_wddm64.sys"
    Delete /REBOOTOK "$SYSDIR\nvx_umd64.dll"
    ${EnableX64FSRedirection}
    Delete /REBOOTOK "$WINDIR\SysWOW64\nvx_umd32.dll"
    Delete /REBOOTOK "$WINDIR\inf\nvx_wddm.inf"
  ${ElseIf} $Target == "wddm_x86"
    Delete /REBOOTOK "$SYSDIR\drivers\nvx_wddm32.sys"
    Delete /REBOOTOK "$SYSDIR\nvx_umd32.dll"
    Delete /REBOOTOK "$WINDIR\inf\nvx_wddm.inf"
  ${ElseIf} $Target == "win9x"
    StrCpy $BackupDir "$SysDrive\nvx_backup_9x"
    Delete /REBOOTOK "$WINDIR\INF\NVX.INF"
    Delete /REBOOTOK "$WINDIR\SYSTEM\NVX.DRV"
    Delete /REBOOTOK "$WINDIR\SYSTEM\NVX.VXD"
    Delete /REBOOTOK "$WINDIR\SYSTEM\NVXRM.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\GSPGA10X.BIN"
    Delete /REBOOTOK "$WINDIR\SYSTEM\UCGA10X.BIN"
    Delete /REBOOTOK "$WINDIR\SYSTEM\NVXOGL32.DLL"
    IfFileExists "$BackupDir\SYSTEM\d3d9.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SYSTEM\d3d9.dll" "$WINDIR\SYSTEM\D3D9.DLL"
    IfFileExists "$BackupDir\SYSTEM\d3d8.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SYSTEM\d3d8.dll" "$WINDIR\SYSTEM\D3D8.DLL"
    IfFileExists "$BackupDir\SYSTEM\ddraw.dll" 0 +2
      CopyFiles /SILENT "$BackupDir\SYSTEM\ddraw.dll" "$WINDIR\SYSTEM\DDRAW.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\MSD3D9.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\MSD3D8.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\DDSYS.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\MESA99.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\NVX_NVK.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\WINED3D.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\WINED9.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\WINED8.DLL"
    Delete /REBOOTOK "$WINDIR\SYSTEM\WINEDD.DLL"
    DeleteRegValue HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\OpenGLDrivers" "NVX"
    DeleteRegKey HKLM "SOFTWARE\D9Switcher"
  ${EndIf}

  DeleteRegKey HKLM "${UNINST_KEY}"
  RMDir /r /REBOOTOK "$INSTDIR"
  SetRebootFlag true
SectionEnd
