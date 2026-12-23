# Microsoft Direct3D Runtime DDI Prototypes

## Scope

Prototype separate user-mode driver paths for Microsoft Direct3D runtimes on
WDDM, XDDM, and Windows 9x. Keep each OS implementation independent while the
interfaces are being validated. Mesa/NVC0 remains the renderer/backend where
the platform path can reach it.

The current WDDM implementation is the behavioral reference, not a shared
cross-OS ABI. The XDDM and 9x prototypes must use their native DDI contracts.

The Microsoft Direct3D 9 runtime target is Windows 98/98 SE, Windows 2000,
Windows XP, and later. NT 4.0 only has its older DirectX 3-era driver path,
and NT 3.1 has no Microsoft D3D9 runtime target. Those systems must not be
listed as D3D9 DDI targets; their existing display/OpenGL paths remain separate.

## Current state

| Target | Microsoft runtime entry | Mesa boundary | Existing code |
|---|---|---|---|
| WDDM 1.0 | D3D9 `OpenAdapter` / `D3DDDI_DEVICEFUNCS` | WDDM UMD maps resources, state, and draws into a Gallium Nine `IDirect3DDevice9`; Nine reaches NVC0 through the NVX Nouveau winsys | `src_wddm/umd/nvx_d3d9_umd.c`, `nvx_nine_bridge.c`, `wddm_nine_winsys.c` |
| XDDM (XP) | `DrvGetDirectDrawInfo` / `DrvEnableDirectDraw` expose the legacy DirectDraw and D3DHAL discovery contract | The default XP/NT4 display build still returns empty, correctly sized D3D callback tables. An opt-in XP-only prototype adds context create/destroy callbacks that submit to the broker worker; draw and target transfer are not implemented | `src_disp/xddm_d3d9/xp_ddi.c`, `xp_nine_worker.c`; existing `mesa99.dll`/WineD3D routes remain separate |
| Windows 9x | DirectDraw/Direct3D HAL callbacks registered through the 16-bit display driver and 32-bit helper | Preferred base: VMHAL9x's Microsoft D3D HAL DDI 8 front end, adapted to use the NVX Mesa OpenGL ICD and current Win98 display/VxD path. The in-tree `nvxdd9.dll` remains a separate D3DHAL/DP2 experiment | `src_win98/winvbe_drv/ddhal.c`, `src_win98/nvx_d3d9/`, `src_win98/shim/` |
| NT 4.0 / NT 3.1 | No Microsoft D3D9 runtime target | Keep current-era GDI, framebuffer, and OpenGL paths independent | `src_nt4/`, `src_nt31/` |

## WDDM reference path

```text
Microsoft d3d9.dll runtime
  -> nvx_umd64/32.dll D3D9 DDI
  -> per-device Gallium Nine IDirect3DDevice9
  -> Mesa Nine / Gallium NVC0
  -> Nouveau winsys over D3DKMTEscape
  -> NVX WDDM KMD and OpenRM
```

`nvx_d3d9_umd.c` is not only a callback table. It owns DDI resource handles,
maps runtime formats and pools to Nine resources, maps state and shader objects,
issues Nine draws, and implements synchronization and present behavior. Keep
that code WDDM-specific for now.

## XDDM prototype

Implement a separate XP display-driver D3D HAL callback path. Microsoft’s
XPDM Direct3D 9 runtime uses the legacy DirectDraw/Direct3D HAL contract, not
the WDDM `D3DDDI_DEVICEFUNCS` contract. The XDDM display driver runs in the
kernel rendering path, so it cannot instantiate the current user-mode Mesa
Nine COM stack from a callback. Microsoft’s runtime remains the application
API; no replacement `d3d9.dll` is involved.

The XP display driver now registers the Microsoft DirectDraw DDI entry points
and answers `GetDriverInfo` with the Windows 2000+ `DD_GETDRIVERINFODATA` layout.
The normal XP/NT4 build remains discovery-only: its callback tables are
deliberately empty, and `DD_HALINFO` contains no D3D device pointer. With
`NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI` defined for the XP build, the base
callback table advertises only context create/destroy. The worker is built
separately with `src_disp/xddm_d3d9/build_xp_nine_worker.sh`; neither it nor the
experimental callback define is part of normal packaging. The Windows 98
`DDHAL_GETDRIVERINFODATA` layout is separate and must not be reused here.

The opt-in context callbacks validate the initial target dimensions, pitch,
format, and DirectDraw surface token, then synchronously submit a bounded
context request through the existing broker round trip. The worker creates or
destroys a Mesa Nine device for that context. This proves only the context
lifecycle boundary. The worker does not yet bind that surface token to a Nine
render target, copy pixels back, or process DP2 draws; no D3D rendering should
be expected from this slice. It also has not been validated in an XP guest.

The implementation therefore still has two major pieces to build: (1) the
kernel D3DHAL callback and resource contract in `src_disp/xddm_d3d9/`, and (2) a
kernel-safe way to submit work to NVX/OpenRM. Forwarding HAL work back to
userland is possible as an asynchronous broker design, and is likely the
shortest route to reusing Mesa Nine. It is not a direct kernel-to-user call:
the kernel callback must serialize DP2 work into a shared command queue for an
independently running user-mode worker. Submission should return asynchronously
until the miniport/worker completion path is proven not to block the worker's
own NVX IOCTLs. The worker needs defined ownership, cancellation, and teardown
rules. Runtime-owned vertex, texture, and render-target surfaces also need a
safe mapping or copy protocol.

The existing `DrvEscape` path does not solve the reverse call: it accepts
requests from the user-mode OpenGL ICD and forwards them with
`EngDeviceIoControl` to the miniport. There is no user-mode callback in that
path for a kernel D3DHAL function to invoke. A viable broker prototype needs a
kernel-owned queue plus an independently running user-mode consumer. The
kernel callback copies or pins all inputs before enqueueing; the worker must
not depend on pointers into the calling process. Results return through
completion records and a fence/event. This costs copies, latency, and a
service/helper lifecycle, but it is the current direction that preserves Nine
as the Mesa translator without calling user code from kernel mode.

The initial XDDM slice should reuse the existing command submission ABI below
Nine, but define a separate D3DHAL broker ABI and queue. The first fixed-width
wire contract is in `src_disp/xddm_d3d9/nvx_xpdm_d3d9_broker.h`: it has bounded
DP2 payload slots, context/target tokens, sequence-based completion, and no
cross-process pointers. Inline helpers reserve and publish producer slots,
claim worker slots, validate operation payloads, publish completion, and retain
slots until the producer acknowledges the result. The wire design serializes
XPDM callbacks and permits one outstanding request initially. OS wrappers must
provide acquire/release interlocked operations and wake/poll support. The header
syntax-checks as C11. The miniport now has XP-only broker open/close IOCTLs:
open allocates the nonpaged shared queue, maps it into the opening D3D client
process, and stores both aliases on that process-scoped session; explicit close
and dead-process reaping release the mapping through the correct lifetime path.
This mapping is process-local. For a separate worker, the Nine worker must own
the NVX 3D client session and broker mapping; the application-side HAL callback
cannot use the worker's user VA. The miniport therefore needs an enqueue
interface that copies commands to the worker-owned queue. Keep this asynchronous
initially: the worker must issue NVX IOCTLs to the same miniport, so blocking a
miniport request while waiting for the worker could prevent those IOCTLs from
being serviced. D3D callbacks that need a result before returning require a
separately validated completion path or must remain unadvertised. The worker
can poll the queue initially. The XP `DrvEscape` path now exposes separate
broker open/close/register/submit operations (`0x8015`–`0x8018`) and forwards
them to the miniport. Registration binds the worker to the queue mapping owned
by its NVX 3D client session; submission copies a bounded payload into that
worker queue and returns without waiting for Mesa. This is transport plumbing
only: there is still no worker process or callback enqueue site. The display
DDI now records the PID/PDEV of the worker after successful registration and
accepts a worker-only completion-signal escape; callback-side event wait
helpers serialize one waiter and use a finite timeout. Worker close and PDEV
teardown clear the registration and wake a waiter. There is not yet a
runtime proof of mapping lifetime and security across process teardown. Do not
repurpose the OpenGL escape
numbers or assume its client session can dispatch reverse calls. Prototype one queued
command plus readback end-to-end before adding general state and draw support.
The submit IOCTL now returns a sequence, and a new ACK IOCTL lets the submitting
PID read completion status for that exact sequence and release only the
completed queue-head slot. ACK currently returns metadata only; it cannot
return rendered pixels. The D3D HAL callback still has no submit site and
cannot directly inspect the worker-owned queue. Keep callback tables empty
until the callback/worker can transfer target contents and preserve
draw/present ordering.

Prototype the IPC and one bounded operation, such as clear followed by
readback, before advertising draw capabilities. A callback can translate the
runtime’s DP2 stream into a project-defined command protocol, but it must not
claim Nine is the translator unless a supported user-mode boundary is present.
The WDDM Nine bridge is a behavioral/backend reference only; it cannot be
linked into the XDDM display DLL. `DrvGetDirectDrawInfo`, `DrvEnableDirectDraw`,
and `DrvDisableDirectDraw` are now wired in the isolated module. Callback ABI
validation against the XP guest remains a runtime gate.

Keep the XP DDI adapter under `src_disp/xddm_d3d9/` (or equivalent isolated
files) and give it its own build target. Reuse the existing XP Mesa/Nouveau
winsys transport only below the Nine device. Do not link WDDM headers or depend
on WDDM callback structures.

The Microsoft callback contract clarifies the first runtime gate: on
`D3DHAL_CONTEXTCREATEDATA`, `dwhContext` arrives as a runtime-version value
(5 for DX9, 4 for DX8) and must be replaced with the driver context handle on
success. `D3DHAL_DRAWPRIMITIVES2DATA` supplies command-buffer surface/offset/
length plus either a vertex surface or user-memory vertex pointer. These
inputs must be copied while the callback is active; neither user pointers nor
DDRAWI surface pointers can be retained by the asynchronous worker. The
callback data structures do not carry a `DHPDEV`, so the XP implementation
must establish and validate a per-process adapter binding before it can issue
the queue IOCTL. `DD_GETDRIVERINFODATA` does carry `dhpdev`, and the context
create callback carries `dwPID`, giving the adapter a possible correlation
point to validate in the XP guest.

The display DDI now records `DHPDEV` against `EngGetCurrentProcessId()` when
`GetDriverInfo` runs, exposes a locked PID lookup for the upcoming context
callback, rejects conflicting adapter bindings for the same process, and
removes bindings on `DrvDisablePDEV`. This is a single-adapter per-process
prototype key; multiple NVX adapters in one process need a stronger
DirectDraw-object key before they can be supported. Callback discovery now
fails closed when the runtime omits `dhpdev` or the PID-to-PDEV table cannot
bind the request, instead of returning a successful empty table for an
unbound adapter. The D3D callbacks do not consume this lookup yet, so it does
not enable rendering by itself.

The output target is described by a DirectDraw surface object, whose global
surface record has `fpVidMem`, pitch, width, and height. That address is not a
cross-process worker address. The next ABI step is a surface registry with
driver-issued opaque tokens and a per-surface mapping/copy lifetime; only then
can the callback enqueue a target token and the worker return rendered pixels
without retaining runtime pointers. Microsoft documents the runtime-version
values in [D3DHAL_CONTEXTCREATEDATA](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_contextcreatedata),
the global adapter’s private PDEV in [DD_DIRECTDRAW_GLOBAL](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/ns-ddrawint-dd_directdraw_global),
and the XP `dhpdev` field in
[DD_GETDRIVERINFODATA](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/ns-ddrawint-dd_getdriverinfodata).

## Windows 9x prototype

Keep a separate implementation adjacent to the Win98 16-bit display driver and
32-bit helper. Use `src_win98/winvbe_drv/ddhal.c` as the local reference for
the 16-bit-to-32-bit `DDHAL_SetInfo` handoff, and use VMHAL9x as the preferred
Microsoft D3D HAL callback implementation. Adapt its VMDisp-specific memory
and callback assumptions to this display driver. The checked-in
WINVBE path gives a concrete pattern: the 16-bit display driver returns a
`DDGET32BITDRIVERNAME` result naming `WVBDD32.DLL` and `DriverInit`; that
32-bit helper publishes flat DirectDraw and D3D callback pointers in shared
memory; then the 16-bit side passes its `DDHALINFO` to DirectDraw through
`DDHAL_SetInfo`. The tree now has an experimental helper in
`src_win98/nvx_d3d9/`. `WIN98_D3D9_HAL=1` builds and stages it, changes the
helper name to `nvxdd9.dll`, and includes `mesa99.dll`; the default still uses
WINVBE’s `wvbdd32.dll`. The helper publishes `D3DHAL_GLOBALDRIVERDATA`, a
`D3DHAL_CALLBACKS` table, and `GetDriverInfo`. It creates a Mesa Nine device,
accepts only the D3DHAL runtime version values for DX8 and DX9, and binds
context cleanup to the callback’s application PID. It translates a DP2 clear
into Nine and copies the readback into the DirectDraw
target. It handles bounded non-indexed and indexed DP2 triangle lists, strips,
and fans with pretransformed XYZRHW+diffuse vertices through Nine. Both
`INDEXEDTRIANGLELIST2` consumes its `D3DHAL_DP2STARTVERTEX` base, while the
legacy `INDEXEDTRIANGLELIST` uses absolute indices and rejects edge flags.
All indexed draws validate every 16-bit index
against the vertex span, and strip winding is expanded before submission. It now
translates a bounded set of
DP2 render states into `IDirect3DDevice9_SetRenderState`, maps legacy texture
stage address/filter states to Nine sampler states, and forwards supported
texture operations through `SetTextureStageState`. Unsupported states still
return `D3DERR_NOTAVAILABLE`; sampler state/texture binding, textures, shaders,
and broader vertex formats remain incomplete. Its advertised caps now expose
DP2/TL-vertex drawing and gouraud RGB triangles while leaving texture, depth,
and shader capability bits clear; the DP2 parser has a 3,072-vertex limit.
The callback checks command-buffer offset/length against the DirectDraw surface
allocation. Opaque context handles are checked against the calling process's
live list before dereference. Because the helper DLL uses shared PE data, its
context lists and heaps are now stored in PID-owned slots; it never traverses
another process's private pointers. Process detach clears the slot and reclaims
its heap without calling Mesa under the loader lock. The callback/context path
still assumes the runtime serializes context destruction against draws within
one process. The helper compiles as a
32-bit PE DLL, but has not run under Win98. Context lifetime, surface mapping,
remaining D3D state translation, and present behavior still need runtime
validation before it can be called a usable D3D9 HAL. The optional build expects
`dist_win98/nine/mesa99.dll` to be staged first.

### VMHAL9x as the Win9x runtime front end

VMHAL9x is the right starting point for the Win9x Microsoft-runtime front end,
rather than growing the current narrow `nvxdd9.dll` DP2 experiment. Its source
registers the Direct3D HAL callback tables with DirectDraw, exposes
GetDriverInfo2, and implements the DDI 8 command path. Its documentation says
DDI 8 is forward compatible with the DirectX 9 runtime and runs DX9 programs,
while documented gaps include bump mapping and shaders. That gives a real
MS-runtime path for DirectX 8 class applications and a route to broader DX9 compatibility without
writing the entire legacy HAL interface from scratch. “DDI 8” is the driver
interface version; it does not mean only the Direct3D 8 application API is
accepted.

The upstream source is pinned at `submodules/vmhal9x/` (MIT, commit
`c01882648b815dac9576b338e051fcf92bbbda20`). Its full x86 build succeeds with
the repository's MinGW-w64 toolchain. The generated upstream pair is still
VMHAL9x plus VMDisp9x; this build result is a baseline for porting, not a
working NVX package.

This is a Microsoft-runtime DDI route: the 16-bit display side loads the shared
`vmhal9x.dll` through `DDGET32BITDRIVERNAME`, and VMHAL9x publishes DirectDraw
and D3DHAL callbacks for DirectDraw/Direct3D to invoke. Its DDI 8 implementation
is documented as forward-compatible with the DX9 runtime, so DX9 applications
can reach it through Microsoft's runtime. It is not the WDDM D3D9 UMD ABI and
does not provide full DDI 9 behavior. That makes it a plausible Win98 runtime
front end, with the port's feature coverage bounded by VMHAL9x's DDI 8 support.

Reuse or adapt the VMHAL9x runtime-facing callback and resource-lifecycle code.
Its backend already translates D3D state and DP2 commands to OpenGL calls, so
the most direct Mesa route is the existing NVX Win98 OpenGL ICD, which can
translate those calls to NVC0 through the NVX DIOC winsys. This better matches
the established Win9x Mesa path than calling Gallium Nine from inside the DDI.
Replace VMHAL9x's VMDisp9x-specific display/surface assumptions and GL backend
selection with this project's NVX surface mapping and ICD. Keep the existing
16-bit WINVBE path only if its `DDHAL_SetInfo` and shared helper handoff can be
made compatible; otherwise VMHAL9x's VDD/VMDISP pair must be ported together.
The shared PE sections and 16-bit-to-32-bit helper ABI are part of the design,
not incidental build details.

The current ABI is not plug-compatible: VMHAL9x's `DriverInit` treats the
shared pointer as `VMDAHAL_t`, while WINVBE passes a `WVBDD` block. A measured
x86 layout probe gives sizes of 19,224 and 5,468 bytes respectively; key
members also start at different offsets. VMHAL9x obtains its framebuffer/VxD
service through `OP_FBHDA_SETUP` via `ExtEscape`. WINVBE currently has no
`DrvEscape` implementation, although its VxD already exposes a DIOC command
transport. So adding only an FBHDA setup escape is insufficient: VMHAL9x also
directly uses the FBHDA framebuffer mapping and calls access, flip, and surface
services from its DirectDraw and presentation paths. The practical port is an
NVX-backed FBHDA compatibility layer over the existing VxD/DIOC interface,
paired with a deliberate `WVBDD` to VMHAL state adapter; this lets the port
preserve VMHAL9x's runtime DDI while replacing its device backend. A clean
upstream x86 DLL build proves the DDI compiles; it does not prove this ABI or
runtime integration.

The integration boundary is to adapt VMHAL9x's `DriverInit` and
`FBHDA_setup`/surface access behind a WinVBE-compatible helper, while retaining
VMHAL9x's D3DHAL callbacks and GL dispatch. Merely renaming `vmhal9x.dll` to
`nvxdd9.dll` cannot work: DirectDraw passes a different shared-block layout,
and VMHAL9x expects VMDISP9X to answer the FBHDA escape. The current
`nvxdd9.dll` remains useful as an isolated DP2 experiment, but it is not the
VMHAL9x route and should not be mistaken for it.

The main feasibility gate is resource ownership: VMHAL9x documents a persistent
shared HAL DLL, while handles and mappings created for a D3D device remain
process-local. The adapter must bind each runtime context to the current
process's NVX client/session, retain no raw process handles across callers, and
map/copy DirectDraw surfaces into Mesa resources with correct teardown. First
port and build its DDI 8 callback layer, adapt its OpenGL loader/dispatch to
`nvxogl32.dll`, then connect one clear and one indexed/non-indexed draw to the
NVX ICD, validate readback and process exit, and only then enable wider
capabilities. Do not transplant VMHAL9x's entire display driver or advertise
its stated feature set until the NVX backend actually implements those
features.

The checked-in `src_win98/nvx_d3d9/` experiment remains useful as a separate
proof that a DirectDraw D3DHAL callback can create a Nine device and translate
bounded DP2 work. It is a lower-level alternative and does not implement
VMHAL9x's broader DDI 8 contract. Keep it isolated while the VMHAL9x path uses
Mesa's OpenGL ICD. Do not claim hardware D3D capability until an operation
reaches NVC0 and completes through the NVX DIOC winsys.

The 9x implementation must account for the 16-bit display driver / 32-bit
helper split, shared-memory ABI, process-local resource validity, and the
Win98 VxD’s currently fail-closed user mapping. Keep this ABI local to Win98.

## Prototype gates

For each OS path, progress independently through:

1. Runtime loads the driver and obtains truthful capabilities.
2. Context and render-target create/destroy work across process teardown.
3. Clear and one triangle produce a GPU submission and a verified readback.
4. Present reaches the physical scanout path.
5. Resource churn, textures, depth, and synchronization are validated before
   widening capabilities.

Passing a build or runtime capability query alone is not evidence of hardware
rendering. Record the runtime version, callback sequence, Mesa renderer, NVX
submission/fence evidence, and scanout/readback result separately for each OS.
