# NVX on Windows XP x86: manual install and first tests (v535.113.01.515)

For native 32-bit Windows XP (SP3 recommended) on an RTX 20/30/40-series card. This page
does by hand what `install.bat` does, so use it if `install.bat` fails. It also says what
the test programs need.

Files come from two ZIPs on the release page:

* `NVX-WindowsXP-x86-debug-v535.113.01.515.zip`: the driver. Called **DRIVER** below.
* `NVX-3D-Test-Suites-v535.113.01.515.zip`, folder `xp-x86\`: the tests. Called **TESTS** below.

Extract both to folders on the XP machine (for example `C:\nvx_driver_x86` and `C:\nvx_tests`).
Do not run anything from inside the ZIP viewer.

## 1. Prerequisites

* No other NVIDIA driver installed. Remove old drivers first.
* DirectX 9 is not required. NVX ships its own `d3d9.dll`. If a Microsoft DX9 runtime is
  already installed, step 3 keeps a copy of its `d3d9.dll` as `msd3d9.dll`.
* Log on as an Administrator.

## 2. Install the display driver (Device Manager)

1. Device Manager, then the display adapter (or "Video Controller (VGA Compatible)"),
   then Update Driver, then "Install from a list or specific location", then "Don't search, I will choose".
2. Click Have Disk and select `nvx.inf` in the DRIVER folder.
3. Choose the NVIDIA RTX adapter that matches your card.
4. At the "has not passed Windows Logo testing" prompt choose **Continue Anyway**.
5. Reboot when asked.

This installs `nvxmp.sys`, `nvxdisp.dll`, the GSP firmware and the OpenGL driver
(`nvxogl32.dll`) with their registry entries. It does **not** install Direct3D 9/8 or DirectDraw. Without step 3, D3D9 programs fail.

Check: after the reboot the display runs at the native resolution (for example 1920x1080, 32-bit),
and `C:\Windows\System32\drivers\nvxmp.sys` is 71,905,556 bytes.

The driver log is `C:\Windows\nvxmp.log` (the `%SystemRoot%` folder, not the root of C:). It is
appended to on every boot, so one file can hold several runs from different driver versions.
Delete it before the boot you want to test, so the log only holds that run:

```bat
del %SystemRoot%\nvxmp.log
```

Then reboot. In the new log, each boot starts with a banner that should end in `535.113.01.515`.
A banner ending in `.514` means an old `nvxmp.sys` is still in use.

## 3. Install Direct3D 9 / 8 / DirectDraw (Gallium Nine and WineD3D)

All steps need an Administrator Command Prompt. `DRIVER` stands for the folder you extracted.

```bat
set SRC=C:\nvx_driver_x86
set SYS=%SystemRoot%\System32

:: keep Microsoft's d3d9.dll (only if DX9 is installed)
if exist %SYS%\d3d9.dll if not exist %SYS%\msd3d9.dll copy %SYS%\d3d9.dll %SYS%\msd3d9.dll

copy /y %SRC%\d3d9.dll   %SYS%
copy /y %SRC%\d3d8.dll   %SYS%
copy /y %SRC%\ddraw.dll  %SYS%
copy /y %SRC%\wined3d.dll %SYS%
copy /y %SRC%\wined8.dll %SYS%
copy /y %SRC%\wined9.dll %SYS%
copy /y %SRC%\winedd.dll %SYS%
copy /y %SRC%\mesa99.dll %SYS%

reg add HKLM\SOFTWARE\D9Switcher /v global /t REG_SZ /d nineforce /f
```

Reboot. `nineforce` makes every D3D9 program use Gallium Nine.

### Choosing the D3D9 backend

The `d3d9.dll` switcher reads `HKLM\SOFTWARE\D9Switcher`. The value name `global` applies
to every program. A value named after an executable applies to that program only and
overrides `global`. Values for the data:

| Data | Meaning |
|---|---|
| `nineforce` | Gallium Nine (the default in this package) |
| `nine` | Meant for Windows 98 only. On XP it falls back to WineD3D, so use `nineforce` for Nine |
| `wine` | WineD3D (translates D3D9 to OpenGL through the NVX OpenGL driver) |
| `system` | Microsoft's original DLL (`msd3d9.dll`); needs a DX9 runtime to have been installed |

To force WineD3D for every program, or for one program only:

```bat
reg add HKLM\SOFTWARE\D9Switcher /v global /t REG_SZ /d wine /f
reg add HKLM\SOFTWARE\D9Switcher /v hitman4.exe /t REG_SZ /d wine /f
```

To go back to Nine: set `global` to `nineforce` again and delete the per-program value with
`reg delete HKLM\SOFTWARE\D9Switcher /v hitman4.exe /f`.

If a game exits/fails at once under Gallium Nine, try it with `wine`. Note down if the game failed with wine or nine. `wine` does need `wined3d.dll` and
`wined9.dll` from step 3 (they are in the package).

Windows File Protection may put the original `d3d9.dll`, `d3d8.dll` or `ddraw.dll` back
after you copy them. This has not been tested here. If System32 shows the Microsoft versions
again after a minute or after a reboot, copy the NVX DLLs next to the program instead (see
section 4). That always works, because a program's own folder is searched first.

## 4. Running the tests

The programs in `xp-x86\` are 32-bit console programs. Run them from a Command Prompt, not
by double-clicking, so you can read the output. For example:

```bat
cd C:\nvx_tests\xp-x86
test_gpu_accel32.exe          :: OpenGL: should report the NVX renderer and a frame rate
wglgears32.exe                :: OpenGL gears
test_d3d9_min32.exe           :: Direct3D 9: creates a device and draws a few frames
```

* `test_d3d9_min32.exe` needs the NVX `d3d9.dll` (and `mesa99.dll`). Use section 3. If you
  skipped it, or File Protection undid it, copy `d3d9.dll` and `mesa99.dll` from the DRIVER
  folder next to `test_d3d9_min32.exe`.
* To capture output: `test_d3d9_min32.exe > out.txt 2>&1`.
* `glxgears.x86.exe` needs `MSVCR110.dll` (Visual C++ 2012 runtime), which XP does not
  have and the package does not include. Skip it.
* `test_3dmark_launch_diag32.exe` is only for 3DMark05 troubleshooting.
* Only use the programs in `xp-x86\`. The `win98\` and `nt4-x86\` folders are builds for those
  systems, and the `xp-x64\` and `vista-*` folders hold 64-bit or Vista builds. If the folder
  you ran from is not `xp-x86\`, "is not a valid Win32 application" is most likely the cause.
* `nine_d3d9.exe` is not in `xp-x86\`. Use `test_d3d9_min32.exe` for the D3D9 check.

## 5. If something fails

Send these with your report:

* `C:\Windows\nvxmp.log` and `nvxdisp.log` from one clean boot (delete them, reboot, run the test, then send them). The appendix lists the other logs.
* The output of the failing test (`> out.txt 2>&1`).
* The size and date of `System32\drivers\nvxmp.sys`, `System32\d3d9.dll` and `System32\mesa99.dll`.
* For a program that closes at once: the error, if any, in Event Viewer (Application).

### log files

All the user-mode logs below use a fixed `C:\` path, even if Windows is installed on another drive letter. They only appear if a C: drive exists (a separate partition is fine) and is writable. The kernel logs use the Windows folder. "Append" means the file keeps growing across
runs, so delete it before a test you want to send. This list comes from reading the source;
I have not checked on a running machine which files appear in the release build.

#### Driver (kernel and display)

| File | Written by | Notes |
|---|---|---|
| `C:\Windows\nvxmp.log` | `nvxmp.sys` (miniport and OpenRM) | Main driver log. Appended each boot, each boot begins with the version banner. Send this one first. |
| `C:\Windows\nvxdisp.log` | `nvxdisp.dll` (display driver, in the kernel) | Appended; each run starts with `===== NVX display DDI run =====`. Mode sets, cursor, DDI calls. |
| Serial port (COM1) | miniport and most test programs | No file. Only seen with a serial cable or a VM serial log. |

#### Mesa, OpenGL and Direct3D (user mode)

| File | Written by | Notes |
|---|---|---|
| `C:\mesa99.log` | `mesa99.dll` (Gallium Nine D3D9) | Appended. `[NINE_STAGE]` lines for each `Direct3DCreate9` / `CreateDevice` (size, format). Shows how far a D3D9 program got. |
| `C:\nvx_exception.log` | `mesa99.dll` (Nine) | Appended. `[NINE_AV]` register dump and call stack, with module and offset, for each access violation seen in a D3D9 process. First-chance exceptions that the game handles itself are logged too, so the last entry is not always the fatal one. |
| `C:\d3d9_debug.log`, `C:\nvx_crash.log` | `d3d9.dll` entry and `nvxogl32.dll` crash handler | Only in some builds. They do not appear with the released package (confirmed by a user), so do not look for them. |
| `C:\test_accel\mesa_bridge.log` | Mesa bridge | Only if the `C:\test_accel` folder exists. Not written by the released package on a stock install. |
| `C:\nvx_zink.log`, `C:\nvx_mesa.log` | Zink renderer path (not in the released package) | Only in builds with Zink, and only when `NVX_RENDERER` is `zink` or `auto`. Not used by the default `nvc0` renderer in this package. |
| `C:\nvx_icd.log` | Mesa stderr (Windows 98 build only) | Not written on XP. |
| `C:\test_accel\nvxogl_trace.txt` | OpenGL ICD call trace (`NvxXpIcdTrace`) | Only if the trace hook is used; not confirmed for release builds. |
| `C:\test_accel\nvx_nouveau_trace.log` | Nouveau pushbuffer dump | The full pushbuffer dump is compiled in only with `NVX_XP_PUSHBUF_TRACE`; the timing lines above also go here. Unchecked for the release build. |
| `C:\test_accel\nvx_xp_nine_worker.log` | XP Nine worker | Only with the experimental Microsoft-runtime D3D9 prototype. |


Settings that change Mesa logging (set in the Command Prompt before starting the program):

* `MESA_LOG_FILE=C:\mesa.log` sends Mesa's own messages to a file. Standard Mesa option.
* `MESA_DEBUG=1` and `LIBGL_DEBUG=verbose` are standard Mesa options. They have not been checked against this build, so treat them as "may add messages".
* `NVX_RENDERER=nvc0` is the default renderer. Do not change it unless asked.
* `NVX_WGL_TRACE_TIMING` is read by the bridge (timing lines go into the Nouveau trace). Its effect in release builds is unchecked.
* `C:\nvx_renderer.txt`: a file holding `nvc0`, `zink` or `auto`, read by programs that cannot see
  your environment (services and GUI programs). This is an input, not a log.

WineD3D (the `wine` backend) uses Wine's debug variable: `set WINEDEBUG=+d3d` (very large output;
redirect with `2> wine.txt`). Switcher choice: see "Choosing the D3D9 backend".

#### Test programs

| File | Written by |
|---|---|
| `C:\test_accel.log` | `test_gpu_accel32.exe` main log. At the end it also copies in `mesa_bridge.log`. |
| `C:\test_accel\gdi_bench.log`, `C:\test_accel\gdi_over_gl.log` | GDI benchmark tests (only in the full test set) |
| `C:\dd16.txt`, `C:\bpp16.txt`, `C:\drag.txt`, `C:\nvx_gdi_fill.txt` | 16-bit DirectDraw, 16-bit display mode, cursor drag and GDI fill tests (developer tools, not in `xp-x86\`) |
| `C:\test_accel\win98\runner.log`, `complete.txt`, `C:\d9switch.log` | Windows 98 test runner only |
| `C:\test_accel\nvx_xp_d3d9_halprobe.log` | `nine_d3d9.exe`, HAL probe mode |
| console / `COM1` | `test_d3d9_min32.exe`, `test_3dmark_launch_diag32.exe`, `wglgears32.exe`: print to the console and to COM1. Capture with `> out.txt 2>&1`. |

### Quick set to send with a bug report

1. `C:\Windows\nvxmp.log` and `C:\Windows\nvxdisp.log` from one clean boot (delete both, reboot).
2. `C:\mesa99.log` and `C:\nvx_exception.log` if they exist (delete them before the test too).
3. The console output of the test, captured with `> out.txt 2>&1`.
4. Any logs from failed tests2
