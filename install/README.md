# NVX Universal Windows Installer (`install/`)

Builds a single self-contained `.exe` installer (`NVX-Setup-Universal-v<VERSION>.exe`) using NSIS 3 and a native Win32 SetupAPI/NewDev helper (`nvx_pnp.c`).

## Supported Targets (Auto-Detected at Runtime)

| OS Family | Arch | Staged Source |
|---|---|---|
| Windows 95 / 98 / ME | x86 | `dist_win98/` |
| Windows NT 4.0 | x86 | `dist_nt4/` |
| Windows 2000 / XP / 2003 (XDDM) | x86 | `dist32/` |
| Windows XP / 2003 (XDDM + WoW64) | x64 | `dist_full/` |
| Windows Vista / 7 / 8 / 10 / 11 (WDDM) | x86 & x64 | `dist_wddm/` |

## Build

```bash
./install/build_installer.sh
```

Output is written to `release_packages/NVX-Setup-Universal-v<VERSION>.exe` (override directory with `NVX_INSTALLER_OUT=<dir>`).

## Usage on Windows

- **Interactive install / upgrade**: Run `NVX-Setup-Universal-v<VERSION>.exe` (as Administrator on NT/XP/Vista+). The installer automatically reboots when done because binding the display driver can turn the screen black.
- **Silent install / upgrade**:
  - `NVX-Setup-Universal-v<VERSION>.exe /S` (installs and automatically reboots)
  - `NVX-Setup-Universal-v<VERSION>.exe /NOREBOOT` or `/S /NOREBOOT` (skips automatic reboot; silent mode returns exit code `3010`)
  - Optional target override: `/TARGET=win9x|nt4|xddm_x86|xddm_x64|wddm_x86|wddm_x64`
- **Vista+ Test Signing**: On Windows Vista and newer (`wddm_x86` / `wddm_x64`), the installer checks whether Test Signing is active (`NtQuerySystemInformation(SystemCodeIntegrityInformation)` / `SystemStartOptions`) and prompts (or automatically runs `bcdedit /set testsigning on` in silent mode) if disabled.
- **Upgrade & Reboot Handling**:
  - Original Windows system files are preserved in `C:\nvx_backup*` across upgrades.
  - Locked driver/system files are staged as `.nvxnew` and scheduled via `MoveFileEx(..., MOVEFILE_DELAY_UNTIL_REBOOT)` (`Rename /REBOOTOK`), setting the installer reboot flag.
  - If `nvxmp` or `nvx_wddm` is active or PnP `UpdateDriverForPlugAndPlayDevicesA` requests a restart, the finish page prompts to reboot now or later.
- **Uninstall**: Registered in Add/Remove Programs (`NVX_OpenRM_XDDM`) with `uninstall.exe`.
