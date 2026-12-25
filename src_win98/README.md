# NVX experimental display driver for Windows 98 SE — 535.113.01.515

## OpenRM port status

The default Win98 VxD build now links the pinned upstream OpenRM 535 x86
manifest and uses the existing NT-to-9x compatibility shims to provide VMM/VxD
services. At `Init_Complete`, it loads the packaged GA10x firmware and attempts
to attach the shared OpenRM lifecycle. XP remains the behavior and lifecycle
reference. `WIN98_OPENRM=0` retains the legacy custom-GSP build for comparison;
it is not the default target.

The OpenRM VxD has built and booted. The current guest's `BOOTLOG.TXT` confirms
that `nvx.vxd` loaded and completed `SYSCRITINIT`, `DEVICEINIT`, and
`INITCOMPLETE`, but those records do not prove firmware loading or successful
OpenRM attach. The latest graphics run reported Mesa `softpipe` and no GPU
batches. Source analysis found that Mesa's winsys chose the legacy client when
OpenRM also advertised allocation/upload capabilities; that selection is
fixed in the current source and awaits a guest retest. OpenRM GPU submission,
accelerated rendering, and NVKMS display ownership remain unconfirmed. Keep
the Win98 3D path experimental until the guest shows a hardware renderer and
completed GPU submissions with visible output.

This is an experimental pre-release. The 3D pipeline is work in progress and slow; 3DMark03 is not reliable.

## Current target and status

Icon rendering was visually confirmed correct on 2026-11-26 after restoring
standard GDI monochrome expansion, removing the icon color replay workaround,
and rebuilding Explorer's `ShellIconCache`. True-color GDI capabilities now
report unlimited colors and pens, matching the DIB Engine path. The deployment
script removes the disposable shell icon cache so Windows rebuilds it with the
new driver. The confirming run is `../vm/test_logs/win98-20261126-121305.log`:
2560×1440×32, `[2D_RESULT] PASS`, and one-shot 2D test PASS. This verifies
icons and the 2D test; it does not establish new Direct3D results.

The reproducible build target is **one primary monitor**. Run
`./tools/extract_nvidia535_firmware.sh` and `./src_win98/build.sh` from the
repository root; it builds `nvx.drv` and `nvx.vxd`, generates a primary-only
`nvx.inf`, and stages `GSPGA10X.BIN` and `GSPTU10X.BIN` in `dist_win98/`.
The default VxD uses OpenRM 535; the Turing payload remains packaged for
future support. Set `WIN98_OPENRM=0` only to build the legacy comparison path.
Set `WIN98_SINGLE_MONITOR=0` only to build the older secondary display path.

The OpenRM package has booted on the RTX 3070 under Win98 SE. The DIB access
callbacks use Open Watcom `__loadds` to load the driver's data segment. The
latest run passed GDI and bounded Nine API smoke checks, but its OpenGL
renderer was `softpipe`; those results do not establish OpenRM acceleration.
Prior custom-GSP OpenGL/Nine results are historical and are not evidence for
the OpenRM build.

Primary QHD now uses a native modeset instead of changing only the VBE pitch. On first load, WINVBE asks the VxD for the GSP-decoded primary EDID timing, advertises 2560×1440 only when that timing is present, and submits the selected mode through the shared miniport/EVO scanout path. The 2026-11-25 RTX 3070 boot log confirms `WINVBE loaded: 2560x1440x32`, native scanout activation, both active heads, and a matching 10,240-byte GDI pitch. GDI/OpenGL/legacy DDraw/Nine test stages pass at this mode. The physical monitor image still needs visual confirmation; the earlier pitch-only synthetic mode caused stripes and is no longer used.

The VxD DIOC handler forwards the shared `IOCTL_NVX_*` ABI through
`NvxShimDispatchMiniportIoctl()` to the same `HwStartIO` handler used by XP.
The Win98 layer does not build GPU packets. OpenRM-backed request handling and
firmware attach still need guest-side validation. A private development VxD ID
(`0x7d00`) connects the 16-bit driver to the PM service; replace it with an
assigned, collision-free ID before distributing a package.

`DibEngine=0` is required for the accelerated GDI path: with DIBENG enabled, Windows draws directly into its DIB shadow and bypasses this driver's `BitBlt`. The driver keeps its shadow coherent, then submits eligible 32bpp screen solid fills to the GPU. Other drawing operations use CPU fallback. The x86 Mesa/Nouveau ICD and Gallium Nine D3D9 path connect through Win98 DIOC winsys shims to the VxD's shared miniport ABI. These paths have passed bounded OpenGL and Nine smoke tests, but the current 3DMark03 scene is corrupted/black and the GART backing allocator reports failures under load; general application support is not established.

The QEMU input setup reads the host Logitech evdev mouse and forwards its events through the emulated PS/2 mouse. `vm/update_win98_driver.sh` removes every `mouse*=` key and mouse/HID `device=` or `minivdd=` directive from `SYSTEM.INI`, then writes exactly `[boot] mouse.drv=mouse.drv` and `[386Enh] mouse=*vmouse`. PS/2 PnP registry records remain in `nvx_reg.reg`; they are not additional SYSTEM.INI mouse entries. QMP reports the active QEMU PS/2 mouse, but actual cursor movement still needs visual confirmation.

## Current architecture

```text
Win98 GDI solid fill -> nvx.drv BitBlt -> VxD PM service
  -> NVX.VXD DIOC -> shared HwStartIO -> legacy custom GSP client -> copy engine
  -> scanout VRAM + synchronized driver shadow

Win98 OpenGL -> Win98 ICD loader -> Mesa Nouveau -> DIOC winsys -> NVX.VXD
  -> legacy custom GSP client -> NVC0; cube/gears rendered in prior runs

Win98 D3D9 -> Wine9x D9Switcher -> Mesa Gallium Nine -> DIOC winsys
  -> NVX.VXD -> legacy custom GSP client -> NVC0; bounded triangle passed, 3DMark03 is corrupted

Other GDI operations -> CPU fallback
```

The VxD build reuses the XP miniport ABI and selected OpenRM policy/container code, but its active GPU client and bootstrap remain handwritten legacy GSP code. The GDI fill and bounded OpenGL/Nine paths have reached hardware through that legacy path. The separate VMM user-mapping and general client-memory interfaces remain unvalidated and must stay fail-closed. The current 3DMark03 log shows successful `Direct3DCreate9` and NVC0 draw submissions, followed later by page-backed GART allocation failures with about 164 MiB and 1,898 buffers live. That is evidence of resource pressure, not proof that it explains the first flashing/black frame. Win98 pool metadata previously required contiguous physical pages; this shim now requests fixed, nonpageable but physically scatterable pages, matching the virtual-contiguous/nonpaged semantics needed by callers and reducing low-memory fragmentation. New `backing_stage` diagnostics distinguish metadata, VMM page allocation, and PTE-validation failures on the next run.

## Win98 2D and 3D acceleration roadmap

The target is to run the XP driver's pinned OpenRM 535/NVKMS lifecycle on Win98 through the existing NT-to-9x shim layer, then remove the custom GSP bootstrap and handwritten GPU policy from the Win98 runtime path. The XP XDDM miniport is not a binary shim target for Win98: XP's VideoPort/ExtEscape and Win98's VxD DIOC, 16-bit display-driver, and DirectDraw interfaces differ. Reuse upstream OpenRM policy/lifecycle and the shared NVX request ABI where the operating-system boundary permits it; extend existing Win98 shims for any missing allocation, synchronization, interrupt/deferred-work, PCI/MMIO/DMA, or NVKMS services. Mesa9x remains the reference for the Win9x WGL/ICD loader and presentation conventions.

```text
Win98 GDI solid fill -> nvx.drv BitBlt -> VxD PM service
  -> NVX.VXD -> shared miniport
  -> VMM-backed OpenRM OS adapter -> upstream OpenRM/NVKMS 535 -> NVC0

Other GDI operations -> CPU fallback
Win98 OpenGL/Nouveau -> NV170 render; cube/gears tests pass
Win98 Direct3D Nine -> D3D9 triangle/Present test passes 60 frames
```

### 2D: accelerate common GDI operations first

1. Replace development PM service ID `0x7d00` with an assigned collision-free ID before packaging for distribution.
2. Visually confirm the color-fill probe on the physical monitor. Add a pixel/readback check so correctness does not rely only on serial submission records.
3. Extend only measured, well-bounded 2D cases, starting with SRCCOPY when source and destination layout can be represented safely. Keep CPU fallback for unsupported ROPs, formats, overlap, and DIBENG paths.
4. Reduce synchronous overhead by batching rectangles through a VxD-owned validated queue; preserve fence/synchronization before CPU reads, mode changes, or presentation. Measure before expanding acceleration.
5. Reconcile `ddhal.c` capability advertisement with callbacks; do not claim DirectDraw hardware 3D merely because surfaces are marked `DDSCAPS_3DDEVICE`.
6. Complete general application 3D support: validate BO lifetime/mapping, D3D resource allocation under churn, and frame presentation; keep kernel user mappings fail-closed until per-process mapping or a validated shared-ring protocol exists.

### 3D: Microsoft Direct3D runtime through a Win9x HAL

VMHAL9x remains the strongest external reference for the Win98 Microsoft-runtime path. It registers Direct3D HAL callbacks and implements DDI 8, forward compatible with the DirectX 9 runtime, translating DP2 commands into an OpenGL-style API. The in-tree `nvxdd9.dll` is now a broader, independent DDI 8 HAL prototype: it reports D3DCAPS8/9, registers context, target, validation, and DrawPrimitives2 callbacks, and maps bounded DP2 transforms, render/texture state, material/light, texture upload, clear, and primitive commands to Mesa Nine.

VMHAL9x is not a drop-in backend for NVX. It uses VMDisp9x/FBHDA surface, mode, and synchronization services, and its OSMesa-style renderer API differs from Gallium Nine's D3D9 COM API. WINVBE's `WVBDD` block and VMHAL9x's `VMDAHAL_t` are also separate ABIs. The NVX helper uses the WINVBE boundary and calls Nine directly. It advertises bounded fixed-function hardware transform and lighting with eight point, spot, or directional lights; system-memory targets and textures; one texture stage; and a limited set of formats and DP2 operations. Its caps and callback ABI compile, but the Microsoft runtime path, GPU submission, readback, presentation, and resource churn have not been validated in a Win98 guest. Keep this separate from the Wine9x D3D9/Nine application path.

The standard NVX installer sets `HKLM\Software\D9Switcher\global` to
`nineforce`, which routes D3D9 applications around Microsoft's runtime. To
exercise this HAL, set a per-executable string override to `system`, for
example `HKLM\Software\D9Switcher\halprobe.exe = system`. The `system`
route loads the original `msd3d9.dll` preserved by the installer. Check that
backup exists before launching the application; the existing `nine_d3d9.exe`
test intentionally selects Nine and does not validate this HAL.

For a guest diagnostic build, set `NVX_WIN98_D3D9_TRACE=1` when building the
experimental D3D HAL helper. It emits bounded `OutputDebugStringA` markers for
`DriverInit`, `GetDriverInfo`, `ContextCreate`, and `DrawPrimitives2`; the
normal helper has no trace calls. Capture those markers with a Win9x debugger
or an attached debug-output monitor to distinguish runtime discovery from
actual draw dispatch.

For the Win98 VM prototype, build the opt-in DDI and update the guest image
with the matching helper and Mesa runtime before scheduling the one-shot HAL
probe:

```sh
./build/build_win98_nine.sh
source src_win98/owenv.sh && WIN98_D3D9_HAL=1 src_win98/build.sh
./build/build_win98_graphics_tests.sh
NVX_WIN98_DIB_ENGINE=1 ./vm/update_win98_driver.sh
NVX_WIN98_MS_D3D9_ONCE=1 ./vm/install_win98_graphics_tests.sh
```

The disk updater detects `dist_win98/nvxdd9.dll`, checks that the INF enables
the D3D9 HAL, and copies the helper into `WINDOWS/SYSTEM`. The test installer
then verifies the preserved Microsoft `msd3d9.dll` is present and compares
the guest's `nvxdd9.dll` and `nvx.drv` with the current build. This remains an
opt-in VM path outside the standard release installer. The D3DHAL discovery
path also requires `[WINVBE] DibEngine=1`; `dd_possible()` deliberately keeps
DirectDraw disabled when DIBENG is off. The normal GDI test image uses
`DibEngine=0`, so the explicit updater setting enables it for the prototype
run. The one-shot installer checks this prerequisite and prints the updater
command if it is missing. The HAL probe calls `DirectDrawCreate` and reports
hardware and HEL caps before creating the Microsoft D3D9 object, so the
serial log distinguishes DirectDraw HAL discovery from later D3D9 mode and
device queries.

The x86 Gallium Nine bundle remains useful for the separate WineD3D/D9Switcher path, but it does not itself provide the Microsoft D3DHAL callbacks. A VMHAL9x integration should not route HAL callbacks into Nine by pretending Nine is an OSMesa library; those are different APIs and state models.

1. Run the staged helper with Microsoft's runtime in a Win98 guest; capture DDI discovery, callbacks, and HRESULTs.
2. Verify clear and lit/unlit triangle output with framebuffer readback and physical scanout evidence.
3. Validate indexed/depth-tested geometry, texture updates, multiple contexts, and surface teardown under resource churn.
4. Confirm the reported GPU renderer and correlate draw submission, fence completion, readback, and present. Narrow caps if any advertised operation fails.
5. Keep the worker-free Win98 helper and the application's separate Wine/Nine path distinct; do not treat one as proof of the other.

For NT 4 / XP XDDM, retain a separate prototype: their Microsoft runtime reaches a kernel D3DHAL path. Continue the kernel-to-user worker transport there rather than sharing VMHAL9x or WINVBE code. WDDM remains its own UMD/KMD path.

### What SoftGPU contributes

[SoftGPU](https://github.com/JHRobotics/softgpu) is a useful Windows 9x integration and testbed reference. Its project describes a bundle of separate components (VMDisp9x, Mesa9x, WineD3D, OpenGlide, VMHAL9x, and an optional QEMU 3D passthrough component), with render paths including software Mesa, VMware SVGA3D, and QEMU 3D passthrough. That is evidence that a 9x user-mode graphics stack can be assembled from OS-specific frontends and a backend; it is not a drop-in NVIDIA/Ampere driver or an XP XDDM shim. For this project, the strongest reuse is the existing Mesa9x frontend/winsys work and its Win9x compatibility patterns; NVX.VXD is intended to provide the VMM OS adapter for upstream OpenRM/NVKMS.

### QHD mode status

The single-monitor package exposes the GSP-confirmed primary monitor timing through WINVBE and commits it with the native EVO path. The boot log proves the mode and pitch agree; inspect the actual monitor before considering QHD visually validated. A full Win98 GDI dual-view setup remains separate work: the current package is built with `WIN98_SINGLE_MONITOR=1`, even though the native scanout transaction can verify two active physical heads.

---

## Driver Components

| File | Description |
|---|---|
| `dist_win98/nvx.drv` | Primary 16-bit GDI display driver (Head 0; GSP-confirmed QHD mode supported) |
| `dist_win98/nvx.vxd` | 32-bit Ring 0 Virtual Device Driver with VideoPort shim and GSP miniport |
| `dist_win98/nvx.inf` | Windows 98 Plug-and-Play setup information file |
| `dist_win98/GSPGA10X.BIN` | GSP firmware payload installed into `C:\WINDOWS\SYSTEM` |
| `dist_win98/GSPTU10X.BIN` | Matching 535 Turing GSP payload; not used by the current Win98 bootstrap |
| `src_win98/nvx_reg.reg` | Recommended registry configuration for modes, refresh rates, and settings |
| `src_win98/qipnp.reg` | Quick-install PCI PNP registry configuration helper |

---

## Build Instructions

### Prerequisites
On a Debian or Ubuntu x86-64 build host, install:
  ```sh
  sudo apt-get install build-essential gcc-mingw-w64-i686 binutils-mingw-w64 nasm python3
  ```
Install Open Watcom 2.0 and make sure `src_win98/owenv.sh` resolves it. NASM is used for the VxD assembly; JWasm is not required. Initialize the Mesa and Open GPU Kernel Modules submodules before building.

### Build the primary-monitor package

From the repository root:

```sh
./tools/extract_nvidia535_firmware.sh
./src_win98/build.sh
```

The default `WIN98_SINGLE_MONITOR=1` build outputs `nvx.drv`, `nvx.vxd`, `nvx.inf`, and `GSPGA10X.BIN` in `dist_win98/`. To also build the older secondary `.DRV` path, set `WIN98_SINGLE_MONITOR=0`; that does not imply the dual-monitor path has been runtime validated.

The build also stages `install.bat`. It is DOS-compatible and only copies the
package into `C:\DRIVERS\NVX`; it deliberately does not edit `SYSTEM.INI` or
the registry. This keeps recovery simple and leaves PnP binding to the Win98
INF installer.

---

## Installation Guide

### Primary monitor installation
#### Stage package from real-mode DOS

1. Extract the `dist_win98` package to a DOS-accessible directory, such as `C:\NVXPKG`.
2. Boot with **Command prompt only**, change to that directory, and run `INSTALL.BAT`.
3. The script copies the package into `C:\DRIVERS\NVX`. It does not replace active system files or alter registry state.
4. Start the GUI with `WIN`.

#### Bind the display driver in Windows

1. Open **My Computer** -> **Properties** -> **Device Manager**.
2. Expand **Display adapters**, open the NVIDIA/standard VGA adapter, and select **Update Driver**.
3. Choose **Specify the location** / **Have Disk**, then select `C:\DRIVERS\NVX\NVX.INF`.
4. Select the matching NVIDIA device and complete setup.
5. Reboot when prompted.

The INF copies the GSP firmware into `C:\WINDOWS\SYSTEM`. Win98 has booted at 2560×1440×32 with native GSP/EVO scanout and matching 10,240-byte pitch. OpenGL cube/gears and a bounded Nine triangle smoke test have passed in earlier runs. The current 3DMark03 test is not passing: Nine initializes and submits draws, but the scene is corrupted/black and GART page-backed allocation failures occur under load. Treat OpenGL/Nine as experimental; general applications and performance are unproven. The VxD user-buffer mapping path remains fail-closed.

---

## Credits & Acknowledgments

- **NVIDIA Corporation** for GPU hardware, GSP-RM firmware, SEC2 bootloader, and published open-source kernel modules.
- **The Linux Nouveau Project** for invaluable documentation on NVIDIA Falcon microcode loading, RPC queue mechanics, and display engine registers.
- **Michal Necasek & Jmh (WINVBE Project)** for the 16-bit modular DIB Engine display driver base.
- **nullmoth ([nvidia-macos-driver](https://github.com/nullmoth/nvidia-macos-driver))** for community reverse-engineering references.
- **Sanjay Seshan** for physical GPU and multi-monitor testing, reverse engineering, hardware validation, and project leadership.
- **GPT & Gemini** models for architectural collaboration, code generation, and iterative debugging assistance.
