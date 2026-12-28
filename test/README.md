# Tests and Test Infrastructure

This directory contains test cases and test infrastructure for the NVIDIA XDDM and VxD display drivers. Reusable source build scripts live in `build/`; machine-specific VM launchers, guest automation, and local 3DMark helpers live under ignored `vm/`.

## Host Checks and VM Integration

### Test infrastructure
Executes all host unit tests and builds both 64-bit and 32-bit drivers in one step:
- Driver host unit tests (`src_driver/tests/`): MMU, display timing, sequencer, RPC, firmware, GSP mock, VBE, OpenRM HAL shim, VBIOS BIT/Falcon parser.
- Miniport build: `nvxmp.sys` (64-bit).
- Display driver build: `nvxdisp.dll` (64-bit).
- VxD driver build: `nvx.vxd` (32-bit).

```bash
./vm/run_all_tests.sh
```

### VM integration checks
Performs end-to-end integration testing:
- Runs host unit tests and compiles production driver binaries.
- With `NVX_BUILD_MESA_ICD=1`, builds both x64 and x86 Mesa WGL ICDs and
  places the x86 ICD in XP x64 `SysWOW64` for WOW64 applications. The XP x64
  display driver remains the native x64 driver.
- Synchronizes drivers to the offline local XP disk image under `vm/disks/` without root permissions.
- Launches the VM session and parses hardware verification logs.

```bash
./vm/test_full_driver.sh
```

Building the Mesa ICDs requires both x86 and x64 MinGW C/C++ cross compilers.
The x86 ICD is registered in the WOW64 OpenGLDrivers view as `nvxogl32.dll`;
the x64 ICD remains `nvxogl64.dll` in the native view.

For a short hardware 3D pass, run the same suite in rapid mode. It keeps the
host checks and package audit, then boots XP and runs the bounded C797 clear
and full-size clear matrix. This mode intentionally skips the OpenGL cube
comparison and writes `[MESA_GPU_CUBE_RESULT] SKIPPED reason=rapid_3d_mode` to
the guest log. Run the command without `NVX_RAPID_3D=1` to run the cube tests:

```bash
NVX_RAPID_3D=1 NVX_AUTO_RETRY=1 NVX_GR_CHANNEL_PROBE=1 \
NVX_GR_PROMOTE_PROBE=1 NVX_GR_SUBMISSION_PROBE=1 ./vm/test_full_driver.sh
```

The guest test reports Kayfabe-inspired workload gates independently:
resource allocation/release, upload/download round trip, batch and relocation
validation, rejection of malformed packets, native submission/fence/readback
at both 64x16 and 632x453 extents, a four-color translated-clear matrix, and
four native full-size color cases sampled at the origin, center, and far corner.
Require `[NVX_3D_RAPID_RESULT] PASS`; for more detail,
inspect the `[NVX_3D_STAGE]` lines in the generated `vm/test_logs` file. These
tests exercise the existing NVX boundary and fixed C797 clear profile; they do
not test a native Gallium Nouveau screen or arbitrary NVC0 batches.

### Experimental XP Microsoft-runtime D3D9 HAL probe

The opt-in XDDM bundle includes Windows 2000 x86, Windows XP x86, and Windows
XP x64 `halprobe.exe` binaries. The Windows 2000 DDI uses kernel process-ID
and wait services instead of the XP-only Eng variants; its shared worker and
Mesa runtime still need guest validation. Stage the bundle and use
`vm/install_xp_d3d9_experimental.sh` for the target image. The helper installs
the matching DDI. Windows 2000/XP x86 uses the D9Switcher wrapper and a
per-application `system` override; native XP x64 loads an app-local copy of the
preserved Microsoft runtime because its system D3D9 entry point is WineD3D.
Reboot and start the interactive Nine worker before launching the probe.
The probe requires `msd3d9.dll`, reports display modes, HAL `CheckDeviceType`,
and caps for every enumerated adapter, then requests a HAL device, checks
fixed-function render-state calls, and runs clear, draw, and present calls.
Its `XDDM-D3D9` output goes to COM1. A complete pass still
needs a guest run; the host build only checks that the binaries compile.

```sh
src_disp/xddm_d3d9/stage_xp_d3d9_experimental.sh
```

### Optional 3DMark05 game-test run

The XP image contains 3DMark05 under `Program Files (x86)`. Set
`NVX_RUN_3DMARK=1` when invoking `test_full_driver.sh` to attempt the game's
tests after the x64 smoke test, using `-gtall -nosysteminfo`. The autoretry
runner allows 20 minutes by default and disables its normal 180-second desktop
cutoff in this mode; override the limit with `NVX_TEST_TIMEOUT` if needed.
Startup, 3DMark exit, and suite completion are also written to COM1 so the host
can monitor the run live. The guest writes `C:\\3dmark05.log`, collected as a
separate artifact. A zero exit code alone does not prove the game tests ran;
confirm the log contains actual test progress and GPU submissions.

```sh
NVX_RUN_3DMARK=1 NVX_AUTO_RETRY=1 NVX_BUILD_MESA_ICD=1 ./vm/test_full_driver.sh
```

### 3. `run_vfio_xp_autoretry.sh`
Monitors and auto-retries Windows XP x64 VM bringup with VFIO passthrough until guest driver activity appears in the serial log. It launches `run_vfio_vm.sh` for every attempt, so it uses the same Logitech evdev input devices, passthrough devices, and QEMU settings as a direct run. Set `NVX_GPU_BDF` and optionally `NVX_GPU_AUDIO_BDF` to select the passed-through card; both default to `0000:01:00.0/.1`. Set `MAX_RETRIES` and `BOOT_TIMEOUT` to adjust retry behavior. When run through `test_full_driver.sh`, set `NVX_AUTO_RETRY=1` to enable this path.

```bash
./vm/run_vfio_xp_autoretry.sh
```

### 4. `run_vfio_win98_autoretry.sh`
Monitors and auto-retries Windows 98 SE VM bringup with RTX 3070 VFIO passthrough until Ring 0 VxD and DIB engine initialization is confirmed via the serial log.

```bash
./vm/run_vfio_win98_autoretry.sh
```

For a one-shot 3DMark03 launch with the runner acting as a Win32 debugger,
install the test runner while the image is offline:

```sh
NVX_WIN98_3DMARK03_ONCE=1 NVX_WIN98_DEBUG_3DMARK03=1 \
  ./vm/install_win98_graphics_tests.sh
NVX_AUTO_RETRY=1 ./vm/run_vfio_win98_autoretry.sh
```

To exercise the experimental Direct3D HAL through the preserved Microsoft
runtime, build the opt-in DDI and deploy it to the Win98 image first:

```sh
source src_win98/owenv.sh && WIN98_D3D9_HAL=1 src_win98/build.sh
./vm/update_win98_driver.sh
```

The updater installs `nvxdd9.dll` alongside the Nine runtime. Then install the
one-shot probe while the guest disk is offline. It refuses to proceed unless
both `C:\WINDOWS\SYSTEM\nvxdd9.dll` and the preserved
`C:\WINDOWS\SYSTEM\msd3d9.dll` are present, and the guest DDI and display
driver match the current build byte-for-byte:

```sh
NVX_WIN98_MS_D3D9_ONCE=1 ./vm/install_win98_graphics_tests.sh
NVX_AUTO_RETRY=1 ./vm/run_vfio_win98_autoretry.sh
```

This routes only `halprobe.exe` to D9Switcher's `system` backend. The regular
`d3d9_scene.exe` test keeps the default WineD3D route. The probe reports each
adapter's display mode, HAL format check, caps, device creation, clear, draw,
and present results; it must not be counted
as a passing HAL test unless the Win98 serial log or `runner.log` shows the
Microsoft runtime route and the complete frame sequence.

The debug runner uses Win98's debug-event APIs and writes exception code,
address, access type/address, thread registers, stack bytes, faulting bytes,
and loaded module bases to COM1. It forwards first-chance exceptions to the
application and leaves the normal Win98 error handling in place. This does
not require a DOS prompt or a debugger installed in the guest.

### 5. `reset_test_gpu.sh`
Python script for resetting an isolated VFIO GPU hierarchy. It uses the same `NVX_GPU_BDF` and `NVX_GPU_AUDIO_BDF` selectors as the VM launchers; set `NVX_GPU_EXPECTED_ID=` to disable the default RTX 3070 device-ID check when selecting another NVIDIA GPU.

```bash
sudo ./vm/reset_test_gpu.sh
# Or read-only verification:
./vm/reset_test_gpu.sh --check
```

### 6. VM Launchers (VFIO Passthrough)
- `run_vfio_vm.sh`: Launches Windows XP x64 VM with a selected VFIO GPU and the Logitech keyboard/mouse selected by `NVX_LOGITECH_KBD` and `NVX_LOGITECH_MOUSE` (defaulting to the USB receiver event devices under `/dev/input/by-id/`).
- `run_vfio_vm_xp32.sh`: Launches native Windows XP x86 with a selected VFIO GPU.
- `run_vfio_vm_win98.sh`: Launches Windows 98 SE with a selected VFIO GPU.

### 7. Disk Image Updaters
- `vm/update_disk_driver_user.sh`: Rootless disk updater for `vm/disks/winxp_x64_new.qcow2` using `guestmount`.
- `vm/update_disk_driver.sh`: Root disk updater for the XP x64 image using NBD.
- `vm/update_win98_driver.sh`: Deploys VxD, display drivers, and INI configuration to `vm/disks/win98_small.img` using `guestfish`.
- `update_xp_driver.sh`: Copies built XP drivers to a mounted Windows XP partition.

### 8. Host GPU / VFIO Management
- `setup-vfio.sh`: Configures modprobe and modules for VFIO isolation. Set `NVX_GPU_PCI_ID` and optional `NVX_GPU_AUDIO_PCI_ID` to select another card; `NVX_GPU_BDF` and `NVX_GPU_AUDIO_BDF` select functions for the status command.
- `switch-gpu.sh`: Switches between host display and VFIO passthrough.
- `dynamic_vfio_switch.sh`: Dynamically binds/unbinds RTX 3070 between host drivers and `vfio-pci`.
- `capture_vbios.sh`: Dumps a selected NVIDIA GPU's VBIOS ROM from its PCI sysfs node.

### 9. Emulated QEMU Runners (No VFIO / Cirrus)
- `run_test_vm.sh`: Launches basic QEMU VM for Windows XP.
- `run_test_vm_win98.sh`: Launches basic QEMU VM for Windows 98 SE.
