# NVX: Open source NVIDIA Drivers for Windows

This project develops modern NVIDIA display drivers for Windows XP and Windows 98 SE based on NVIDIA OpenRM 620 and upstream NVKMS behavior, with shared code intended for Turing, Ampere, and Ada Lovelace.

### Driver version and XP packages

Current NVX XP driver version: **620.85.02.604** based on NVIDIA Open GPU Kernel Modules **620.85.02**.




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
      <th colspan="2">Blackwell (RTX 50xx)</th>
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
            <th>2D</th>
      <th>3D</th>
    </tr>
  </thead>
  <tbody>
      <tr>
      <td><strong>Windows NT 3.xx</strong></td>
      <td>NT 3.xx</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td align="center">🟨</td>
      <td align="center">🟥</td>
      <td>early stages</td>
    </tr>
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
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td align="center">🟨</td>
      <td>might work</td>
    </tr>
        <tr>
      <td><strong>Windows NT 4.0</strong></td>
      <td>NT4</td>
          <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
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
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>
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
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>      <td></td>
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
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>      <td></td>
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
<td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>      <td></td>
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
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>      <td></td>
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
      <td align="center">🟩</td>
      <td align="center">🟩</td>
      <td align="center">🟩</td>      <td></td>
    </tr>
    <tr>
      <td><strong>Windows Vista x64</strong></td>
      <td>WDDM 1.0</td>
           <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td> 
            <td>backported drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows Vista x86</strong></td>
      <td>WDDM 1.0</td>
       <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>      <td></td>
    </tr>
    <tr>
      <td><strong>Windows 7 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>      <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 7 x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>
      <td align="center">🟥</td>
      <td align="center">🟩</td>      <td></td>
    </tr>
        <tr>
      <td><strong>Windows 8(.1) x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>      <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 8(.1) x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>      <td></td>
    </tr>
        <tr>
      <td><strong>Windows 10 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>     <td>official drivers exist</td>
    </tr>
    <tr>
      <td><strong>Windows 10 x86</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>       <td></td>
    </tr>
        <tr>
      <td><strong>Windows 11 x64</strong></td>
      <td>WDDM 1.0</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>
      <td align="center">🟥</td>
      <td align="center">🟢</td>      <td>official drivers exist, might work from upgrades (unofficial)</td>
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
    <li>Nvidia RTX 3070 (XP x64, XP x86, 98SE, NT4, 7 x64, Vista x86), RTX 1660 (XP x64), RTX 3080 (XP x86, XP x64, 98SE)</li>
  </ul>
</blockquote>

XDDM and WDDM drivers feature full multi-monitor support with high resolution (HD/QHD/4k) and high refresh rates over display port. 9x drivers support full resolutions at 60Hz, but single monitor only. NT4 and WDDM ports remain early-stage work. No 2D (GDI) acceleration is a limiation in WDDM 1.0.

This driver provides OpenGL 4.6 (4.3 in fallback) and Direct3D 8 and 9(EX) in all OSes.

Note: you need to disable driver signature enforcement (or enable test signing ) for Vista+

## Architectural Comparison

Describes the 620.85.02 driver line. All accelerated targets share one 3D stack: WineD3D (Direct3D) over the Mesa WGL ICD, which renders through Zink on NVK, with nvc0 as fallback. See [ARCHITECTURE.md](ARCHITECTURE.md) for diagrams. Only the RTX 3070 has been tested on this line.

| Feature | XDDM | WDDM 1.0 | NT4 | 9x |
| :--- | :--- | :--- | :--- | :--- |
| **Driver Architecture** | Windows 2000/XP Display Driver Model (XDDM) | Windows Vista+ Display Driver Model (WDDM 1.0) | Windows NT 4.0 XDDM with compatibility shim | Hybrid Ring 0 VxD + 16-bit GDI display driver |
| **Kernel Component** | `nvxmp.sys` (64-bit or 32-bit) | `nvx_wddm64.sys` / `nvx_wddm32.sys` | `nvxmp.sys` (32-bit, subsystem 4.0) + `nvx_nt4_shim.o` | `nvx.vxd` (32-bit LE VxD) + `nvxrm.dll` |
| **Display / UMD Component** | `nvxdisp.dll` / `nvxdisp32.dll` (WoW64) | `nvx_umd64.dll` / `nvx_umd32.dll` | `nvxdisp.dll` (32-bit, `RCDATA` OEM block) | `nvx.drv` (16-bit GDI display driver) |
| **2D Acceleration** | GDI scanout + GPU-backed 2D/blit path | No GDI acceleration (WDDM 1.0 limitation) | GDI scanout + shadow copy | GPU-backed 32bpp GDI solid fills/blits via VxD/OpenRM |
| **3D Stack** | WineD3D + Mesa WGL ICD (Zink + NVK) | D3D9 UMD over a private WineD3D + Mesa WGL ICD (Zink + NVK) | WineD3D (`wine9x`) + Mesa WGL ICD (Zink + NVK, no SSE) | WineD3D (`wine9x`) + Mesa WGL ICD (Zink + NVK) |
| **Hardware Bootstrap** | OpenRM 620.85.02 + NVKMS | Same, hosted inside the WDDM KMD | OpenRM 620.85.02 + NVKMS (QPC-calibrated NT4 shim) | OpenRM 620.85.02 + NVKMS in `nvx.vxd` |
| **Multi-Monitor** | XP DualView / multi-head NVKMS scanout | WDDM VidPN, two heads | Single monitor | Single monitor |
| **Tested Resolutions** | Up to 2560×1440 @ 32bpp | 2560×1440 @ 32bpp | 2560×1440 @ 32bpp | 2560×1440 @ 32bpp |

On single-CPU machines (always the case on Win9x) the Mesa ICD synchronizes OpenGL buffer maps to avoid corrupted geometry. The underlying bug is not identified. Set `force_gl_map_buffer_synchronized` to override. Verified with 3DMark03 on Windows 98; single-CPU runs on XP x86 (3DMark03 game tests) and NT4 (3D test suite) showed no corruption.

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

The XP miniport uses the 620 GA10x GSP firmware in
`dist_full/gsp_ga10x.bin`. Run `./tools/extract_nvidia_firmware.sh` to
verify/extract the matching 620 Turing payload into `dist_full/gsp_tu10x.bin`.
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
│   ├── mesa/              # Mesa fork (sanjayseshan/mesa nvx/25.2-620abi): WGL ICD + NVK for all OSes (build/build_mesa.sh)
│   ├── wine/              # Wine 1.7.55 fork (sanjayseshan/wine nvx/1.7.55): WineD3D for XP x64 and wine9x runtime for XP x86/NT4/Win98 (build/build_wine.sh)
├── patches/               # Project patch series kept outside submodules
├── test/                  # Test cases and test infrastructure
├── vm/                    # Ignored local VM images, runners, logs, and automation
└── notes/                 # Current handoff and engineering records
```

---

## Known issues

* GDI is only *mostly* accelerated, and not accelerated at all in WDDM. 
* Some titlebar icons corruption in themed windows in XP 
* dxdiag will not show info intentionally, since MS directX binaries are replaced with Mesa3d ones
* Not all DP refresh rates may show due to DP version
* Some performance loss in 3d apps due to software translation overheads 
* MS-DOS prompts may not work in Win 9x
* WDDM basic and classic themes may be slow compared to xp. Aero is faster.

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
