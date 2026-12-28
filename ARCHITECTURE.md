# Architecture

The diagrams and tables below describe the architecture across all driver targets, including the legacy framebuffer-only NT 3.1 path:

- **XDDM** (`Windows 2000/XP/2003 x64` with WoW64, and native `x86`)
- **Windows 98 SE** (`9x`, experimental single-monitor OpenRM VxD)
- **Windows NT 3.1** (`nt31`, ages2001 WINVBE framebuffer driver, with a separate experimental NVX miniport using NT4/NT31 shims)
- **Windows NT 4.0** (`nt4`, early-stage XDDM compatibility shim)
- **WDDM 1.0** (`Windows Vista / 7 x64` with WoW64, and native `x86`, early-stage)

OpenRM-backed targets share the OpenRM/NVKMS 620.85.02 core (the `nvx/620` fork, see [docs/OPENRM_620_PORT.md](docs/OPENRM_620_PORT.md)) and its GSP firmware (`gsp_ga10x.bin`, `gsp_tu10x.bin`). Only an RTX 3070 has been tested on 620; other supported families are unverified. NT 3.1 is the exception: its native and experimental NVX paths use VBE framebuffer scanout without OpenRM.

## Target Summary

| Target | Driver Model | Kernel Binary | Display / UMD Binary | 3D User-Mode Stack | Status (RTX 3070) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Windows 2000/XP/2003 x64** (+ WoW64) | XDDM | `nvxmp.sys` (64-bit) | `nvxdisp.dll`, `nvxdisp32.dll` (WoW64) | Mesa ICD (Zink + NVK), WineD3D | XP x64 runs 3DMark05; 2000 and 2003 untested on 620 |
| **Windows 2000/XP/2003 x86** (native) | XDDM | `nvxmp.sys` | `nvxdisp.dll` | Mesa ICD (Zink + NVK), WineD3D (`wine9x` flavor) | XP x86 runs 3DMark05, slower than XP x64 |
| **Windows 98 SE** | 9x (VxD + DIB) | `nvx.vxd` (OpenRM 620) | `nvx.drv` (16-bit DIB) | Mesa ICD (Zink + NVK), WineD3D (`wine9x` flavor) | 3DMark03 game tests run; intermittent corrupt frames (open); CPU tests run out of memory |
| **Windows NT 4.0** | NT4 (XDDM + shim) | `nvxmp.sys` + `nvx_nt4_shim.o` | `nvxdisp.dll` | Mesa ICD (Zink + NVK, no SSE), WineD3D (`wine9x` flavor) | 6/6 runner tests passed 2026-12-26; not retested since |
| **Windows NT 3.1** | Legacy VideoPort miniport + CSRSS display DDI | ages2001 `WINVBE.SYS`; experimental NVX miniport in `dist_nt31/NVX/` | ages2001 `WINVBE.DLL` | None (VBE framebuffer only) | Builds and passes import audit; runtime unverified |
| **WDDM 1.0 x64** (+ WoW64) | WDDM 1.0 | `nvx_wddm64.sys` | `nvx_umd64.dll`, `nvx_umd32.dll` | UMD over WineD3D, Mesa ICD (Zink + NVK) | Windows 7 x64: Aero and Direct3D 9 run |
| **WDDM 1.0 x86** (native) | WDDM 1.0 | `nvx_wddm32.sys` | `nvx_umd32.dll` | Same as x64, 32-bit | Vista x86: Aero shown once; the final build has not been booted |

---

## Shared 3D stack

Gallium Nine is no longer built. Every accelerated target uses the same layers:

```mermaid
flowchart LR
  D3D[Direct3D application] --> WINE[WineD3D 1.7.55<br/>ddraw / d3d8 / d3d9]
  GL[OpenGL application] --> ICD[NVX Mesa WGL ICD]
  WINE --> ICD
  ICD -->|default| ZINK[Zink] --> NVK[NVK<br/>nvx_nvk.dll]
  ICD -. fallback .-> NVC0[nvc0 Gallium]
  NVK --> NVKMD[nvkmd_nvx backend<br/>RM allocations + GPFIFO submit]
  NVKMD --> MP[NVX miniport / VxD / KMD]
  NVC0 --> MP
```

- **Renderer choice.** `NVX_RENDERER` is `auto` (Zink, then nvc0), `zink` or `nvc0`.
- **One Wine tree** (`submodules/wine`, `nvx/1.7.55`), built by `build/build_wine.sh`. XP x64 uses the upstream build; XP x86, NT4 and Win98 use the `wine9x` flavor.
- **One Mesa tree** (`submodules/mesa`), built by `build/build_mesa.sh` and `build/build_nvk_win.sh`. The submodule follows `nvx/25.2-620abi` (Mesa 25.2.8), which the 620 line is tested with; the scripts build it by default.
- **Submission.** NVK pushbuffers stay in the client's GPU address space. `NVK_EXEC` appends them to the client's GPFIFO with a kernel-owned semaphore release, and `NVK_WAIT` waits on that fence.

---

### Windows NT 3.1 (legacy VBE framebuffer, experimental NVX miniport)

```mermaid
flowchart TB
  subgraph Session[Windows NT 3.1 session]
    GDI[GDI / NT 3.x display calls] --> DDI[WINVBE.DLL<br/>ages2001 NT3X CSRSS display DDI]
    DDI -->|VideoPort mode, map, palette IOCTLs| MP[NVX miniport<br/>dist_nt31/NVX/WINVBE.SYS]
  end
  subgraph Kernel[Windows NT 3.1 kernel]
    MP --> NT4SHIM[src_nt4/nvx_nt4_shim.c<br/>NT4 compatibility layer]
    NT4SHIM --> NT31SHIM[src_nt31/nvx_nt31_shim.c<br/>NT 3.1 kernel and timing shims]
    MP -->|VideoPortInt10 / VBE| BIOS[VBE 2.0+ BIOS]
    MP -->|PCI config read-only probe| PCI[NVIDIA display BAR1 candidates]
  end
  BIOS -->|mode LFB address| MP
  PCI -->|match BIOS LFB to BAR1| FB[Linear framebuffer]
  GDI -->|software rendering| FB
```

The default `dist_nt31` package is the ages2001 WINVBE native VBE miniport and
CSRSS display DDI. The experimental `dist_nt31/NVX` package keeps the WINVBE
NT3X DDI and substitutes an NVX miniport built from the shared XDDM/OpenRM
source with `src_nt4/nvx_nt4_shim.c` and `src_nt31/nvx_nt31_shim.c`. It follows
the NT 3.1 `VideoPortInitialize`/`HwStartIO` interface, discovers supported
VBE linear modes when CSRSS queries them, and maps the BIOS framebuffer. The
miniport scans NVIDIA display functions and matches the VBE-reported LFB
against read-only BAR1 values; it does not resize or rewrite PCI BARs. OpenRM,
NVKMS, and GPU acceleration are not started on this target. The image is built
with NT 3.1 imports audited and PE OS version 1.0 / native subsystem version
3.10; runtime boot and scanout have not been verified.

Build the native package with `make -C src_nt31 clean all dist`; add the
experimental shim target with `make -C src_nt31 dist-nvx`. The release ZIP is
created by `./package.sh nt31 --skip-build` after staging.

---

### Windows XP x64 (XDDM x64 + WoW64)

```mermaid
flowchart TB
  subgraph User[User mode]
    APP64[64-bit OpenGL / Direct3D app]
    APP32[32-bit OpenGL / Direct3D app<br/>under WoW64]
    WD64[WineD3D x64]
    WD32[WineD3D x86, wine9x]
    ICD64[nvxogl64.dll + nvx_nvk.dll]
    ICD32[nvxogl32.dll + 32-bit nvx_nvk.dll]
    APP64 --> ICD64
    APP64 --> WD64 --> ICD64
    APP32 --> ICD32
    APP32 --> WD32 --> ICD32
    GDI[GDI display calls]
  end
  subgraph Kernel[Windows XP x64 kernel]
    DDI[nvxdisp.dll / nvxdisp32.dll]
    MP[nvxmp.sys<br/>OpenRM 620 + NVKMS]
    DDI --> MP
  end
  subgraph GPU[GPU]
    RM[GSP-RM firmware]
    ENG[3D, copy and display engines]
    RM --> ENG
  end
  GDI --> DDI
  ICD64 -->|NVX winsys escapes| MP
  ICD32 -->|NVX winsys escapes| MP
  MP -->|RM RPC, channel submission| RM
```

The 64-bit miniport owns device setup, memory mappings, the OpenRM/NVKMS lifecycle, display modes and the submission ABI for both 64-bit and WoW64 clients. 64-bit DLLs install in `System32`, 32-bit ones in `SysWOW64`.

---

### Windows XP x86 (XDDM native 32-bit)

This section describes a native 32-bit Windows XP installation, not WoW64.

```mermaid
flowchart TB
  subgraph User[User mode - native 32-bit]
    APPGL[OpenGL application] --> ICD[nvxogl32.dll + nvx_nvk.dll]
    APPD3D[Direct3D 6-9 application] --> WD[WineD3D, wine9x<br/>ddraw / d3d8 / d3d9] --> ICD
    GDI[GDI display calls]
  end
  subgraph Kernel[Windows XP x86 kernel]
    DDI[nvxdisp.dll] --> MP[nvxmp.sys<br/>OpenRM 620 + NVKMS]
  end
  GDI --> DDI
  ICD -->|NVX winsys escapes| MP
  MP -->|RM RPC, channel submission| GPU[GSP-RM firmware and GPU engines]
```

The build outputs `nvxmp32.sys` and `nvxdisp32.dll` are staged as `nvxmp.sys` and `nvxdisp.dll`; all user-mode DLLs install in `Windows\System32`.

The Microsoft-runtime D3D9 HAL prototype in `src_disp/xddm_d3d9/` predates the move to WineD3D. It is separate from the application-facing paths shown above and is not packaged. It tracks `CreateSurfaceEx` handles, creates PID/PDEV-scoped contexts and forwards bounded DP2 commands to a separate Gallium Nine worker; its guest runtime behavior is unverified. The Win98 DDI 8 HAL helper has been removed.

---

### Windows 98 SE (9x OpenRM path, single monitor)

```mermaid
flowchart TB
  subgraph Win98[Windows 98 SE]
    GDI[GDI / DIB callbacks] --> DIB[nvx.drv<br/>16-bit DIB display driver]
    APPGL[OpenGL app] --> ICD[nvxogl32.dll + nvx_nvk.dll]
    APPD3D[Direct3D 6-9 app] --> WD[WineD3D, wine9x] --> ICD
    DIB -->|VxD PM service| VXD[nvx.vxd<br/>VxD + DIOC transport]
    ICD -->|DIOC winsys requests| VXD
    VXD --> SHIM[NT / VideoPort / VMM shims<br/>src_win98/shim/]
    SHIM --> CORE[Shared miniport<br/>HwStartIO + OpenRM 620 + NVKMS]
  end
  CORE --> RM[GSP-RM firmware]
  RM --> GPU[GPU engines and display scanout]
```

`nvx.vxd` links the OpenRM x86 manifest through the NT-to-9x, VideoPort, MDL and VMM shims. The DIOC handler forwards the shared `IOCTL_NVX_*` ABI through `NvxShimDispatchMiniportIoctl()` to `HwStartIO`, one request at a time. GPU-accelerated OpenGL and Direct3D run through NVK.

Known issue: in 3DMark03 some frames draw a few objects with garbage geometry. It has been seen with Zink + NVK and not in the one nvc0 comparison run of game 1. The cause is not known. See [src_win98/README.md](src_win98/README.md) for build details.

---

### Windows NT 4.0 (NT4 XDDM + OpenGL / WineD3D)

```mermaid
flowchart TB
  subgraph User[Windows NT 4.0 user mode]
    GDI[GDI / NT4 display calls] --> DDI
    APP[OpenGL / Direct3D apps] --> OGL32[opengl32.dll]
    APP --> D3D9[WineD3D, wine9x<br/>ddraw / d3d8 / d3d9]
    OGL32 -->|ICD + GdiSwapBuffers| ICD[nvxogl32.dll + nvx_nvk.dll<br/>Mesa NVX_MESA_NT4=1]
    ICD -->|DDI / escape| DDI
    D3D9 --> OGL32
  end
  subgraph Kernel[Windows NT 4.0 kernel]
    DDI[nvxdisp.dll<br/>32-bit XDDM display DDI]
    MP[nvxmp.sys<br/>32-bit XDDM video miniport<br/>OpenRM 620 + NVKMS]
    SHIM[nvx_nt4_shim.o<br/>NT4 videoprt/kernel shims]
    DDI -->|DDI / escape requests| MP
    MP --- SHIM
  end
  subgraph GPU[Turing / Ampere / Ada GPU]
    RM[GSP-RM firmware]
    CE[Copy Engine / display scanout]
    RM --> CE
  end
  MP -->|DMA, RM RPC| RM
```

The NT 4.0 target (`src_nt4/`, staged in `dist_nt4/`) builds the 32-bit XDDM miniport linked with `nvx_nt4_shim.o` (kernel and `videoprt` exports NT 4.0 lacks) and `nvxdisp.dll`. The GSP firmware is loaded from `System32` rather than embedded (`NVX_FW_EXTERNAL`). `install.bat` installs the Mesa ICD, `nvx_nvk.dll` and WineD3D from `3d\` and sets `GALLIUM_OVERRIDE_CPU_CAPS=nosse`, since NT 4.0 does not enable SSE for applications. `build/build_nt4_graphics_tests.sh` builds the test suite.

---

### Windows Vista / 7 WDDM 1.0 x64 (+ WoW64)

```mermaid
flowchart TB
  subgraph User[User mode - Vista / 7 x64]
    APP[D3D9 app / DWM] --> RT[d3d9.dll runtime]
    RT --> UMD[nvx_umd64.dll / nvx_umd32.dll]
    UMD --> WD[private WineD3D<br/>nvx_d3d9w.dll + wined3d.dll]
    WD --> ICD[NVX Mesa ICD<br/>Zink + NVK]
    GLAPP[OpenGL app] --> ICD
  end
  subgraph Kernel[Windows Vista / 7 x64 kernel]
    DXG[dxgkrnl.sys]
    KMD[nvx_wddm64.sys<br/>WDDM 1.0 KMD]
    CORE[Shared XDDM miniport<br/>OpenRM 620 + NVKMS]
    VPS[dxgk_videoprt_shim.c]
    DXG -->|DXGK DDIs| KMD
    KMD -->|miniport StartIo| CORE
    CORE --- VPS
  end
  UMD -->|runtime callbacks| DXG
  ICD -->|D3DKMTEscape NVX_ESC_XDDM| DXG
  CORE --> GPU[GSP-RM firmware and GPU engines]
```

The KMD hosts the XDDM miniport: `dxgk_videoprt_shim.c` supplies the `videoprt.sys` exports over `dxgkrnl`, and the WDDM DDIs reach OpenRM through the miniport's `StartIo` interface. User-mode 3D reaches the miniport through `D3DKMTEscape`. The INF registers the Mesa ICD as the adapter's OpenGL driver. The UMD renders Direct3D 9 (including DWM composition) with its private WineD3D, and frames are presented on the GPU (`NVX_ESC_PRESENT_GPU`). Surfaces shared between processes are copied on the GPU, so DWM composition does not round-trip through the CPU. Vblank comes from NVKMS.

---

### Windows Vista / 7 WDDM 1.0 x86 (native 32-bit)

The same design with 32-bit binaries: `nvx_wddm32.sys` (linked against `libdxgkrnl32.a` with `_DriverEntry@8`), `nvx_umd32.dll`, `nvx_d3d9w32.dll`, `wined3d32.dll`, `nvxogl32.dll` and `nvx_nvk32.dll`. Build the OpenRM-hosted package with `make -C src_wddm dist32-hosted`. On x86, RM's `NvP64` callback arguments are still 64-bit, which matters for the vblank callback signature.
