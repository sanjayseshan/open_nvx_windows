# AGENTS.md

## Project Overview

Open-source NVIDIA Turing, Ampere, and Ada display/3D driver port built around upstream OpenRM 535 and NVKMS:

- **Windows 2000/XP x64 (+ WoW64)** and **native XP x86**: XDDM miniport (`src_driver/`), display DDI (`src_disp/`), Mesa WGL ICD (`nvxogl64.dll` / `nvxogl32.dll`), WineD3D, and Gallium Nine D3D9 (`mesa99.dll`). An opt-in Microsoft-runtime D3D9 D3DHAL prototype is staged separately under `build/xp_d3d9_experimental/`; it is excluded from standard release builds.
- **Windows NT 4.0 x86**: XDDM miniport + NT4 kernel/user shims (`src_nt4/`), display DDI, Mesa WGL ICD, and Gallium Nine D3D9.
- **Windows NT 3.1 x86**: ages2001 WINVBE native NT3X VBE miniport + CSRSS display driver (`src_nt31/`); also an experimental XDDM-derived NVX miniport using NT4/NT3.1 shims and the WINVBE DDI. Both are VBE/framebuffer paths without acceleration; the NVX miniport still needs NT 3.1 runtime validation.
- **Windows 98 SE**: Experimental single-monitor VxD/16-bit display driver (`src_win98/`) + `nvxrm.dll` + Mesa ICD / Nine / Wine9x DDraw. A separate opt-in DDI 8 HAL helper lets Microsoft's DirectX 9 runtime reach Mesa Nine; it is not included in the default Win98 package.
- **Windows Vista+ (WDDM 1.0 x86/x64)**: Early-stage WDDM KMD/UMD (`src_wddm/`).

---

## Setup & Build Commands

- **Prerequisites**: Debian 12+ host with MinGW-w64 (`x86_64-w64-mingw32-gcc`, `i686-w64-mingw32-gcc`), `makensis` (NSIS 3), `meson` + `ninja`, and Open Watcom + JWasm for Win98 (`source src_win98/owenv.sh`).
- **Extract/verify GSP firmware**:
  ```sh
  ./tools/extract_nvidia_firmware.sh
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
  - Experimental NT 3.1 NVX shim miniport package: `make -C src_nt31 clean all dist-nvx`
  - XP display DDIs: `make -C src_disp NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 all`
  - Mesa WGL ICD (forked Mesa in `submodules/mesa`, https://github.com/sanjayseshan/mesa branch `nvx/25.2-620abi` (Mesa 25.2.8); NVX changes are commits there, builds never write to the submodule): `build/build_mesa.sh --arch x64|x86 --os xp|win98|nt4 [--zink 1]` (build dirs `build/cache/mesa-<os>-<arch>[-zink]`; `build_mesa_xp64.sh`/`build_mesa_xp32.sh` are env-compatible wrappers)
  - NVK Vulkan ICD for Zink (`nvx_nvk.dll`): `build/build_nvk_win.sh x64|x86|x86-9x` (from the same fork)
  - Experimental Windows 2000/XP Microsoft-runtime D3D9 XDDM bundle (kept out of normal packaging): `src_disp/xddm_d3d9/stage_xp_d3d9_experimental.sh`. Set `NVX_BUILD_WIN2000_NINE=1` to build an isolated Windows 2000 API-floor `mesa99.dll` into the bundle.
  - WineD3D runtimes (from `submodules/wine`, fork `sanjayseshan/wine` branch `nvx/1.7.55`; NVX changes are commits there, never patches applied at build time): `build/build_wine.sh --os xp|nt4|win98 --arch x86|x64` (XP x64 uses Wine's configure build; XP x86, NT4 and Win98 use the fork's `nvx/wine9x` build, compiled with `-DWINE9X`). Work trees go to `build/cache/wine-<os>-<arch>`.
  - WDDM: `make -C src_wddm dist dist32` (first run also builds the x64 Gallium Nine libraries for `nvx_umd64.dll` into the gitignored `build/cache/` via `build/build_wddm_nine64.sh`; nothing persistent lives in `/tmp`)
  - WDDM UMD caps check (Wine, no VM): `make -C src_wddm check-umd`
  - Win98 standard package and Gallium Nine bundle: `(source src_win98/owenv.sh && src_win98/build.sh)` and `./build/build_win98_nine.sh`
  - Optional Win98 Microsoft-runtime D3D9 HAL package: first run `./build/build_win98_nine.sh`, then `(source src_win98/owenv.sh && WIN98_D3D9_HAL=1 src_win98/build.sh)`. This remains separate from the default Win98 package configuration.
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
- WDDM Win7 x64 Aero path (2026-12-20, h160-h181, RTX 3070): (1) dwmcore disables composition (event 9024) when dwm.exe's working set exceeds 30% of RAM; softpipe Nine cost ~590 MB, nvc0 keeps dwm.exe at ~80 MB. The UMD renders with Gallium Nine + Mesa nouveau (nvc0) through a D3DKMTEscape transport (`NVX_ESC_XDDM`, XP escape codes 0x8001..0x8014 forwarded to the miniport IOCTLs); `swapchain9.c` is patched to `WINSYS_HANDLE_TYPE_SHARED` (XP nouveau shims reject FD handles; `build/build_wddm_nine64.sh`). (2) The VRAM segment is allocated under the OpenRM client (`nvx_openrm_alloc_segment`, IOCTL 0x230) and mapped into the GSP VA space so the copy engine can write it. (3) GPU present (`NVX_ESC_PRESENT_GPU` -> IOCTL 0x231, `nvx_nine_present_gpu`): DWM's Present has no destination, the KMD uses head 0's primary. A full-frame linear staging buffer (20 MB) cannot be allocated contiguously in a 2 GB guest, so the UMD presents in 256-row bands and the miniport waits for each copy. (4) `g_PrimInfo[]` dangles after dxgkrnl frees the allocation: primary pitch/size are cached by value (`g_PrimPitch/W/H`); the dangling read made every GPU present fail (black screen, h179). (5) Lag: `NvxUmdFlush` wrote back every dirty Nine surface to the kernel allocation on the CPU (~245 ms per flush); now only SharedResource surfaces are written back (flush ~20 us). Hardware cursor: `PointerCaps=7`, DxgkDdiSetPointerShape/Position forward to the cursor IOCTLs 0x00230880/0x00230884. Not confirmed on the physical monitor: Aero on screen and smoothness. Still on the CPU: shared-surface sync, sysmem->GPU Blts (~1-4 ms), KMD blit fallback.
- WDDM Win7 x64 dxdiag/WoW64 (2026-12-21, h193-h198, RTX 3070): (1) dxdiag.exe is 32-bit even from System32, so its Direct3D check runs through `nvx_umd32.dll`. The old 81 KB stub UMD crashed 32-bit `ddraw.dll` (0xc0000005 at +0xc098, event 1000). `nvx_umd32.dll` is now the same Nine + nvc0 UMD as the x64 one, built with `NVX_NINE_ARCH=x86 build/build_wddm_nine64.sh` (x86 Mesa libs in `build/cache/mesa32-nine-build`) and `make -C src_wddm build/nvx_umd32.dll`. On x86 the stdcall logging stubs must take exactly (HANDLE, ARGS*): a 4-argument stub corrupts the stack. (2) The crash site is right after ddraw's `GetCaps` for `D3DDDICAPS_GETD3D3CAPS` (type 8, 0xc0 bytes); the UMD returned an all-zero block. Types 8-12 now return a block whose first DWORD is the data size. After that dxdiag /dontskip /t finished with "Display Tab 1: No problems found", D3D/DDraw Status Enabled, DDI 9Ex, and no dxdiag crash event (h198). The interactive "Test Direct3D" button is not yet confirmed. (3) Evidence lessons: dxdiag skips the Direct3D stage after a crash ("Previously: Crashed in Direct3D (stage 3)"), so use /dontskip; 32-bit WER LocalDumps needs the Wow6432Node key (`reg add ... /reg:32`); a USB camera at /dev/video0 shows the physical monitor; a guest-initiated shutdown can leave the GPU wedged for several boot attempts (cleared by itself on h198, reset needs root).
- WDDM Win7 x64 dual-head Aero (2026-12-21, h205-h213, RTX 3070): with two attached displays DWM said "WDDM is not in use" (event 9007) and the desktop stayed Basic; detaching `\\.\DISPLAY2` at runtime (`ChangeDisplaySettingsEx`) brought composition back at once and re-attaching dropped it again, so the second source was the trigger, not the second child itself. Cause was in the UMD: `GetDC(NULL)` is the virtual-screen DC, and with two displays `D3DKMTOpenAdapterFromHdc` on it gave a handle whose `D3DKMTEscape` calls never reached the KMD, so `NvxWinsysInit` failed at stage 2 (QUERY_CAPS) and d3d9 `CreateDeviceEx` returned `D3DERR_NOTAVAILABLE` (0x8876086a) before any DDI call (UMD log `C:\nvx_umd.log`: `NvxWinsysInit failed stage=2`). Both `nvx_open_primary_dc` (bridge) and `NvxOpenPrimaryDisplayDc` (UMD logger) now open the adapter from a DC of the primary display device. Result: `CreateDeviceEx` OK on both d3d9 adapters and `DwmIsCompositionEnabled`=1 with 2 monitors (h213, in-guest probe; physical-monitor appearance not yet confirmed). Lessons: the serial `NVX-UM:` log lines also go through that escape and vanish when it fails, so use `C:\nvx_umd.log` in the guest; a failing UMD can be invisible on serial. Real vblank is delivered per head (head 0 at 120 Hz, head 1 at 60 Hz in h209) and is not the cause.
- WDDM x86 (2026-12-21): `make -C src_wddm hosted32` now links the OpenRM-hosted KMD for x86 (`build/cache/openrm-wddm-hosted32/nvxmp-openrm32.sys`); `make -C src_wddm dist32-hosted` packages it with `nvx_umd32.dll` into `dist_wddm32/`. Fixed for x86: no `InterlockedExchange64` in ntoskrnl (cmpxchg loop), `__imp__NvxVpQueueWorkItem@8` symbol decoration, DXGKARG_ESCAPE / DXGKARG_SETPOINTERSHAPE / DXGKRNL_INTERFACE callback / DRIVER_OBJECT.DriverStart offsets. BUILD-ONLY: no x86 Vista/7 guest exists, so it has never been run; other struct reads written against x64 layouts may remain. The user confirmed dual-head Aero on Win7 x64 ("looks good", h217, RTX 3070); timing probe: cFrame tracks cRefresh, 0 dropped/missed during window moves.
