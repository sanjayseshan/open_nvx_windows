Experimental XP / Windows 2000 D3D9 DDI bundle
==============================================

This bundle is separate from the normal NVX package and installer. It contains
the opt-in XDDM D3DHAL display DLLs and the 32-bit Mesa Nine worker.

Files
-----

display\win2000-x86\nvxdisp.dll  Windows 2000 x86 experimental D3D9 DDI
display\xp-x86\nvxdisp.dll       Windows XP x86 experimental D3D9 DDI
display\xp-x64\nvxdisp.dll       Windows XP x64 experimental D3D9 DDI
worker\nvx9worker.exe    32-bit interactive broker worker (Windows 2000 API floor)
worker\mesa99.dll       32-bit Mesa Nine runtime built for Windows 2000+
probe\win2000-x86\halprobe.exe  Windows 2000 x86 Microsoft-runtime probe
probe\xp-x86\halprobe.exe       Windows XP x86 Microsoft-runtime probe
probe\xp-x64\halprobe.exe       Windows XP x64 Microsoft-runtime probe

Offline guest installation
--------------------------

After building the bundle with `src_disp/xddm_d3d9/stage_xp_d3d9_experimental.sh`,
the repository helper installs the matching miniport, display DLL, worker, and
probe into a shut-down guest image. The experimental miniport maps a real
16 MiB offscreen local-memory heap after the largest advertised scanout mode;
the standard miniport and release package remain unchanged. The helper keeps
both current driver files with `.pre-d3d9-experimental` rollback names.

```sh
vm/install_xp_d3d9_experimental.sh xp-x86
vm/install_xp_d3d9_experimental.sh xp-x64
vm/install_xp_d3d9_experimental.sh win2000-x86 /path/to/win2000.qcow2
```

The XP commands use the repository's standard x86 and x64 images by default.
The Windows 2000 image path is required. The helper refuses to update an image
that QEMU has open. It places the worker and probe under
`C:\WINDOWS\NVX_D3D9_EXPERIMENTAL\` (or `C:\WINNT\...` on Windows 2000).

To queue a one-shot Microsoft-runtime probe at the next interactive logon,
run:

```sh
vm/install_xp_d3d9_probe_once.sh xp-x86
```

For an XP x86 VFIO run, the autoretry runner stops after the probe emits its
COM1 exit marker and saves the complete trace under `vm/test_logs/`:

```sh
NVX_AUTO_RETRY=1 MAX_RETRIES=5 BOOT_TIMEOUT=35 NVX_TEST_TIMEOUT=300 \
    vm/run_vfio_xp32_autoretry.sh
```

Pass `xp-x64` or `win2000-x86 /path/to/win2000.qcow2` for those guests. The
helper refuses an image open in QEMU and verifies that the installed DDI,
worker, and probe match the staged files. When the image has
`run_accel_test.bat`, it saves a `.pre-nvx-d3d9-probe-once` copy and prepends
a one-shot probe call so the worker and probe run before the existing startup
tests. Otherwise it creates a standalone All Users Startup command. The
probe command removes itself after the attempt. Guest-side status is written
to `C:\test_accel\nvx_d3d9_probe.log`, and the DDI/probe diagnostics are
written to COM1. The autoretry runner treats the probe's COM1 exit marker as
completion, so it can shut down before an unrelated startup graphics test
stalls.

Setup
-----

1. Use the offline helper above to install the matching experimental miniport
   and display driver, then reboot so the miniport maps the offscreen heap and
   win32k loads the experimental DDI.
3. After logging on, run
   `C:\WINDOWS\NVX_D3D9_EXPERIMENTAL\worker\run_xp_nine_worker.cmd` once in the interactive
   desktop session. Leave the worker running while using Direct3D.
4. On Windows 2000 and XP x86, the offline helper installs the matching
   D9Switcher wrapper, preserves the old system `d3d9.dll`, makes the Microsoft
   runtime available as `msd3d9.dll`, and sets
   `HKLM\Software\D9Switcher\halprobe.exe = system`. On XP x64, the native
   system `d3d9.dll` is not a D9Switcher wrapper, so the helper leaves it alone
   and places the preserved Microsoft runtime beside the native 64-bit probe
   as `probe\d3d9.dll`. The x64 probe verifies that the loaded module came
   from that directory. For a separate x86 application on XP x64, put its
   `system` override under `HKLM\Software\Wow6432Node\D9Switcher`.
5. Start that application while the worker is running. To run the included
   probe, run
   `C:\WINDOWS\NVX_D3D9_EXPERIMENTAL\probe\halprobe.exe`; it checks
   that `msd3d9.dll` loaded, creates a HAL device, checks its fixed-function
   render-state calls, and runs clear/draw/present.
   The probe writes its `XDDM-D3D9` results to COM1.

To roll back, boot the guest into recovery mode and restore
`nvxdisp.dll.pre-d3d9-experimental` to `nvxdisp.dll` in the same system
directory, then reboot.

The worker must be in the interactive user session because it creates a hidden
window and a Mesa Nine device. The XDDM display DDI runs in kernel space and
does not own an interactive user process, so the opt-in bundle starts the
worker from this user-session command instead of trying to launch it from a
DDI callback. It is not a Windows service. Run only one worker per adapter. If
it exits, start it again before launching a D3D application. Re-running the
launcher while the worker is already alive exits without registering a second
broker consumer. If the display DDI drops the worker/PDEV registration, the
worker detects that within about one second and exits, releasing the singleton
and broker session for a fresh launch. The queued one-shot probe clears the
previous worker log, waits up to 30 seconds for the `broker worker registered`
marker, and records a timeout before running the Microsoft-runtime probe if
registration never completes. A failed signal after a request is completed
does not discard that result: the worker publishes the completion sequence
first, and the waiting DDI polls the broker acknowledgement slot as well as
waiting on the event.

The staging script builds Gallium Nine with the Windows 2000 API floor into
this bundle and leaves the standard XP package untouched. That same DLL runs
on XP x86 and is used by the 32-bit worker under XP x64.

DDI trace output
---------------

The staged experimental display DLLs include a bounded D3D callback trace.
On x64, read `C:\WINDOWS\nvxdisp.log`; on x86, the staging build writes the
same events to COM1. Event values are hexadecimal and use the existing `NVXD`
diagnostic format. The DDI trace and `halprobe.exe` output share COM1 on x86;
capture the QEMU serial port to see both. `vm/run_test_vm_xp32.sh` sends it to
stdio, while `vm/run_vfio_vm_xp32.sh` writes it to `vm_serial.log`. The useful
stages are:

* `0xD304`: current PDEV bit depth, width, and height as reported to
  `DrvGetDirectDrawInfo`.
* `0xD305`: current PDEV red, green, and blue masks.
* `0xD306`: worker-ready state and the DirectDraw flags/caps at discovery.
  The D3D HAL is advertised independently of worker liveness because GDI can
  query `DrvGetDirectDrawInfo` before a logon worker starts.
* `0xD307`: final `DD_HALINFO` flags, advertised texture-format count, and
  DirectDraw caps after D3D HAL setup.
* `0xD312`: entry/return from `DrvEnableDirectDraw`, callback-table size and
  DirectDraw callback flags.
* `0xD313` / `0xD314`: D3D surface capability checks and the DirectDraw
  surface-create callback. Their absence with `0xD304`-`0xD307` present means
  GDI did not enter those callback paths.
* `0xD308` / `0xD309`: entry to the 3D-client or broker-open `DrvEscape`
  (escape code and buffer sizes), then the mapped miniport IOCTL, status, and
  returned byte count. An entry without its result means the DDI rejected the
  request before reaching `EngDeviceIoControl`.
* `0xD301`: `GetDriverInfo` GUID, output capacity, and process ID.
* `0xD302`: `GetDriverInfo2` magic, query type, and embedded capacity. This
  event is emitted only after the worker-ready gate succeeds.
* `0xD303`: successfully returned callback-table GUID, size, and supplied
  capacity. Its absence after `0xD301` points to an early discovery rejection.
* `0xD310` / `0xD311`: context runtime version and PID, then created context
  ID and target dimensions.
* `0xD320` / `0xD321`: `DrawPrimitives2` context, command length, and flags,
  then callback result and DP2 error offset.

Each trace group is capped, so a frame loop cannot fill the log with per-state
events. These records show runtime dispatch and callback results; they do not
prove that the displayed pixels reached the GPU or the monitor.

Limitations
-----------

These are experimental Windows 2000 x86 and Windows XP x86/x64 prototypes.
The Windows 2000 x86 DDI uses kernel exports for process identity and broker
event creation, signaling, and waits, avoiding XP-only Eng variants. The
shared worker and Mesa runtime have not yet been validated in a Windows 2000
guest. All variants support only the feature subset listed in
D3D9_MS_RUNTIME_PROTOTYPES.md. XP x86 has reached the Microsoft runtime in a
guest, but DirectDraw still suppresses the hardware HAL and no D3D device has
been created. Windows 2000 and XP x64 remain guest-unvalidated.

Current build checks (2026-12-24): the full experimental bundle builds for
Windows 2000 x86 and XP x86/x64; the staged probes pass their OS import-floor
audits, and the 32-bit worker passes the Windows 2000 import-floor audit. The
Win98 `nvxdd9.dll` helper also builds and passes its Win98 import-floor audit.
Earlier XP x86 probe results are superseded by the current logs below. The
current Microsoft-runtime probe finds two adapters and 17 X8R8G8B8 modes.
Windows 2000 x86 and XP x64 have not yet been guest-validated.

The experimental DirectDraw surface callback table includes checked
`Lock`/`Unlock` for bounded RGB system-memory surfaces, in addition to the
same-format SRCCOPY and color-fill BLTs. Rectangle locks return the address at
the requested origin after validating the full rectangle. The XP x86 probe
did not reach these callbacks because HAL device creation failed. The
primary-only framebuffer heap remains the only advertised video-memory
allocation; locking video-memory surfaces is still unsupported.

Latest XP x86 guest follow-up (2026-12-24): after the bounded same-format
system-memory BLT implementation, a primary-only linear heap over the mapped
scanout framebuffer was advertised. `xp_v2_20261224-085431.log` shows the
heap caused `DrvEnableDirectDraw` and D3D callback discovery to run. The
Microsoft runtime requests D3DCallbacks3 before the worker is registered;
discovery no longer depends on worker readiness, while context and draw
execution still does. `xp_v2_20261224-090634.log` confirms callback-table
return. The latest trace (`xp_v2_20261224-091051.log`) shows format, caps,
DDI-version, and query-count requests answered, but public DirectDraw still
reports `DDCAPS_NOHARDWARE` (`0x02000000`) and zero HAL surface caps, HAL checks
return `D3DERR_NOTAVAILABLE`, and device creation fails. The DDI2 handler
returns success for adapter-group, query-count, and deferred-AGP requests, and
`D3DCallbacks3` is returned; Lock/Unlock were not reached. The latest
`xp_v2_20261224-093345.log` run confirms `DDCORECAPS.ddsCaps` includes
`DDSCAPS_PRIMARYSURFACE`, and the primary-only heap rejects offscreen, texture,
Z, flip, overlay, and mipmap uses through the `VIDEOMEMORY.ddsCaps` exclusion
mask. DirectDraw still reports `DDCAPS_NOHARDWARE` with zero surface caps, so
the heap restriction alone did not resolve the gate. No D3D context or draw
has yet been reached through the Microsoft runtime. VelocityNT remains a
useful XP/2000
architectural comparison for building its DirectDraw resource contract before
broad 3D coverage. The opt-in x86/x64 builds and XP x86 import-floor check
pass; the `0xD312`-`0xD31A` traces plus `0xD319` are included in serial
diagnostic builds.
Do not use it as a replacement for the regular release display driver. Keep a
recovery path available before replacing the installed display DLL.
