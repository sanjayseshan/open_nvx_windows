# Windows NT 3.1 VBE display driver

This target builds the native NT 3.1 VBE miniport (`WINVBE.SYS`) and NT3X
CSRSS display driver (`WINVBE.DLL`) from ages2001/WINVBE 1.3. It is a
firmware VBE/framebuffer path; it does not use the NVX OpenRM miniport, XDDM
DDI, or GPU acceleration. The miniport source uses the NT3.1 VideoPort API
and the included import checker rejects imports absent from NT 3.1.

The source is pinned to commit
`aca0a2c602f393c73e80c328ceea1a1f67ceda41` and is included in `dist_nt31`
with its GPL-3.0 license and x86 emulator license. Optional OpenGL and
WINVBECF binaries are excluded; the OEM setup INF installs only the driver
pair.

Build and stage:

```sh
make -C src_nt31 clean all
make -C src_nt31 dist
./package.sh nt31 --skip-build
```

On NT 3.1, use Windows NT Setup → Options → Change System Settings → Display
→ Other and select the `dist_nt31` directory. Choose a VBE mode and restart.
The target requires a usable VBE BIOS interface. It has been built and its
miniport imports were checked on the host; it has not yet been boot-tested on
this project's VM or a physical GPU.

## NVX OpenRM port status

`make -C src_driver openrm-nt31-nvx-driver OPENRM_NT31_NVX_OUT="$PWD/src_nt31/build/nvx/openrm"`
builds an experimental x86 NVX miniport PE with OpenRM/NVKMS objects linked
into it. `make -C src_nt31 dist-nvx` stages a separate `dist_nt31/NVX` install
folder with that miniport and the WINVBE NT3X CSRSS display DDI. Runtime
defers OpenRM attach until the first mode query, when the DDI has used VBE to
identify the NVIDIA function that owns scanout. The miniport then reads the
existing PCI BAR bases, maps BAR0, enables memory and bus-master decode, binds
the NT 3.1 OS shims, and attempts the upstream RM attach. It does not rewrite
or resize BARs. Turing and Ampere GSP firmware is packaged as separate files
and loaded from System32 at runtime, keeping the miniport PE near 10 MiB so
NT 3.1 can load it. VBE remains the scanout fallback if RM attach fails. The WINVBE DDI
selects the initial VBE mode through the standard
`IOCTL_VIDEO_SET_CURRENT_MODE` request, without requiring WDDM/XDDM display
callbacks unavailable on NT 3.1. It advertises
supported VBE 8/15/16/24/32-bpp linear modes and sends
8-bpp palette updates through VBE 4F09h. To install the shim target, select
`dist_nt31/NVX` in NT Setup's Display → Other dialog.

The full x86 OpenRM manifest and NVKMS sources compile and link into this PE.
The build applies the NT 3.1 PE flags and nonpaged section attributes, then
checks every import against the NT 3.1 kernel, HAL, and VideoPort export lists.
Import auditing proves image construction and import-name compatibility only;
the OpenRM runtime attach is experimental and requires NT 3.1 VFIO validation.
The NVX folder remains separate from the default `dist_nt31` WINVBE package.

Runtime risks remain: the BIOS must provide a VBE 2.0+ linear framebuffer
with a 32-bit physical base that NT 3.1 can map. The miniport scans NVIDIA
display functions, then matches the BIOS-reported LFB base against their
read-only BAR1 values to select the adapter driving scanout. It follows the
WINVBE NT3X resource contract and does not resize or rewrite NVIDIA PCI BARs.
NT 3.1's low-memory mapping behavior, VideoPort callback ABI, mode negotiation,
OpenRM attach, and scanout remain experimental. Non-VBE acceleration is not
enabled by this target.
