# AGENTS.md

## Project Overview

Open-source NVIDIA Turing, Ampere, and Ada display/3D driver port built around upstream OpenRM 535 and NVKMS:

- **Windows 2000/XP x64 (+ WoW64)** and **native XP x86**: XDDM miniport (`src_driver/`), display DDI (`src_disp/`), Mesa WGL ICD (`nvxogl64.dll` / `nvxogl32.dll`), WineD3D, and Gallium Nine D3D9 (`mesa99.dll`).
- **Windows NT 4.0 x86**: XDDM miniport + NT4 kernel/user shims (`src_nt4/`), display DDI, Mesa WGL ICD, and Gallium Nine D3D9.
- **Windows 98 SE**: Experimental single-monitor VxD/16-bit display driver (`src_win98/`) + `nvxrm.dll` + Mesa ICD / Nine / Wine9x DDraw.
- **Windows Vista+ (WDDM 1.0 x86/x64)**: Early-stage WDDM KMD/UMD (`src_wddm/`).

---

## Setup & Build Commands

- **Prerequisites**: Debian 12+ host with MinGW-w64 (`x86_64-w64-mingw32-gcc`, `i686-w64-mingw32-gcc`), `makensis` (NSIS 3), `meson` + `ninja`, and Open Watcom + JWasm for Win98 (`source src_win98/owenv.sh`).
- **Extract/verify GSP firmware**:
  ```sh
  ./tools/extract_nvidia535_firmware.sh
  ```
- **Build release ZIPs** (supports target pruning: `all`, `xp`, `xp-x64`, `xp-x86`, `9x`, `nt4`, `vista`, `installer`):
  ```sh
  JOBS=8 ./package.sh
  ```
- **Build GitHub release set** (debug-free universal `.exe` installer, per-OS/arch debug ZIPs, 3D test suites ZIP, and `SHA256SUMS.txt` in `release_packages/github/`):
  ```sh
  ./releases.sh
  ```
- **Build universal Windows installer only** (from staged `dist_*` directories):
  ```sh
  ./install/build_installer.sh
  ```
- **Component builds**:
  - XP miniports: `make -C src_driver full full32`
  - XP display DDIs: `make -C src_disp NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 all`
  - WDDM: `make -C src_wddm dist dist32`
  - Win98: `(source src_win98/owenv.sh && src_win98/build.sh)` and `./build/build_win98_nine.sh`
- **High-detail diagnostic miniport build**:
  ```sh
  NVX_TRACE_HOTPATH=1 NVX_TRACE_ALLOCATIONS=1 make -C src_driver full full32
  ```

---

## Testing Instructions

- **Host unit/header checks**:
  ```sh
  make -C src_driver check
  ```
- **3D test binaries**: Located in `test/` and built into `vm/test_outputs/` (see `test/README.md`).
- **VFIO/QEMU hardware runs** (machine-specific scripts in ignored `vm/`):
  - Always use `NVX_AUTO_RETRY=1` for hardware runs (allow >= 5 attempts for empty-log boots; retry only when the serial log is empty).
  - **Never** modify a guest disk image while a QEMU process owns it.
  - Setup rootless VFIO access with `sudo tools/setup_rootless_vfio.sh "$USER"` (see `ROOTLESS_TESTING.md`).
- **Verification**: Keep GDI/remote captures separate from physical-output evidence; confirm scanout with framebuffer readback and physical monitor output.

---

## Code Style & Constraints

- **Shared OpenRM policy**: Prefer upstream OpenRM 535 / NVKMS behavior over GPU-specific workarounds; keep optional features disabled unless required for the core path.
- **No VNC in releases**: `package.sh` and `releases.sh` enforce VNC-content checks; never bundle VNC/TightVNC in release packages.
- **Version source**: `build/nvx_version.h` is the single source of truth for `NVX_VERSION_STRING` and `NVX_VERSION_TUPLE` (used by `package.sh`, `releases.sh`, `install/build_installer.sh`, and driver logs).
- **Documentation & comments**: Preserve existing comments and docstrings unrelated to your changes.

---

## Platform Quirks & Gotchas

- **XP x64 / x86**:
  - `nvxmp.c` must use HAL `KeGetCurrentIrql` (never inline `fs:0x24`, which APIC/ACPI HALs do not maintain).
  - 32-bit D3D9 defaults globally to Gallium Nine (`HKLM\SOFTWARE\D9Switcher` / `Wow6432Node\D9Switcher` `global=nineforce`).
  - `3DMark05` requires CPU affinity pinned to 1 CPU for its CPU tests.
- **Windows NT 4.0**:
  - User-mode SSE is unsupported (`CR4.OSFXSR` is never set); NT4 Mesa builds use `-Dsse2=false` and `GALLIUM_OVERRIDE_CPU_CAPS=nosse`.
  - `nvxdisp.dll` requires `1 RCDATA` OEM metrics in `build/nvx_version.rc`.
  - `nvxmp.sys` uses `src_nt4/nvx_nt4_shim.c` for QPC calibration, `PsGetProcessExitStatus`, and process-exit user MDL cleanup.
- **Windows 98 SE**:
  - `src_win98/build.sh` deletes `dist_win98/nvxogl32.dll` unless `NVX_WIN98_MESA_ICD` is set.
  - `mesa99.dll` must resolve `AddVectoredExceptionHandler` / `RemoveVectoredExceptionHandler` dynamically (Win9x `kernel32.dll` lacks them).
