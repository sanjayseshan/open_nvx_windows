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

`make -C src_driver openrm-nt31-nvx-driver` is a diagnostic build, not a
release artifact. It applies the NT 3.1 miniport initialization structure,
direct PCI configuration and range discovery, and target-specific timing,
current-IRQL, write-buffer, and interlocked shims. It replaces the stock NT4
shim object with an NT3.1 build variant. The PE links, but the NT 3.1 import
audit still rejects it: remaining imports include NT4/XP pool, MDL,
synchronization, process, timer, and file services. The x86 PCR IRQL read and
TSC-based timing helpers also remain unvalidated on an NT 3.1 boot. Until the
remaining services are ported or removed and the driver is boot-tested,
`dist_nt31` contains only the WINVBE VBE/framebuffer pair.
