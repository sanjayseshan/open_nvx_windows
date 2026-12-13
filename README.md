# NVX: Open source NVIDIA Drivers for Windows

This project develops experimental NVIDIA display drivers for Windows XP and Windows 98 SE. The XP miniport uses NVIDIA OpenRM 535 and upstream NVKMS behavior, with shared code intended for Turing, Ampere, and Ada Lovelace. Runtime support is not established by family tables or successful builds. The RTX 3070 has completed local XP x64/WoW64 WGL tests. On the GTX 1660 `.509` VM, the Mesa software fallback has been removed and the NVC0 hardware screen/channel now initialize, but fence completion fails and the captured render target is black; 3D acceleration remains incomplete and physical scanout is unverified. RTX 3080 and 3080 Ti issues from `.507` remain unresolved. Windows 98 uses a separate experimental bootstrap.

### Driver version and XP packages

Current NVX XP driver version: **535.113.01.509** based on NVIDIA Open GPU Kernel Modules **535.113.01**.



### Compatibility and Validation Status
<table>
  <thead>
    <tr>
      <th rowspan="2">Windows Version</th>
      <th rowspan="2">Driver Model</th>
      <th colspan="2">Turing (GTX 16xx)</th>
      <th colspan="2">Turing (RTX 20xx)</th>
      <th colspan="2">Ampere (RTX 30xx)</th>
      <th colspan="2">Lovelace (RTX 40xx)</th>
      <th rowspan="2">Notes</th>
    </tr>
    <tr>
      <th>2D</th>
      <th>3D</th>
      <th>2D</th>
      <th>3D</th>
      <th>2D</th>
      <th>3D</th>
      <th>2D</th>
      <th>3D</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td><strong>Windows 95</strong></td>
      <td>9x</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>GA104 only (3060/70), might work</td>
    </tr>
    <tr>
      <td><strong>Windows 98 (SE)</strong></td>
      <td>9x</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>GA104 only (3060/70)</td>
    </tr>
    <tr>
      <td><strong>Windows ME</strong></td>
      <td>9x</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>GA104 only (3060/70)</td>
    </tr>
    <tr>
      <td><strong>Windows 2000</strong></td>
      <td>XDDM</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">⬜</td>
      <td align="center">🟥</td>
      <td>GTX 1660 `.509`: NVC0 screen/channel initialize; fence timeout and black render capture. RTX 3070 WGL path tested on `.507`; `.509` regression retest is inconclusive.</td>
    </tr>
    <tr>
      <td><strong>Windows XP x64</strong></td>
      <td>XDDM</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td>GTX 1660 `.509`: NVC0 screen/channel initialize; fence timeout and black render capture. RTX 3070 WGL path tested on `.507`; `.509` regression retest is inconclusive.</td>
    </tr>
    <tr>
      <td><strong>Windows XP x86</strong></td>
      <td>XDDM</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td align="center">⬜</td>
      <td>Native XP x86 hardware acceleration not validated; WoW64 tests run on XP x64.</td>
    </tr>
    <tr>
      <td><strong>ReactOS</strong></td>
      <td>XDDM</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td></td>
    </tr>
    <tr>
      <td><strong>Windows Vista x64</strong></td>
      <td>XDDM</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td>backported drivers exist, no WDDM/aero</td>
    </tr>
    <tr>
      <td><strong>Windows Vista x86</strong></td>
      <td>XDDM</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td>no WDDM/aero</td>
    </tr>
    <tr>
      <td><strong>Windows 7 x64</strong></td>
      <td>XDDM</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td>official drivers exist, no WDDM/aero</td>
    </tr>
    <tr>
      <td><strong>Windows 7 x86</strong></td>
      <td>XDDM</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td>no WDDM/aero</td>
    </tr>
  </tbody>
</table>

<h4>Legend</h4>
<ul>
  <li>🟩 <strong>Full support</strong></li>
  <li>🟢 <strong>Compatibility mode</strong></li>
  <li>🟨 <strong>Experimental</strong></li>
  <li>🟥 <strong>No support</strong></li>
  <li>⬜ <strong>Not validated</strong></li>
</ul>

<blockquote>
  <p><strong>Note:</strong> Builds and device IDs do not establish runtime support. Current hardware evidence:</p>
  <ul>
    <li>Windows XP x64, Windows XP x86, Windows 98SE</li>
    <li>NVIDIA RTX 3070: XP x64/WoW64 WGL suite and rendered captures</li>
    <li>NVIDIA GTX 1660: `.509` XP x64 Mesa selects `NV168` and opens an NVC0 channel, but fence timeout leaves the render capture black</li>
  </ul>
</blockquote>

### Tested Operating System Support
* **Windows XP Professional x64 Edition (NT 5.2):** Main target; experimental. RTX 3070 WGL tests pass locally on `.507`; `.509` regression retest is inconclusive. GTX 1660 `.509` now creates an NVC0 screen/channel but has fence timeouts and a black render capture; physical output is unverified.
* **Windows XP Professional x86 (NT 5.1):** Separate 32-bit build target. Native x86 hardware acceleration is not currently validated.
* **Windows 98 Second Edition (SE, 4.10):** Experimental, single-monitor target with an Ampere-oriented bootstrap. 2D and 3D acceleration are partial and somewhat unreliable. Tested in VM with passthrough.
* **Windows 95/ME/2000/Vista/7 and ReactOS:** Expected compatibility but untested.

### Hardware Validation & GPU Scope
* **Host Platform:** AMD AM5 (Ryzen 9000 series, IOMMU / VFIO passthrough)
* **Validated GPU path:** NVIDIA GeForce RTX 3070, GA104, PCI device ID `10DE:2488`, for the recorded XP x64/WoW64 WGL tests. This does not establish the same behavior on other cards.
* **GTX 1660 status:** GTX 1660 XP x64 `.509` VM reaches OpenRM initialization and matching GDI/RM memory readback, but NVC0 fences time out and the 3D suite fails. Physical monitor output and complete accelerated 2D are not confirmed.
* **Other cards:** RTX 3080 and RTX 3080 Ti `.507` failures remain unresolved; current `.509` retests are needed.
* **Tested Displays:** RTX 3070 dual-monitor setup (2560×1440 and 1920×1080, 32bpp); refresh up to 165 Hz. This is not a GTX 1660 physical-output result.
* **OpenRM XP install matches:** 209 Turing, Ampere, and Ada PCI IDs generated from NVIDIA 535 device names. This is an install/build scope only. Ada has no 3D acceleration support.
---

## Architectural Comparison

| Feature | Windows XP (x86) | Windows XP (x64) | Windows 98 SE |
| :--- | :--- | :--- | :--- |
| **Driver Architecture** | Windows 2000/XP Display Driver Model (XDDM 32-bit) | Windows XP Display Driver Model (XDDM 64-bit) | Hybrid Ring 0 VxD + 16-bit GDI Display Driver |
| **Kernel Component** | `nvxmp.sys` (32-bit video miniport driver, built as `nvxmp32.sys`) | `nvxmp.sys` (64-bit video miniport driver) | `nvx.vxd` (32-bit LE Virtual Device Driver) |
| **Display Component** | `nvxdisp.dll` (32-bit GDI display driver, built as `nvxdisp32.dll`) | `nvxdisp.dll` (64-bit GDI display driver) | `nvx.drv` (Head 0); optional `nvx2.drv` Head 1 build |
| **2D Acceleration Engine** | OpenRM lifecycle builds; accelerated copy/fill path not yet ported | OpenRM lifecycle builds; accelerated copy/fill path not yet ported | GPU-backed 32bpp GDI solid fills via VxD/OpenRM; CPU fallback for other operations |
| **3D Acceleration Engine** | OpenRM NVC0 path builds; native XP x86 hardware runtime unvalidated | RTX 3070 WGL path tested on `.507`; GTX 1660 `.509` screen/channel initialize but fence timeout leaves rendering incomplete | Experimental x86 Mesa/Nouveau and Nine; app coverage remains unreliable |
| **Hardware Bootstrap** | OpenRM 535; native XP x86 runtime unvalidated | OpenRM 535; RTX 3070 `.507` tested, GTX 1660 `.509` initializes NVC0 but submission completion is unresolved | Experimental legacy GSP bootstrap; not broadly validated |
| **Multi-Monitor Method** | Windows XP XDDM multi-head scanout surfaces / DualView | Windows XP XDDM multi-head scanout surfaces / DualView | Win98 single-monitor package; native EVO reports both heads active, GDI dual-view partially validated |
| **Tested Resolutions** | 2560×1440 + 2560×1440 @ 32bpp True Color | 2560×1440 + 2560×1440 @ 32bpp True Color | 2560×1440 @ 32bpp primary; GSP/EVO modeset and matching 10,240-byte pitch boot-tested |

---
## Architecture

The diagrams show the implemented data flow and current boundaries. XP x64 is the primary target; its diagram includes both native x64 applications and 32-bit applications running under WoW64. Native XP x86 is a separate build and does not inherit WoW64 test results. OpenGL uses Mesa/Nouveau; x86 D3D9 can use Gallium Nine, while WineD3D supplies compatibility paths. RTX 3070 XP x64/WoW64 WGL has passed; GTX 1660 `.509` reaches GDI/RM readback but its 3D suite fails. Family-aware source paths do not establish support for other GPUs.

### Windows XP x64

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
    NINE[Gallium Nine<br/>x86 d3d9.dll, selected backend]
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
  end
  subgraph Kernel[Windows XP x64 kernel]
    DDI[nvxdisp.dll<br/>64-bit XDDM display DDI]
    DDI32[nvxdisp32.dll<br/>32-bit WoW64 display interface]
    MP[nvxmp.sys<br/>64-bit XDDM video miniport]
    DDI -->|DDI / escape requests| MP
    DDI32 -->|WoW64 display calls| MP
    ICD64 -->|NVX winsys ABI / escapes| MP
    ICD32 -->|NVX winsys ABI / escapes| MP
    NINE -->|Gallium Nouveau winsys / escapes| MP
  end
  subgraph GPU[Turing / Ampere / Ada GPU<br/>shared XP path; 3070 tested, 1660 under diagnosis]
    RM[GSP-RM firmware<br/>RPC-managed resources]
    CE[Copy Engine / display scanout]
    GR[3D engine<br/>channel and submission path]
    RM --> CE
    RM --> GR
  end
  MP -->|DMA, RM RPC, channel submission| RM
  NINE -->|Gallium NVC0 command stream| GR
```

The miniport owns device setup, memory mappings, RM/GSP communication, display modes, and the user/kernel submission ABI. The x64 and WoW64 display interfaces both reach the same x64 miniport. Mesa's WGL ICD and Nouveau winsys use that ABI for OpenGL. The x86 Wine9x switcher defaults globally to Mesa9x Gallium Nine after installation; Wine9x's WineD3D runtime supplies D3D8/DirectDraw and a D3D9 fallback. x64 D3D applications use the separate WineD3D build. On XP x64, all 32-bit user-mode DLLs shown here install in `SysWOW64`.

### Windows XP x86 (native 32-bit)

This section describes only a native 32-bit Windows XP installation. It does not describe 32-bit applications running under WoW64 on XP x64.

```mermaid
flowchart TB
  subgraph User[User mode - native 32-bit]
    APPGL[32-bit OpenGL application] --> WGL[XP OpenGL loader / WGL]
    WGL --> ICD[Mesa WGL ICD<br/>nvxogl32.dll]
    APP9[32-bit D3D9 application] --> NINE[Gallium Nine<br/>d3d9.dll, selected backend]
    APP8[32-bit D3D8 / DirectDraw application] --> WD[Wine9x x86<br/>D3D8 / DirectDraw to OpenGL]
    WD --> WGL
    GDI[GDI / XDDM display calls]
    GDI --> DDI
  end
  subgraph Kernel[Windows XP x86 kernel]
    DDI[nvxdisp.dll<br/>32-bit XDDM display DDI]
    MP[nvxmp.sys<br/>32-bit XDDM video miniport]
    DDI -->|DDI / escape requests| MP
    ICD -->|NVX winsys ABI / escapes| MP
    NINE -->|Gallium Nouveau winsys / escapes| MP
  end
  subgraph GPU[Turing / Ampere / Ada GPU<br/>shared XP path; native x86 hardware unvalidated]
    RM[GSP-RM firmware<br/>RPC-managed resources]
    CE[Copy Engine / display scanout]
    GR[3D engine<br/>channel and submission path]
    RM --> CE
    RM --> GR
  end
  MP -->|DMA, RM RPC, channel submission| RM
  NINE -->|Gallium NVC0 command stream| GR
```

The x86 diagram is the same graphics route without WoW64: every application and user-mode DLL is 32-bit, and the kernel miniport is also 32-bit. The build outputs `nvxmp32.sys` and `nvxdisp32.dll` are staged under the standard package names `nvxmp.sys` and `nvxdisp.dll`; all user-mode graphics DLLs install under `Windows\\System32`. Gallium Nine supplies D3D9; WineD3D supplies D3D8 and DirectDraw. The latest user-reported 3DMark05 run on this path scored 5,409.

### Windows 98 SE (experimental, single monitor)

```mermaid
flowchart TB
  subgraph Win98[Windows 98 SE interfaces]
    GDI[GDI solid fills] --> DIB[nvx.drv<br/>16-bit DIB display driver]
    APPGL[OpenGL app] --> WGL[Win98 WGL / ICD loader]
    WGL --> ICD[Mesa Nouveau ICD<br/>x86, experimental]
    APP9[D3D9 app] --> SW[D9Switcher<br/>Wine9x]
    SW --> NINE[Gallium Nine<br/>Mesa 25.1.6]
    DIB -->|VxD PM service| VXD[nvx.vxd<br/>VxD + DIOC transport]
    ICD -->|DIOC winsys requests| VXD
    NINE -->|DIOC winsys requests| VXD
    VXD --> SHIM[VideoPort / NT compatibility shims]
    SHIM --> CORE[Shared miniport<br/>HwStartIO + OpenRM/GSP]
  end
  CORE --> RM[GSP-RM firmware]
  RM --> GPU[Ampere-oriented target<br/>RTX 3070 tested<br/>Copy Engine + NVC0]
  GPU --> DISP[Primary display scanout / present]
```

Eligible 32bpp GDI solid fills go through `nvx.drv`, the VxD transport, and shared OpenRM/GSP submission; other 2D operations use CPU fallback. `DibEngine=0` is required for the driver's BitBlt callback. Experimental Mesa OpenGL and Gallium Nine D3D9 paths also reach the miniport through DIOC shims. OpenGL cube/gears and a bounded Nine triangle have rendered in earlier runs. In the current 3DMark03 run, Nine initializes and submits NVC0 draws, but the visible output is flashing/black and GART backing allocations fail under load. This is not reliable general 3D support. QHD modesetting has been exercised; the package target remains one monitor. See [src_win98/README.md](src_win98/README.md) for details.

---

## Build Instructions

### Debian 12 host prerequisites

These commands assume a Debian 12 (Bookworm) amd64 host and a checkout with its source submodules initialized. Install the base tools and both MinGW targets for XP x64/x86 driver builds:

```sh
sudo apt update
sudo apt install build-essential git python3 \
  gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 \
  gcc-mingw-w64-i686 g++-mingw-w64-i686 \
  binutils-mingw-w64 genisoimage perl
git submodule update --init --recursive
```

The XP miniport uses the 535.113.01 GA10x GSP firmware in
`dist_full/gsp_ga10x.bin`. Run `./tools/extract_nvidia535_firmware.sh` to
verify/extract the matching 535 Turing payload into `dist_full/gsp_tu10x.bin`.
Both payloads are included in the install bundles. XP delegates family and
firmware selection to OpenRM; matching an INF ID or embedding its firmware
does not prove hardware initialization. Win98 retains a separate experimental
Ampere-oriented bootstrap. The miniport build does not build the OpenGL ICD or
DirectX translation layer; build both before packaging graphics support.

For the Mesa WGL ICD, install the additional cross-build tools:

```sh
sudo apt install gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix \
  gcc-mingw-w64-i686-posix g++-mingw-w64-i686-posix \
  ninja-build python3-venv python3-pip python3-ply pkg-config bison flex \
  libelf-dev libzstd-dev libexpat1-dev zlib1g-dev
python3 -m venv /tmp/nvx-meson-venv
/tmp/nvx-meson-venv/bin/pip install 'meson>=1.3' mako pyyaml
```

VFIO/QEMU integration tests and offline guest-image updates additionally need host tools such as `qemu-system-x86`, `qemu-utils`, `libguestfs-tools`, `guestmount`, `libhivex-bin` (for `hivexregedit`), and `genisoimage`. They are not required for cross-compilation. VFIO also requires host IOMMU/VFIO configuration and access to the target GPU; see [test/README.md](test/README.md).

The Windows 98 16-bit display driver additionally needs Open Watcom C/C++ and JWasm; see [src_win98/README.md](src_win98/README.md).


### Build and package both XP architectures

```sh
NVX_PACKAGE_TARGETS=xp JOBS=8 ./package.sh
```

ZIPs are written to `release_packages/`. Run the package's `install.bat` as
Administrator and reboot. The x86 package installs the D3D9 switcher and
`mesa99.dll` into native `System32`; the x64 package installs those x86 DLLs into
`SysWOW64`. Both installers set the 32-bit `HKLM\Software\D9Switcher` value
`global` to `nineforce`, so ordinary 32-bit D3D9 applications use Gallium Nine
without copying DLLs into each application folder. Existing executable-specific
switcher settings take precedence; application-local D3D9 DLLs also retain normal
Windows loader precedence. Native x64 Direct3D uses WineD3D; the packaged Gallium
Nine frontend is x86. D3D8 and DirectDraw use the packaged WineD3D backends.

### Build Windows XP x64 driver binaries

From the repository root:

```sh
# Build OpenRM 535 miniports for XP x64 and x86.
make -C src_driver full full32

# Build both display-driver architectures; use target nvxdisp.dll for x64 only.
make -C src_disp all
```

Outputs are `src_driver/nvxmp.sys`, `src_disp/nvxdisp.dll`, and `src_disp/nvxdisp32.dll`. Host-side checks are separate from compilation:

```sh
make -C src_driver check
make -C src_disp check
```

To stage the x64 miniport and display DLL in the install bundle after building:

```sh
install -D -m 0644 src_driver/nvxmp.sys dist_full/nvxmp.sys
install -D -m 0644 src_disp/nvxdisp.dll dist_full/nvxdisp.dll
```

Keep the matching `dist_full/nvx.inf`, both GSP payloads, and
`dist_full/install.bat` alongside them. The GA10x firmware is embedded in the
miniport; the firmware files are also included in the prepared install bundle.

The default miniport target is not the full hardware configuration; use `full` for the GSP build. To build the XP-compatible Mesa WGL ICD, the script applies temporary patches to the Mesa submodule, builds in `/tmp`, restores the submodule source, and copies finished DLLs to `dist_full/`:

```sh
NVX_MESA_ARCH=x64 MESON=/tmp/nvx-meson-venv/bin/meson ./build/build_mesa_xp64.sh
NVX_MESA_ARCH=x86 MESON=/tmp/nvx-meson-venv/bin/meson ./build/build_mesa_xp64.sh
```

The x64 build produces `dist_full/nvxogl64.dll` and `dist_full/nvxmesa.dll`; x86 produces `dist_full/nvxogl32.dll`. The ICD build includes Nouveau and Softpipe. A DLL's presence alone does not establish that an application selected Nouveau or completed its workload on the GPU.

### Build the DirectX-to-OpenGL layer (required for DirectX)

XP x64 keeps the pinned Wine source build for WineD3D. XP x86 uses the Wine9x XP switchers and Mesa9x Gallium Nine; Wine9x is an x86-only source tree. Build the x64 WineD3D runtime and the Wine9x x86 runtime from root-owned scripts:

```sh
NVX_WINE_ARCHES=x64 ./build/build_wined3d_xp.sh
./build/build_wine9x_xp.sh
```

WineD3D outputs go to `vm/wined3d_xp/x64/`; Wine9x's XP switchers and shared WineD3D DLLs go to `vm/wined3d_xp/x86/`. The x86 `d3d9.dll` switcher can select `mesa99.dll` for an application through Wine9x's `D9Switcher` registry setting. The XP x86 Nouveau OpenGL ICD still comes from the separate Mesa build while Nouveau's WGL integration is being ported into Mesa9x. Stage the x64 WineD3D outputs and x86 Wine9x/Nine outputs for the full installer:

```sh
for dll in d3d9 d3d8 ddraw wined3d libwine; do
  install -D -m 0644 "vm/wined3d_xp/x64/$dll.dll" "dist_full/$dll.dll"
done
for dll in d3d9 d3d8 ddraw wined3d wined8 wined9 winedd; do
  install -D -m 0644 "vm/wined3d_xp/x86/$dll.dll" "dist_full/x86/$dll.dll"
done
```

The XP installers deploy the x86 D3D9 switcher, `mesa99.dll`, and the x86 WineD3D components to `SysWOW64`, where the `HKLM\Software\D9Switcher` setting selects Nine or WineD3D. The x64 DLLs belong at the package root and go to `Windows\System32`. VM and VFIO automation is machine-specific, ignored under `vm/`, and not included in a fresh source checkout.

### Build the Gallium Nine Direct3D 9 frontend

Gallium Nine is built as an x86 DLL from Mesa 25.1.6 bundled in `submodules/mesa9x/mesa-25.1.x`. XP-specific changes are kept in root-owned patch directories and applied to a disposable source copy:

```sh
./build/build_d3d9_nine.sh
```

The script checks the Mesa 25.1.6 pin, applies root-owned Mesa9x patches to a disposable source copy, builds `mesa99.dll`, and stages it as `dist_full/x86/mesa99.dll`. Wine9x's `d3d9.dll` switcher selects this frontend when the app's `HKLM\Software\D9Switcher` value is `nineforce`; direct Nine DLLs can also be staged for controlled tests. The x86 Nine path has completed physically visible 3DMark05 game tests on both XP targets. Earlier black runs exhausted the userspace BO table; a score alone does not prove visible output. CSMT is gated off when Nouveau does not advertise persistent coherent mappings. Keep the separate x64 WineD3D build for x64 applications.

### Build Windows XP x86 driver binaries

```sh
make -C src_driver full32
make -C src_disp nvxdisp32.dll

# Stage with the filenames expected inside a 32-bit XP guest.
install -D src_driver/nvxmp32.sys dist32/nvxmp.sys
install -D src_disp/nvxdisp32.dll dist32/nvxdisp.dll
```

Include `dist32/nvx.inf` in the package. Build the 32-bit Mesa ICD with `NVX_MESA_ARCH=x86 ./build/build_mesa_xp64.sh` and stage `dist_full/nvxogl32.dll` in `dist32/` as shown below. Every binary in this native x86 package must be 32-bit.

Assemble the native XP x86 installer package after building the x86 Mesa ICD, WineD3D, and Gallium Nine. Build WineD3D first, then Nine so Nine remains the selected `d3d9.dll`:

```sh
install -D -m 0644 dist_full/gsp_ga10x.bin dist32/gsp_ga10x.bin
install -D -m 0644 dist_full/nvxogl32.dll dist32/nvxogl32.dll
install -D -m 0644 dist_full/x86/d3d9.dll dist32/d3d9.dll
for dll in d3d8 ddraw wined3d libwine; do
  install -D -m 0644 "dist_full/x86/$dll.dll" "dist32/$dll.dll"
done
install -D -m 0644 vm/test_outputs/test_gpu_accel32.exe dist32/test_gpu_accel32.exe
install -D -m 0644 vm/test_outputs/3d_tests/wglgears32.exe dist32/wglgears32.exe
install -D -m 0644 dist_full/x86/test_3dmark_launch_diag.exe dist32/test_3dmark_launch_diag.exe
```

The resulting `dist32/` package includes `install.bat`. Run it as Administrator inside native Windows XP x86. It rejects WoW64, backs up replaced files, installs the x86 driver, Mesa OpenGL ICD, Gallium Nine D3D9 and WineD3D D3D8/DirectDraw components, registers the ICD, and stages optional test tools.

### Build Windows 98 SE components

```sh
source src_win98/owenv.sh
./src_win98/build.sh
```

The output files, including a DOS-mode package-staging `install.bat`, are placed in `dist_win98/`. The optional Mesa ICD and Nine/Wine9x runtime bundles use scripts under `build/`.

## Installation & Usage

The steps below assume you are installing from a downloaded ZIP on the Windows XP machine. Download the full release ZIP for the XP edition you have, copy it to the guest, and extract it to a simple directory such as `C:\nvx_driver`. Do not install the XP x64 package on native XP x86 or vice versa. If you built the package from source, use the assembled `dist_full/` (XP x64) or `dist32/` (native XP x86) folder; `src_driver/` by itself is source code, not a complete graphics-runtime package.

The full release package includes the miniport, display driver, firmware, INF, OpenGL ICD, and DirectX runtime components. A driver-only ZIP made from miniport/display build outputs can install the display driver, but does not include Mesa OpenGL or WineD3D/Gallium Nine DirectX components; use the full package when you want 3D acceleration.

### Windows XP x64

1. Extract the XP x64 full ZIP on the guest, for example to `C:\nvx_driver`.
2. Open the extracted folder and run `install.bat` as an Administrator. The package installer backs up replaced files, copies the x64 miniport and display driver, installs the x64 and WoW64 OpenGL/DirectX components, and stages the INF and diagnostic tools.
3. Open **Device Manager** (`devmgmt.msc`). Under **Display adapters** (or **Other devices** if the card is not yet bound), select the NVIDIA adapter and choose **Update Driver** -> **Install from a list or specific location** -> **Don't search** -> **Have Disk...**. Browse to `C:\nvx_driver\nvx.inf`, select the matching NVIDIA entry, and accept the driver warning if shown.
4. Reboot Windows XP.

On XP x64, x64 user-mode DLLs install in `System32`; 32-bit WoW64 DLLs install in `SysWOW64`. The installer selects Nine globally for 32-bit D3D9 applications. An executable-name value under `HKLM\Software\D9Switcher` overrides that default (for example, `wine` selects WineD3D). The x86 package includes Wine9x switchers, the shared runtime, and `mesa99.dll`; x64 applications continue using the separate WineD3D runtime.

### Windows XP x86

This applies only to a native 32-bit Windows XP installation, not 32-bit apps running under WoW64 on XP x64.

1. Extract the native XP x86 full ZIP on the guest, for example to `C:\nvx_driver`.
2. Run its `install.bat` as an Administrator. It checks that this is native x86 XP, backs up replaced files, installs the 32-bit miniport, display driver, OpenGL ICD, Gallium Nine D3D9 and WineD3D D3D8/DirectDraw components, and stages the INF and tests.
3. In **Device Manager**, use **Display adapters** (or **Other devices**) -> **Update Driver** -> **Install from a list or specific location** -> **Don't search** -> **Have Disk...** and choose `C:\nvx_driver\nvx.inf`. Select the NVIDIA entry and accept the warning if shown.
4. Reboot Windows XP.

### Driver-only ZIP

If you have only the miniport/display-driver ZIP from a `src_driver` build, extract it on XP and use Device Manager -> **Update Driver** -> **Have Disk...** with the included `nvx.inf`. That package does not install the Mesa ICD or DirectX translation DLLs, so it is suitable for binding/updating the display driver but does not by itself provide the full accelerated OpenGL/DirectX stack. For full 3D support, use the matching full release ZIP or build and assemble `dist_full/` / `dist32/` as described above.

After reboot, verify the OpenGL renderer with the included test tools. `GDI Generic` means the application fell back to software OpenGL. Successful installation does not prove that every OpenGL or Direct3D workload is supported; 3D performance and compatibility remain under development. Back up the XP installation before installing because the full package replaces system DirectX runtime DLLs.

Build and test instructions are in [test/README.md](test/README.md). Local VM automation is stored under ignored `vm/`; they are not needed for a normal installation from a release ZIP.

### Windows 98 SE

Use the single-monitor package in `dist_win98/`. To stage it from real-mode DOS, boot to **Command prompt only**, change to the extracted package directory, and run `install.bat`. It copies the package to `C:\DRIVERS\NVX` without changing the active Windows installation. Restart Windows, open Device Manager, update the display adapter, and use **Have Disk** to select `C:\DRIVERS\NVX\nvx.inf`; reboot when prompted. DOS staging does not perform the PnP/registry binding. `attach_sec.exe` is for secondary-head experiments outside the validated single-monitor setup. See [src_win98/README.md](src_win98/README.md).

---

## Repository Structure

```
├── README.md             # Project overview, architecture, and build instructions
├── AGENTS.md             # Contributor workflow and confirmed hardware findings
├── package.sh            # Builds and assembles the three release packages
├── build/                 # Source build scripts and build configuration
├── dist_full/            # XP x64 package staging files
├── dist32/               # Native XP x86 package staging files
├── dist_win98/           # Windows 98 SE package staging files
├── src_driver/           # XP XDDM miniport and OpenRM/NVKMS integration
├── src_disp/             # XP GDI display DDI builds
├── src_win98/            # Experimental Win98 VxD and DIB driver
├── submodules/
│   ├── open-gpu-kernel-modules/ # NVIDIA OpenRM upstream source
│   ├── x64/mesa/          # Mesa source used for XP x64/x86 ICD builds
│   ├── x64/wine/          # Wine source used for XP x64 WineD3D
│   ├── mesa9x/            # Mesa 25 and Gallium Nine source
│   └── wine9x/            # Wine9x switcher and runtime source
├── patches/               # Project patch series kept outside submodules
├── test/                  # Test cases and test infrastructure
├── vm/                    # Ignored local VM images, runners, logs, and automation
└── notes/                 # Current handoff and engineering records
```

---

## Credits & Acknowledgments

- **NVIDIA Corporation** for the RTX 3070 (GA104) hardware used for validation, GSP-RM and SEC2 microcode, and the [NVIDIA Open GPU Kernel Modules](https://github.com/NVIDIA/open-gpu-kernel-modules).
- **The Linux Nouveau DRM Team** for extensive documentation and public reference implementations of GSP initialization and sequencer logic.
- **Michal Necasek & Jmh (WINVBE Project)** for the open-source 16-bit DIB Engine Windows 98 display driver framework.
- **nullmoth ([nvidia-macos-driver](https://github.com/nullmoth/nvidia-macos-driver))** for community reverse-engineering notes on modern NVIDIA GPU architectures.
- **JHRobotics** for wine9x and mesa9x ports.
- **GPT and Gemini** artificial intelligence models for paired programming, kernel shim engineering, and continuous debugging assistance.
- **ReactOS** for XDDM implementation reference.

---

## License & Firmware Notice

MIT license. NVIDIA GSP-RM and SEC2 firmware components remain the intellectual property of NVIDIA Corporation and are subject to NVIDIA's licensing terms. Review [notes/FIRMWARE_PROVENANCE.md](notes/FIRMWARE_PROVENANCE.md) before redistributing.
