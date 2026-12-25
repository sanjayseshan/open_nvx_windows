# Architecture

The diagrams and tables below describe the architecture across all driver targets, including the legacy framebuffer-only NT 3.1 path:

- **XDDM** (`Windows 2000/XP/2003 x64` with WoW64, and native `x86`)
- **Windows 98 SE** (`9x`, experimental single-monitor OpenRM VxD)
- **Windows NT 3.1** (`nt31`, ages2001 WINVBE framebuffer driver, with a separate experimental NVX miniport using NT4/NT31 shims)
- **Windows NT 4.0** (`nt4`, early-stage XDDM compatibility shim)
- **WDDM 1.0** (`Windows Vista / 7 x64` with WoW64, and native `x86`, early-stage)

OpenRM-backed targets share the OpenRM 535.113.01 core and GSP firmware (`gsp_ga10x.bin`, `gsp_tu10x.bin`), targeting Turing, Ampere, and Ada Lovelace GPUs. NT 3.1 is the exception: its native and experimental NVX paths use VBE framebuffer scanout without OpenRM. Family-aware source paths do not establish runtime support: RTX 3070 XP x64/WoW64 WGL and 3DMark05 have passed; GTX 1660 `.509` reaches GDI/RM readback and NVC0 screen/channel init but fails fence completion; NT 3.1, NT4, and WDDM runtime remain unverified or early-stage.

## Target Summary

| Target | Driver Model | Kernel Binary | Display / UMD Binary | 3D User-Mode Stack | Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Windows 2000/XP/2003 x64** (+ WoW64) | XDDM | `nvxmp.sys` (64-bit) | `nvxdisp.dll` (64-bit), `nvxdisp32.dll` (32-bit WoW64) | `nvxogl64.dll` / `nvxogl32.dll` (Mesa), `mesa99.dll` (x86 Nine), WineD3D (x64 & x86 fallback) | Primary; RTX 3070 XP x64 WGL/3DMark05 passed, GTX 1660 `.509` 3D under diagnosis |
| **Windows 2000/XP/2003 x86** (native) | XDDM | `nvxmp.sys` (`nvxmp32.sys`) | `nvxdisp.dll` (`nvxdisp32.dll`) | `nvxogl32.dll` (Mesa), `mesa99.dll` (Nine), Wine9x D3D8/DDraw | RTX 3070 XP x86 3DMark05 reported |
| **Windows 98 SE** | 9x (VxD + DIB) | `nvx.vxd` (32-bit LE, OpenRM 535) | `nvx.drv` (16-bit DIB, `DibEngine=0`) | `nvxogl32.dll` (Mesa, opt-in), `mesa99.dll` (Nine, `dist_win98/nine/`) | Experimental; boots OpenRM 535 + GDI shadow, NVKMS modeset & 3D incomplete (`softpipe` / `0x51`) |
| **Windows NT 3.1** | Legacy VideoPort miniport + CSRSS display DDI | Default: ages2001 `WINVBE.SYS`; experimental: NVX miniport staged as `dist_nt31/NVX/WINVBE.SYS`, NT4 shim + NT31 compatibility shims | ages2001 `WINVBE.DLL` (NT3X CSRSS DDI) | — (VBE framebuffer only) | Experimental NVX path; build and NT 3.1 import audit passed, runtime unverified |
| **Windows NT 4.0** | NT4 (XDDM + shim) | `nvxmp.sys` (`nvxmp32.sys`) + `nvx_nt4_shim.o` | `nvxdisp.dll` (`nvxdisp32.dll`) | — (no packaged 3D stack) | Early-stage; `videoprt.sys` export shims compile, runtime unvalidated |
| **WDDM 1.0 x64** (+ WoW64) | WDDM 1.0 | `nvx_wddm64.sys` (`dxgkrnl` + `videoprt` shim) | `nvx_umd64.dll` (`System32`), `nvx_umd32.dll` (`SysWOW64`) | D3D9Ex UMD -> `wddm_nine_winsys.c` -> `D3DDDI_DEVICECALLBACKS` | Early-stage; KMD/UMD compile and bridge to OpenRM lifecycle, runtime unvalidated |
| **WDDM 1.0 x86** (native) | WDDM 1.0 | `nvx_wddm32.sys` (`dxgkrnl` + `videoprt` shim) | `nvx_umd32.dll` (`System32`) | D3D9Ex UMD -> `wddm_nine_winsys.c` -> `D3DDDI_DEVICECALLBACKS` | Early-stage; KMD/UMD compile and bridge to OpenRM lifecycle, runtime unvalidated |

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
    APP64[64-bit OpenGL application]
    APP32[32-bit OpenGL application<br/>under WoW64]
    D3D932[32-bit D3D9 application<br/>under WoW64]
    D3D964[64-bit D3D9 application]
    D3DOther[64-bit D3D8 / DirectDraw application]
    OGL64[XP x64 OpenGL loader / WGL]
    OGL32[WoW64 OpenGL loader / WGL]
    ICD64[Mesa WGL ICD<br/>nvxogl64.dll]
    ICD32[Mesa WGL ICD<br/>nvxogl32.dll]
    NINE[Gallium Nine<br/>x86 mesa99.dll via d3d9.dll]
    WD32[Wine9x x86 switcher/runtime<br/>Nine-selectable D3D9;<br/>also D3D8 / DirectDraw]
    WD64[WineD3D x64<br/>D3D9 / D3D8 / DirectDraw to OpenGL]
    GDI[GDI / XDDM display calls]
    APP64 --> OGL64 --> ICD64
    APP32 --> OGL32 --> ICD32
    D3D932 --> NINE
    D3D932 -. alternative .-> WD32
    D3D964 --> WD64
    D3DOther --> WD64
    WD32 --> OGL32
    WD64 --> OGL64
    GDI --> DDI
    GDI --> DDI32
  end
  subgraph Kernel[Windows XP x64 kernel]
    DDI[nvxdisp.dll<br/>64-bit XDDM display DDI]
    DDI32[nvxdisp32.dll<br/>32-bit WoW64 display interface]
    MP[nvxmp.sys<br/>64-bit XDDM video miniport<br/>OpenRM 535 + NVKMS]
    DDI -->|DDI / escape requests| MP
    DDI32 -->|WoW64 display calls| MP
    ICD64 -->|NVX winsys ABI / escapes| MP
    ICD32 -->|NVX winsys ABI / escapes| MP
    NINE -->|Gallium Nouveau winsys / escapes| MP
  end
  subgraph GPU[Turing / Ampere / Ada GPU<br/>3070 tested, 1660 under diagnosis]
    RM[GSP-RM firmware<br/>RPC-managed resources]
    CE[Copy Engine / display scanout]
    GR[3D engine<br/>NVC0 channel & submission]
    RM --> CE
    RM --> GR
  end
  MP -->|DMA, RM RPC, channel submission| RM
  NINE -->|Gallium NVC0 command stream| GR
```

The 64-bit miniport (`nvxmp.sys`) owns device setup, memory mappings, OpenRM/NVKMS lifecycle, display modes, and the user/kernel submission ABI. Both `nvxdisp.dll` (`System32`) and `nvxdisp32.dll` (`SysWOW64`) reach the same x64 miniport. On XP x64, 64-bit user-mode DLLs install in `System32` and 32-bit WoW64 DLLs install in `SysWOW64`.

---

### Windows XP x86 (XDDM native 32-bit)

This section describes only a native 32-bit Windows XP installation, not 32-bit applications running under WoW64 on XP x64.

```mermaid
flowchart TB
  subgraph User[User mode - native 32-bit]
    APPGL[32-bit OpenGL application] --> WGL[XP OpenGL loader / WGL]
    WGL --> ICD[Mesa WGL ICD<br/>nvxogl32.dll]
    APP9[32-bit D3D9 application] --> NINE[Gallium Nine<br/>mesa99.dll via d3d9.dll]
    APP8[32-bit D3D8 / DirectDraw application] --> WD[Wine9x x86<br/>D3D8 / DirectDraw to OpenGL]
    WD --> WGL
    GDI[GDI / XDDM display calls]
    GDI --> DDI
  end
  subgraph Kernel[Windows XP x86 kernel]
    DDI[nvxdisp.dll<br/>32-bit XDDM display DDI]
    MP[nvxmp.sys<br/>32-bit XDDM video miniport<br/>OpenRM 535 + NVKMS]
    DDI -->|DDI / escape requests| MP
    ICD -->|NVX winsys ABI / escapes| MP
    NINE -->|Gallium Nouveau winsys / escapes| MP
  end
  subgraph GPU[Turing / Ampere / Ada GPU]
    RM[GSP-RM firmware<br/>RPC-managed resources]
    CE[Copy Engine / display scanout]
    GR[3D engine<br/>NVC0 channel & submission]
    RM --> CE
    RM --> GR
  end
  MP -->|DMA, RM RPC, channel submission| RM
  NINE -->|Gallium NVC0 command stream| GR
```

Every application and user-mode DLL is 32-bit, and the kernel miniport is 32-bit. The build outputs `nvxmp32.sys` and `nvxdisp32.dll` are staged under the standard names `nvxmp.sys` and `nvxdisp.dll`; all user-mode graphics DLLs install in `Windows\System32`.

The Microsoft-runtime D3D9 HAL prototypes are separate from the application-facing Nine paths shown above. Windows 2000/XP XDDM uses Microsoft's supported D3D9 runtime; Win98 uses its DDI 8 Direct3D HAL, which is forward compatible with the DX9 runtime. Microsoft's [DirectX 9.0b platform list](https://learn.microsoft.com/en-us/security-updates/SecurityBulletins/2003/ms03-030) excludes Windows NT 4.0, and NT 3.1 has no Microsoft D3D9 runtime target, so both retain their existing older DirectX/OpenGL or framebuffer paths. NT4's packaged `d3d9.dll` is the project's Wine/Nine application path, not Microsoft's D3D9 runtime. The opt-in XP/2000 XDDM path in `src_disp/xddm_d3d9/` tracks `CreateSurfaceEx` handles, creates PID/PDEV-scoped contexts, and forwards bounded DP2 state, material/light, clear, texture upload, transform, and primitive commands through a separate user-mode Nine worker. Win98's `src_win98/nvx_d3d9/` helper implements its D3DHAL callbacks and calls Nine directly. Both advertise bounded fixed-function hardware transform and lighting. These paths remain experimental, outside the standard package path, and guest runtime behavior and scanout/readback are unverified. Their DDI/resource adapters stay separate from WDDM and from one another; only Nine-facing operations are shared.

---

### Windows 98 SE (9x OpenRM path, single monitor)

```mermaid
flowchart TB
  subgraph Win98[Windows 98 SE interfaces]
    GDI[GDI / DIB callbacks] --> DIB[nvx.drv<br/>16-bit DIB display driver<br/>DibEngine=0]
    APPGL[OpenGL app] --> WGL[Win98 WGL / ICD loader]
    WGL --> ICD[Mesa Nouveau ICD<br/>nvxogl32.dll, opt-in]
    APP9[D3D9 app] --> SW[Wine9x d3d9.dll switcher]
    SW --> NINE[Gallium Nine<br/>mesa99.dll, Mesa 25.1.6]
    DIB -->|VxD PM service 0x7d00| VXD[nvx.vxd<br/>32-bit LE VxD + DIOC transport]
    ICD -->|DIOC winsys requests| VXD
    NINE -->|DIOC winsys requests| VXD
    VXD --> SHIM[NT / VideoPort / VMM shims<br/>src_win98/shim/]
    SHIM --> CORE[Shared miniport<br/>HwStartIO + OpenRM 535]
  end
  CORE --> RM[GSP-RM firmware<br/>GSPGA10X.BIN / GSPTU10X.BIN]
  RM --> GPU[Turing / Ampere / Ada GPU<br/>RTX 3070 tested]
  GPU --> DISP[Primary display scanout]
```

The default Win98 build (`WIN98_OPENRM=1`) links the pinned upstream OpenRM 535 x86 manifest into `nvx.vxd` via NT-to-9x, VideoPort, MDL, and VMM assembly shims (`src_win98/shim/`) and loads `GSPGA10X.BIN` at `Init_Complete`. The VxD DIOC handler forwards the shared `IOCTL_NVX_*` ABI through `NvxShimDispatchMiniportIoctl()` to `HwStartIO`. Currently, `nvx.vxd` boots and attaches OpenRM 535 with working GDI shadow/DIB readback, while `nvx_nvkms_win98.c` still has fail-closed modeset stubs, `mapCpu` / VASpace allocations return `0x51` (`NV_ERR_NO_MEMORY`) for Mesa buffers, and OpenGL falls back to `softpipe`. See [src_win98/README.md](src_win98/README.md) for details.

---

### Windows NT 4.0 (NT4 XDDM + OpenGL/Nine 3D)

```mermaid
flowchart TB
  subgraph User[Windows NT 4.0 user mode]
    GDI[GDI / NT4 display calls] --> DDI
    APP[OpenGL / D3D9 apps] --> OGL32[opengl32.dll]
    APP --> D3D9[d3d9.dll / mesa99.dll<br/>Gallium Nine]
    OGL32 -->|ICD + GdiSwapBuffers| ICD[nvxogl32.dll<br/>Mesa NVX_MESA_NT4=1]
    ICD -->|DDI / escape| DDI
    D3D9 -->|DDI / escape| DDI
  end
  subgraph Kernel[Windows NT 4.0 kernel]
    DDI[nvxdisp.dll<br/>32-bit XDDM display DDI]
    MP[nvxmp.sys<br/>32-bit XDDM video miniport<br/>OpenRM 535 + NVKMS]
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

The NT 4.0 target (`src_nt4/`, staged in `dist_nt4/` with `nvx_nt4.inf`, `install.bat`, and `3d/`) builds the 32-bit XDDM miniport (`nvxmp.sys`, subsystem 4.0) linked with `src_nt4/nvx_nt4_shim.o` (QPC calibration, `PsGetProcessExitStatus`, `MmAllocatePagesForMdl`/paged-pool lock, and process-exit MDL cleanup) and `nvxdisp.dll` (with `RCDATA` resource 1 OEM metrics and `DDI_DRIVER_VERSION_NT4`). User-mode 3D (`dist_nt4/3d/` and `dist_nt4_3d/`) provides `nvxogl32.dll` (`NVX_MESA_NT4=1`, `-Dsse2=false`, `GdiSwapBuffers` patched to `DrvSwapBuffers`) and `d3d9.dll` / `mesa99.dll` (`NVX_NINE_NT4=1`) with `src_nt4/nvx_nt4_user_compat.c`; `build/build_nt4_graphics_tests.sh` builds the NT4 test suite in `vm/test_outputs/nt4/`.

---

### Windows Vista / 7 WDDM 1.0 x64 (+ WoW64, early-stage)

```mermaid
flowchart TB
  subgraph User[User mode - Vista / 7 x64]
    APP64[64-bit D3D9Ex / DWM] --> RT64[d3d9.dll runtime]
    APP32[32-bit D3D9Ex<br/>under WoW64] --> RT32[WoW64 d3d9.dll runtime]
    RT64 --> UMD64[nvx_umd64.dll<br/>System32]
    RT32 --> UMD32[nvx_umd32.dll<br/>SysWOW64]
    UMD64 --> WS64[wddm_nine_winsys.c]
    UMD32 --> WS32[wddm_nine_winsys.c]
  end
  subgraph Kernel[Windows Vista / 7 x64 kernel]
    DXG[dxgkrnl.sys<br/>DirectX Graphics Kernel]
    KMD[nvx_wddm64.sys<br/>WDDM 1.0 KMD shim]
    VPS[dxgk_videoprt_shim.c<br/>VideoPort* over dxgkrnl + ntoskrnl]
    CORE[OpenRM 535 + NVKMS lifecycle<br/>src_driver/nvx_openrm_lifecycle.c]
    WS64 -->|D3DDDI_DEVICECALLBACKS| DXG
    WS32 -->|D3DDDI_DEVICECALLBACKS| DXG
    DXG -->|DXGK_DRIVER_INITIALIZATION_DATA DDIs| KMD
    KMD --> CORE
    CORE --- VPS
  end
  subgraph GPU[Turing / Ampere / Ada GPU]
    RM[GSP-RM firmware]
    CE[Copy Engine / scanout]
    GR[3D engine]
    RM --> CE
    RM --> GR
  end
  CORE -->|DMA, RM RPC| RM
```

In `src_wddm/`, `nvx_wddm64.sys` registers `DXGK_DRIVER_INITIALIZATION_DATA` via `DxgkInitialize` (linking `libdxgkrnl64.a`) and bridges `AddDevice`, `StartDevice`, VidPN, and interrupt callbacks to the shared `src_driver/` OpenRM 535 + NVKMS lifecycle. `dxgk_videoprt_shim.c` implements the `videoprt.sys` exports expected by OpenRM over `dxgkrnl.sys` and `ntoskrnl.exe`. User-mode `nvx_umd64.dll` (`System32`) and `nvx_umd32.dll` (`SysWOW64`) implement `OpenAdapter` and `D3DDDI_ADAPTERFUNCS` / `D3DDDI_DEVICEFUNCS`, routing resource allocation, locking, command submission, and presentation through `D3DDDI_DEVICECALLBACKS`.

---

### Windows Vista / 7 WDDM 1.0 x86 (native 32-bit, early-stage)

```mermaid
flowchart TB
  subgraph User[User mode - native 32-bit Vista / 7]
    APP32[32-bit D3D9Ex / DWM] --> RT32[d3d9.dll runtime]
    RT32 --> UMD32[nvx_umd32.dll<br/>System32]
    UMD32 --> WS32[wddm_nine_winsys.c]
  end
  subgraph Kernel[Windows Vista / 7 x86 kernel]
    DXG[dxgkrnl.sys<br/>DirectX Graphics Kernel]
    KMD[nvx_wddm32.sys<br/>WDDM 1.0 KMD shim]
    VPS[dxgk_videoprt_shim.c<br/>VideoPort* over dxgkrnl + ntoskrnl]
    CORE[OpenRM 535 + NVKMS lifecycle<br/>src_driver/nvx_openrm_lifecycle.c]
    WS32 -->|D3DDDI_DEVICECALLBACKS| DXG
    DXG -->|DXGK_DRIVER_INITIALIZATION_DATA DDIs| KMD
    KMD --> CORE
    CORE --- VPS
  end
  subgraph GPU[Turing / Ampere / Ada GPU]
    RM[GSP-RM firmware]
    CE[Copy Engine / scanout]
    GR[3D engine]
    RM --> CE
    RM --> GR
  end
  CORE -->|DMA, RM RPC| RM
```

The native 32-bit WDDM path pairs `nvx_wddm32.sys` (linked against `libdxgkrnl32.a` with `_DriverEntry@8`) and `nvx_umd32.dll` in `System32`, sharing the same `dxgk_videoprt_shim.c` and `wddm_nine_winsys.c` bridges to OpenRM 535 + NVKMS.
