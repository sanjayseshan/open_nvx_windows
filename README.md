# NVX: Open source NVIDIA Drivers for Windows

This project develops modern NVIDIA display drivers for Windows XP and Windows 98 SE based on NVIDIA OpenRM 535 and upstream NVKMS behavior, with shared code intended for Turing, Ampere, and Ada Lovelace.

### Driver version and XP packages

Current NVX XP driver version: **535.113.01.515** based on NVIDIA Open GPU Kernel Modules **535.113.01**.




### Target Compatibility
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
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td>might work</td>
    </tr>
        <tr>
      <td><strong>Windows NT 4.0</strong></td>
      <td>NT4</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td></td>
    </tr>
    <tr>
      <td><strong>Windows 98 (SE)</strong></td>
      <td>9x</td>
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
      <td><strong>Windows ME</strong></td>
      <td>9x</td>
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
      <td><strong>Windows 2000</strong></td>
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
      <td><strong>Windows XP x64</strong></td>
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
      <td><strong>Windows XP x86</strong></td>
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
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>backported drivers exist, no aero with XDDM</td>
    </tr>
    <tr>
      <td><strong>Windows Vista x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>no aero with XDDM</td>
    </tr>
    <tr>
      <td><strong>Windows 7 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 7 x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td></td>
    </tr>
        <tr>
      <td><strong>Windows 8(.1) x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 8(.1) x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td></td>
    </tr>
        <tr>
      <td><strong>Windows 10 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 10 x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td></td>
    </tr>
        <tr>
      <td><strong>Windows 11 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟥</td>
      <td>official drivers exist, might work from upgrades (unofficial)</td>
    </tr>
  </tbody>
</table>

<h4>Legend</h4>
<ul>
  <li>🟩 <strong>Full support</strong></li>
  <li>🟢 <strong>Compatibility mode</strong></li>
  <li>🟨 <strong>Experimental</strong></li>
  <li>🟥 <strong>No support</strong></li>
</ul>

<blockquote>
  <p><strong>Note:</strong> Only the following have been tested, other support is assumed:</p>
  <ul>
    <li>Nvidia RTX 3070 (XP x64, XP x86, 98SE, NT4, 7 x64), RTX 1660 (XP x64)</li>
  </ul>
</blockquote>

XDDM and WDDM drivers feature full multi-monitor support with high resolution (HD/QHD/4k) and high refresh rates over display port. 9x drivers support full resolutions at 60Hz, but single monitor only. NT4 and WDDM ports remain early-stage work. 

Note: you need to disable driver signature enforcement (or enable test signing ) for Vista+

## Architectural Comparison

| Feature | XDDM | WDDM 1.0  | NT4 | 9x |
| :--- | :--- | :--- | :--- | :--- |
| **Driver Architecture** | Windows 2000/XP Display Driver Model (XDDM) | Windows Vista+ Display Driver Model (WDDM 1.0) | Windows NT 4.0 Driver | Hybrid Ring 0 VxD + 16-bit GDI Display Driver |
| **Kernel Component** | `nvxmp.sys` (64-bit) / `nvxmp32.sys` (32-bit) | `nvx_wddm64.sys` / `nvx_wddm32.sys` | `nvxmp.sys` (32-bit, subsystem 4.0) + `nvx_nt4_shim.o` | `nvx.vxd` (32-bit LE VxD) + `nvxrm.dll` |
| **Display / UMD Component** | `nvxdisp.dll` (64-bit) / `nvxdisp32.dll` (32-bit) | `nvx_umd64.dll` / `nvx_umd32.dll` | `nvxdisp.dll` (32-bit, `RCDATA` OEM block) | `nvx.drv` (16-bit GDI display driver) |
| **2D Acceleration Engine** | GDI scanout + GPU-backed 2D/blit path | Early-stage WDDM KMD/UMD; 2D/DWM WIP | GDI scanout + shadow-copy; post-Nine GDI clip issue open | GPU-backed 32bpp GDI solid fills/blits via VxD/OpenRM |
| **3D Acceleration Engine** | Mesa WGL ICD + Gallium Nine D3D9 + WineD3D (3DMark05 verified on RTX 3070; GTX 1660 XP x64 suite PASS) | Early-stage `nvx_umd` + `wddm_nine_winsys.c` | Mesa WGL ICD (`-Dsse2=false`) + Gallium Nine D3D9 (gears/cube/Nine PASS on RTX 3070) | Mesa WGL ICD + Gallium Nine D3D9 + Wine9x DDraw (3DMark03 verified on RTX 3070) |
| **Hardware Bootstrap** | OpenRM 535 + NVKMS | OpenRM WDDM shim (early-stage) | OpenRM 535 + NVKMS (QPC-calibrated NT4 shim) | OpenRM 535 (`nvxrm.dll`) |
| **Multi-Monitor Method** | XP DualView / multi-head NVKMS scanout | WDDM VidPN (early-stage) | Single-monitor | Single-monitor |
| **Tested Resolutions** | Up to 2560×1440 @ 32bpp (multi-mode NVKMS modepool) | 2560×1440 @ 32bpp | 2560×1440 @ 32bpp | 2560×1440 @ 32bpp |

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


### Build packages (`package.sh` and `releases.sh`)

Build all OS/arch release ZIPs (XP x64, XP x86, Win98 SE, NT 4.0, Vista+ WDDM x64/x86) into `release_packages/`:

```sh
JOBS=8 ./package.sh
```

To prune which targets are built, pass target names (or `--targets=...`):

```sh
./package.sh xp              # XP x64 + x86
./package.sh nt4             # Windows NT 4.0 (miniport + DDI + OpenGL/Nine 3D)
./package.sh nt31           # Windows NT 3.1 (WINVBE plus experimental NVX shim package)
./package.sh 9x              # Windows 98 SE (OpenRM + Mesa ICD + Nine/DDraw)
./package.sh vista           # Windows Vista+ WDDM x64 + x86
./package.sh --with-installer xp-x64   # Also build universal .exe installer
```

To build the full GitHub release set in `release_packages/github/` (debug-free universal `.exe` installer, per-OS/arch debug ZIPs, 3D test suites ZIP, and `SHA256SUMS.txt`):

```sh
./releases.sh
```

Useful `releases.sh` flags: `--only-installer`, `--only-debug-zips`, `--only-tests`, `--skip-build`.
`SysWOW64`. Both installers set the 32-bit `HKLM\Software\D9Switcher` value
`global` to `nineforce`, so ordinary 32-bit D3D9 applications use Gallium Nine
without copying DLLs into each application folder. Existing executable-specific
switcher settings take precedence; application-local D3D9 DLLs also retain normal
Windows loader precedence. Native x64 Direct3D uses WineD3D; the packaged Gallium
Nine frontend is x86. D3D8 and DirectDraw use the packaged WineD3D backends.


## Installation & Usage

### Universal Installer (Recommended)

Run `NVX-Setup-Universal-v<VERSION>.exe` as Administrator on the target Windows machine. It auto-detects the OS and architecture (Windows 95/98/ME, NT 4.0, 2000/XP/2003 x86/x64, or Vista–11 WDDM x86/x64), installs or upgrades the driver and 3D stack globally, and automatically reboots when finished (since binding the display driver can blank the screen).

- Silent install with auto-reboot: `NVX-Setup-Universal-v<VERSION>.exe /S`
- Opt out of auto-reboot: pass `/NOREBOOT` (silent mode returns exit code `3010`)
- Vista+ WDDM: the installer checks Test Signing and prompts/runs `bcdedit /set testsigning on` if disabled.
- Uninstall: use **Add/Remove Programs** (`NVIDIA OpenRM Universal Driver`).

### Installing from ZIPs

Extract the matching OS/arch ZIP to a simple folder (for example `C:\nvx_driver`):

- **Windows XP x64 / x86**: Run `install.bat` as Administrator. If the adapter is not bound automatically, open **Device Manager** (`devmgmt.msc`) -> **Update Driver** -> **Have Disk...** -> `nvx.inf`, then reboot.
- **Windows NT 4.0**: Log on as Administrator, run `install.bat` (installs miniport, `nvxdisp.dll`, and `3d\` OpenGL/Nine), or use **Display Properties** -> **Have Disk** with `nvx_nt4.inf`, then reboot.
- **Windows 98 SE**: Boot to **Command prompt only**, run `install.bat` to stage to `C:\DRIVERS\NVX`, start Windows, and use **Device Manager** -> **Have Disk** -> `C:\DRIVERS\NVX\nvx.inf`, then reboot.
- **Windows Vista+ (WDDM)**: Enable Test Signing (`bcdedit /set testsigning on`), optionally import `nvx_test.cer`, and install `nvx_wddm.inf` via Device Manager -> **Have Disk**, then reboot.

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
│   ├── mesa/              # Mesa fork (sanjayseshan/mesa nvx/26.3): WGL ICD + NVK for all OSes (build/build_mesa.sh)
│   ├── wine/              # Wine 1.7.55 fork (sanjayseshan/wine nvx/1.7.55): WineD3D for XP x64 and wine9x runtime for XP x86/NT4/Win98 (build/build_wine.sh)
│   └── mesa9x/            # Mesa 25 and Gallium Nine source (legacy, Nine only)
├── patches/               # Project patch series kept outside submodules
├── test/                  # Test cases and test infrastructure
├── vm/                    # Ignored local VM images, runners, logs, and automation
└── notes/                 # Current handoff and engineering records
```

---

## Known issues

* GDI is only *mostly* accelerated, and not accelerated at all in WDDM. 
* GDI updates might cover 3d accelerated programs briefly. (XDDM display DDI: uploads are now limited to the drawn rectangle and to runs of changed pixels, and every GDI drawing call is hooked, so GDI no longer rewrites whole scanlines across OpenGL windows. Not yet validated on hardware.)
* Some titlebar icons corruption in themed windows in XP 
* dxdiag will not show info intentionally, since MS directX binaries are replaced with Mesa3d ones
* Low color modes may not be avaliable
* Not all DP refresh rates may show due to DP version
* Some performance loss in 3d apps due to software translation overheads 
* MS-DOS prompts may not work in Win 9x
* Aero perforance slower than official drivers

---
## Credits & Acknowledgments

- **NVIDIA Corporation** for the RTX 3070 (GA104) hardware used for validation, GSP-RM and SEC2 microcode, and the [NVIDIA Open GPU Kernel Modules](https://github.com/NVIDIA/open-gpu-kernel-modules).
- **The Linux Nouveau DRM Team** for extensive documentation and public reference implementations of GSP initialization and sequencer logic.
- **Michal Necasek & Jmh (WINVBE Project)** for the open-source 16-bit DIB Engine Windows 98 display driver framework.
- **nullmoth ([nvidia-macos-driver](https://github.com/nullmoth/nvidia-macos-driver))** for community reverse-engineering notes on modern NVIDIA GPU architectures.
- **JHRobotics** for wine9x and mesa9x ports.
- **ages2001** for nt4 display vbe drivers.
- **GPT, Claude, and Gemini** artificial intelligence models for paired programming, kernel shim engineering, and continuous debugging assistance.
- **ReactOS** for XDDM implementation reference.

---

## License & Firmware Notice

MIT license. NVIDIA GSP-RM and SEC2 firmware components remain the intellectual property of NVIDIA Corporation and are subject to NVIDIA's licensing terms. Review [notes/FIRMWARE_PROVENANCE.md](notes/FIRMWARE_PROVENANCE.md) before redistributing.
