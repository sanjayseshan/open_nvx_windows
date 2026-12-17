# AGENTS.md

## Project Overview

Open-source NVIDIA Turing, Ampere, and Ada display/3D driver port built around upstream OpenRM 535 and NVKMS:

- **Windows 2000/XP x64 (+ WoW64)** and **native XP x86**: XDDM miniport (`src_driver/`), display DDI (`src_disp/`), Mesa WGL ICD (`nvxogl64.dll` / `nvxogl32.dll`), WineD3D, and Gallium Nine D3D9 (`mesa99.dll`).
- **Windows NT 4.0 x86**: XDDM miniport + NT4 kernel/user shims (`src_nt4/`), display DDI, Mesa WGL ICD, and Gallium Nine D3D9.
- **Windows NT 3.1 x86**: ages2001 WINVBE native NT3X VBE miniport + CSRSS display driver (`src_nt31/`); framebuffer/VBE only, no OpenRM acceleration.
- **Windows 98 SE**: Experimental single-monitor VxD/16-bit display driver (`src_win98/`) + `nvxrm.dll` + Mesa ICD / Nine / Wine9x DDraw.
- **Windows Vista+ (WDDM 1.0 x86/x64)**: Early-stage WDDM KMD/UMD (`src_wddm/`).

---

## Setup & Build Commands

- **Prerequisites**: Debian 12+ host with MinGW-w64 (`x86_64-w64-mingw32-gcc`, `i686-w64-mingw32-gcc`), `makensis` (NSIS 3), `meson` + `ninja`, and Open Watcom + JWasm for Win98 (`source src_win98/owenv.sh`).
- **Extract/verify GSP firmware**:
  ```sh
  ./tools/extract_nvidia535_firmware.sh
  ```
- **Build release ZIPs** (supports target pruning: `all`, `xp`, `xp-x64`, `xp-x86`, `9x`, `nt4`, `nt31`, `vista`, `installer`):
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
  - NT 3.1 VBE miniport/display pair: `make -C src_nt31 clean all dist`
  - XP display DDIs: `make -C src_disp NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 all`
  - WDDM: `make -C src_wddm dist dist32` (first run also builds the x64 Gallium Nine libraries for `nvx_umd64.dll` into the gitignored `build/cache/` via `build/build_wddm_nine64.sh`; nothing persistent lives in `/tmp`)
  - WDDM UMD caps check (Wine, no VM): `make -C src_wddm check-umd`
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
  - DualView: XP VideoPort only attaches a secondary created by `VideoPortCreateSecondaryDisplay` in `HwVidFindAdapter`; creating it later (HwInitialize) succeeds but the second monitor stays dark (regression .507-.513, fixed in .514, untested at time of writing).
- **Windows NT 4.0**:
  - User-mode SSE is unsupported (`CR4.OSFXSR` is never set); NT4 Mesa builds use `-Dsse2=false` and `GALLIUM_OVERRIDE_CPU_CAPS=nosse`.
  - `nvxdisp.dll` requires `1 RCDATA` OEM metrics in `build/nvx_version.rc`.
  - `nvxmp.sys` uses `src_nt4/nvx_nt4_shim.c` for QPC calibration, `PsGetProcessExitStatus`, and process-exit user MDL cleanup.
- **Windows 98 SE**:
  - `src_win98/build.sh` deletes `dist_win98/nvxogl32.dll` unless `NVX_WIN98_MESA_ICD` is set.
  - `mesa99.dll` must resolve `AddVectoredExceptionHandler` / `RemoveVectoredExceptionHandler` dynamically (Win9x `kernel32.dll` lacks them).
- WDDM dual-head on Win7 x64 (2026-12-16, RTX 3070, `vm/test_logs/win7-h39..h55-20261216*.log`): with the GPU as boot VGA (no `NVX_WIN7_VGA`; the emulated VGA stops the DP link from being lit, so NVKMS sees no connected dpy and `SET_CURRENT_MODE` returns 0x15) the user saw the Win7 desktop on the physical monitor (CPU-blit present path through `SCANOUT_UPLOAD`, no GPU 3D, no Aero). 2560x1440 needs `RecommendMonitorModes` (now implemented, 4 modes) plus the preferred-first mode table and EDID DTD; with it h42 committed 2560x1440. Second head: the shim's `VideoPortCreateSecondaryDisplay` now allocates a secondary extension, `HwInitialize` runs on it after the primary, `IndicateChildStatus(1)` reports the second child, and `nvx_wddm_vidpn.c` handles N heads (`g_NvxHeadCount`, per-head sets/paths, `g_NvxCommitW/H`); `StartDevice` reports 2 sources/children, and `Present`/upload route per head by primary offset (`g_PrimOff/g_PrimInfo[2]`). h51/h55: both heads commit 2560x1440 and the second monitor shows a correct desktop. Findings: (1) dxgkrnl relocates allocations and issues paging TRANSFER/FILL/DISCARD ops; ignoring them lost shadow contents (mostly-black desktop), so `NvxDoPaging` now does them on the CPU. (2) Presents that arrive before the deferred modeset are dropped by `NvxVpEnsureMode`; later presents only upload dirty rects, so head 0 stayed black. A full refresh job after the modesets and a retry flag after a failed upload were added (build h56, untested at time of writing). (3) A 0xD1 in `osDisableInterrupts` came from the ISR running while `OBJGPU` was still being constructed; `nvx_openrm_isr` now returns when `NV_GET_NV_PRIV_PGPU` is NULL (shared with XP; XP not retested). (4) The 37 MB contiguous GSP reservation (`OPENRM-DMA early GSP image reservation failed`) fails in roughly half of Win7 boots (2 GB guest, 64 MB KMD segment allocated first); retry the boot. Unfixed: move the reservation ahead of dxgkrnl's allocations. (5) Win7 needs `nointegritychecks` in the BCD "Windows 7" loader to avoid code 52; set offline (`16000048`, `hex(3):01`); the one-time DSE menu choice is lost after a chkdsk reboot. (6) Mouse: the Win7 runner now adds `usb-ehci` + `usb-mouse`; the KMD advertises a software cursor (`PointerCaps=0`) because the hardware pointer DDIs are stubs. Not yet confirmed by the user. (7) Concurrent `make hosted64` runs corrupt `x64-N.o` (multiple-definition link errors): never overlap builds. Win7 TDR was disabled in the guest (`TdrLevel=0`, `TdrDelay=60`).
- WDDM Win7 x64 follow-up (2026-12-16, h61/h62, RTX 3070): (1) Empty-serial "boots" in h57-h60 were partly QEMU launch failures: an auto-placed `usb-ehci` took PCI slot 2.1 (GPU is 02.0 multifunction); the runner now pins it with `bus=pcie.0,addr=0x06`. (2) The autoretry runner's 900 s empty-serial kill interrupts a long chkdsk and re-dirties NTFS; let chkdsk finish with a direct run of `run_vfio_vm_win7.sh` (serial goes to `vm_serial.log`), then use autoretry. (3) h62 (build with refresh-after-modeset): GSP reservation succeeded, both heads committed 2560x1440, head 0 shows the full desktop (user-confirmed); head 1 shows the desktop but is frozen: the h62 log counted ~2000 head-0 presents vs 4 head-1 (miss=0, prim0=0xe10000, prim1=0). Cause unknown; h63 logs the first 12 head-1 presents. (4) GSP flake: `nvx_openrm_prereserve_gsp_image()` (called from KMD `DriverEntry`) now takes the 37 MB <4 GB block before dxgkrnl/segment allocations; reserve_gsp_image consumes it (h63, untested). (5) Aero UMD `src_wddm/umd/nvx_d3d9_umd.c`: real GetCaps (D3DCAPS9 SM3.0, FORMATOP table, MSAA levels) built, untested in guest; no resources/draw/present/escape transport yet.
