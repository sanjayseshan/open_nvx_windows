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
| XDDM (Windows 2000 x86 and XP x86/x64) | `DrvGetDirectDrawInfo` / `DrvEnableDirectDraw` expose the legacy DirectDraw and D3DHAL discovery contract | Opt-in prototype: surface tracking, context lifecycle, target changes, bounded DP2 fixed-function render/material/light/texture/transform/clear/draw commands, and worker-backed Nine execution. The XP x86 guest has loaded Microsoft's `msd3d9.dll` and exposed two display adapters, but the 2026-12-24 `CheckDeviceType(HAL)` failure came from a guest install that predates the current 16 MiB heap miniport. The updated XP x86 miniport, display DDI, and per-adapter diagnostic probe now match the staged build; the one-shot HAL probe is queued, with runtime acceptance pending. Windows 2000 x86 and XP x64 remain guest-unvalidated. Windows 2000 x86 additionally uses kernel process-ID and event services in place of XP-only Eng exports | `src_disp/xddm_d3d9/xp_ddi.c`, `xp_nine_worker.c`; existing `mesa99.dll`/WineD3D routes remain separate |
| Windows 9x | DirectDraw/Direct3D HAL callbacks registered through the 16-bit display driver and 32-bit helper | In-tree DDI 8 forward-compatible HAL prototype implements context/target callbacks, DP2 fixed-function state, material/light, texture, clear, transform, and primitive handling through Nine. On 2026-12-24, `QUERYESCSUPPORT(DCICOMMAND)` reported support. The Microsoft runtime issued only the DCI primary-surface command; it did not issue `DDGET32BITDRIVERNAME`, and D3D9 reported zero modes. A separate `ExtEscape` probe then retrieved `nvxdd9.dll`/`DriverInit` and a valid shared context; manually loading the helper and calling `DriverInit` returned success. Runtime-driven callback dispatch and rendering acceptance remain pending | `src_win98/winvbe_drv/ddhal.c`, `src_win98/nvx_d3d9/`, `src_win98/shim/` |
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
the WDDM callback and allocation code WDDM-specific, while reusing its Nine
operation mappings in the legacy adapters. The reuse boundary is:

| WDDM area | Reuse for XDDM / 9x | Keep platform-specific |
|---|---|---|
| Render state, texture-stage/sampler state, transforms, viewport, clear, and draw calls | The mapping from D3D state and draw inputs to `IDirect3DDevice9` calls; put shared conversions behind a small Nine-facing helper when both legacy adapters need them | WDDM DDI argument types, `D3DDDI_DEVICEFUNCS`, per-device lock and handle table |
| Resource creation and format handling | Format-to-D3D9 mapping and resource-kind rules after adapting each runtime's resource descriptors | WDDM `D3DDDIARG_CREATERESOURCE`, `D3DKMT_HANDLE`, kernel allocation callbacks, residency and rename protocol |
| Surface synchronization | The copy direction and dirty-content rules as a design reference | WDDM allocation locks, `NvxKmLock`, shared-resource tracking, and GPU-present escape |
| DP2 command decoding | Win98's bounded parser is the closest legacy implementation; use it as the source for the XP `DrawPrimitives2` worker protocol | WDDM has already decoded commands into individual DDI calls and has no DP2 stream to share |
| Present | Nine render-target readback and format/pitch checks where a CPU copy is required | WDDM `D3DKMTEscape` / NVX KMD GPU present and Win98/XDDM DirectDraw target ownership |

The first shared Nine-facing helpers are now in
`src_shared/nvx_nine_com.h`: render state, material/light operations,
sampler/texture-stage state, viewport, render-target, clear, and primitive
calls. WDDM, Win98, and the XP worker call these wrappers. Keep DDI handle
lookup, surface ownership, memory transfer, synchronization, and present in
each OS adapter. For XP, the kernel D3DHAL
callback validates and copies DP2 inputs into the existing broker ABI; the
user-mode worker applies the shared Nine operations. Win98 calls the same
operations directly from its 32-bit helper. This preserves the separate DDI
paths while sharing their backend calls.

The legacy adapters also share the pure FVF-to-stride and RGB mask-to-format
policies in `src_shared/nvx_d3d9_legacy_fvf.h`. It lists the six fixed-function
layouts accepted by the XP kernel validator, XP worker, and Win98 helper, plus
the RGB565, XRGB8888, and A8R8G8B8 masks accepted for targets and uploads.
Keeping these small data contracts common prevents front ends and renderers
from disagreeing about vertex byte spans or pixel formats; DDI parsing,
surface allocation bounds, ownership, and worker transport remain OS-specific.

## XDDM prototype

Implement a separate Windows 2000/XP XDDM D3D HAL callback path. Microsoft’s
Direct3D 9 runtime on these systems uses the legacy DirectDraw/Direct3D HAL contract, not
the WDDM `D3DDDI_DEVICEFUNCS` contract. The XDDM display driver runs in the
kernel rendering path, so it cannot instantiate the current user-mode Mesa
Nine COM stack from a callback. Microsoft’s runtime remains the application
API; no replacement `d3d9.dll` is involved.

The Windows 2000/XP display driver now registers the Microsoft DirectDraw DDI entry points
and answers `GetDriverInfo` with the Windows 2000+ `DD_GETDRIVERINFODATA` layout.
The normal Windows 2000/XP/NT4 build remains discovery-only: its callback tables are
deliberately empty, and `DD_HALINFO` contains no D3D device pointer. With
`NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1` defined for an x86 or x64 XDDM build, the opt-in
callback tables advertise context create/destroy, `SetRenderTarget`,
`ValidateTextureStageState`, and `DrawPrimitives2` for bounded state, world/view/projection transforms, clear, texture upload, point batches, line lists and strips, indexed line lists and strips, and indexed/non-indexed triangle list, strip, and fan operations
including one-stream `SETSTREAMSOURCEUM`, `SETSTREAMSOURCE` and
`SETSTREAMSOURCE2` bindings, and non-indexed `DRAWPRIMITIVE` tokens. Bound
stream draws currently accept only stream 0 backed by a registered
system-memory surface, validate the DX9 stream offset and stride, and copy the
bounded stream prefix through the highest referenced vertex into the broker
payload. The bound index path accepts registered system-memory 16-bit or
32-bit index buffers and DX9 `DRAWINDEXEDPRIMITIVE2` triangle list/strip/fan
commands. It validates byte offsets, the declared index range, base-vertex
alignment, and every adjusted index before narrowing the bounded result to the
worker's 16-bit DP2 index format. Additional streams remain unsupported. The
worker is built separately with
`src_disp/xddm_d3d9/build_xp_nine_worker.sh`; neither it nor the
experimental callback define is part of normal packaging. The Windows 98
`DDHAL_GETDRIVERINFODATA` layout is separate and must not be reused here.
The opt-in `DD_HALINFO` points to minimal `D3DHAL_GLOBALDRIVERDATA` with RGB
color model and 16/32-bit render format declarations. It exposes the
`DrawPrimitives2` callback and its capability flag. It advertises RGB565,
XRGB8888, and A8R8G8B8 texture formats plus point/linear filtering and
wrap/clamp addressing needed by the bounded texture upload path; depth-buffer
support is limited to a matching D16 Z surface and shader features remain
unadvertised. The reported maximum texture size is
64×64, keeping a full RGB upload plus metadata within one 64 KiB broker slot.

The XP opt-in also sets `DDHALINFO_GETDRIVERINFO2` and handles the aliased
`GUID_GetDriverInfo2`/`GUID_DDStereoMode` query by checking `D3DGDI2_MAGIC`.
It reports DX runtime notifications, the DX9 DDI version, conservative
`D3DCAPS8` and `D3DCAPS9` blocks, `GUID_D3DExtendedCaps` limits, and three
texture-format descriptors. The DDI2 handler uses the
embedded `DD_GETDRIVERINFO2DATA.dwExpectedSize`; Microsoft's contract says the
outer `DD_GETDRIVERINFODATA.dwExpectedSize` is undefined for these calls.
Both adapters return `DDERR_INVALIDPARAMS` for a recognized GetDriverInfo2
query with a null payload instead of passing that query on as unhandled.
The `DXVERSION` notification checks the packed `DD_RUNTIME_VERSION` value
(`0x900` for DX9), while `GETDDIVERSION.dwDXVersion` checks the documented
integer value `9`; these fields use different encodings.
The D3DCAPS8/9 responses require the full caps block size: a short embedded
`dwExpectedSize` returns `DDERR_MOREDATA` and the required `dwActualSize`,
without copying a partial structure as a successful response. The Win98 helper
uses the equivalent `ExpectedSize` / `dwActualSize` contract. Both legacy
`GUID_D3DExtendedCaps` handlers also require the complete caps structure and a
non-null output buffer before returning `DD_OK`; a short buffer reports the
required size, while a null full-size buffer returns `DDERR_INVALIDPARAMS`.
Win98 also requires a full callback-table buffer for the D3DHAL callbacks and
`CreateSurfaceEx`; null output buffers are rejected instead of returning a
successful truncated or empty table.
Both legacy DDI paths answer the DX9 `GETEXTENDEDMODECOUNT` query with zero,
matching their current policy of exposing no D3D-specific extended display
modes.
The advertised caps describe the currently implemented fixed-function path,
including `FLOATTLVERTEX` and one stream with a 40-byte maximum vertex stride.
The implementation accepts user-memory or registered system-memory stream 0,
plus registered system-memory 16-bit or 32-bit index buffers for triangle
list, strip, and fan `DRAWINDEXEDPRIMITIVE2`. The bounded adjusted indices
must fit the worker's 16-bit DP2 index format. Additional streams remain
unsupported.
The callback accepts XYZ+diffuse, XYZ+diffuse+TEX1, XYZ+normal+diffuse, and
XYZ+normal+diffuse+TEX1 streams and DP2 material/light and
world/view/projection state as well as the pretransformed TL formats; it
advertises the bounded fixed-function hardware transform and lighting path
with eight point, spot, or directional lights. The runtime path is not yet
proven to submit normal-bearing XYZ vertices in an XP guest. `DevCaps` also reports the implemented DP2,
system-memory texture, and hardware rasterization support.
They do not advertise shader support, stencil, multisample, or additional
texture stages. Alpha test state is accepted and its `AlphaCmpCaps` reports all
eight comparison functions. Stencil render states are rejected because no
stencil attachment is supported. The triangle caps advertise Z testing and all
eight depth comparison functions; line caps remain depth-free. Both the DX8/9
caps blocks and legacy primitive caps now advertise the
six basic blend factors (ZERO, ONE, source color/inverse, and source alpha/
inverse) already passed through the render-state path, plus Gouraud vertex
alpha carried in the supported TL diffuse color. The D3D9 caps also explicitly
report one simultaneous render target, matching the target-0-only implementation
and Microsoft's minimum D3D9 requirement. This closes runtime discovery only; it does not
prove that the Microsoft DX9 runtime reaches or successfully runs the draw
callbacks in an XP guest.

Both XDDM and Win98 DP2 parsers accept the required
`D3DDP2OP_SETVERTEXSHADER` token for the fixed-function path. They validate its
handle against the active `dwVertexType` FVF and the supported vertex
layouts. They also accept the DX9 `CREATE/SET/DELETEVERTEXSHADERDECL` forms
when the declaration handle is one of those supported FVF codes, and accept
`SETVERTEXSHADERFUNC` only with its zero fixed-function handle. Declaration
payload lengths are bounds-checked; programmable declaration handles and
nonzero shader-function handles remain unsupported and unadvertised. This
implements the DX9 fixed-function token forms without claiming shader support.
Both parsers also accept `D3DDP2OP_SETPIXELSHADER` with a zero handle, which
selects fixed-function pixel processing; nonzero pixel shader handles are
rejected.
Both legacy parsers now accept `D3DDP2OP_MULTIPLYTRANSFORM` for world, view,
and projection matrices. XP copies each validated matrix into the broker
payload and the worker calls Nine's `MultiplyTransform`; Win98 validates the
same record and calls the Nine helper directly. The older bundled Wine DDK
header omits this DX8+ token, so each adapter defines the documented token and
record locally rather than changing the shared legacy header.
Both paths also implement DP2 `SETCLIPPLANE` for eight user planes, with
per-command index and payload-length checks. XP transports the four plane
coefficients through its broker; Win98 calls Nine from its in-process helper.
The D3D8/9 caps returned by both adapters now report eight user clip planes,
matching the implemented `CLIPPLANEENABLE` render state and `SetClipPlane`
operation.
Both parsers also implement DP2 `ZRANGE`. The adapters validate finite,
ordered values in the D3D9 `[0, 1]` interval, then update the active Nine
viewport's `MinZ` and `MaxZ` while preserving its position and dimensions.
The legacy D3D8/9 caps also report `D3DVTXPCAPS_MATERIALSOURCE7`, matching
the material-source render states already accepted by the shared Nine state
mapper. Texture-coordinate generation remains unadvertised.
The XP and Win98 state mappers accept `D3DRS_COLORWRITEENABLE` when its mask
uses only the four RGBA channel bits. Their DX8/9 caps and legacy primitive
caps now report `D3DPMISCCAPS_COLORWRITEENABLE`; the secondary render-target
color-write states remain unsupported because only target zero is exposed.
Both paths also accept vertex and table fog mode selection (`NONE`, `EXP`,
`EXP2`, or `LINEAR`) plus range-fog enable, and advertise vertex and table
fog in the raster caps. Fog mode values outside that set are rejected.
Both adapters pass `D3DRS_DITHERENABLE` to Nine and report the D3D raster
dither capability. They also pass `D3DRS_LASTPIXEL` through for the supported
line primitive path. Point-size states are constrained to the advertised
one-pixel maximum.
Line caps now match the supported line-list and line-strip path: texture,
depth test, blending, alpha comparison, fog, and RGBA color writes are
reported in both the D3D8/9 caps and legacy `D3DPRIMCAPS` responses.

DP2 `SETSCISSORRECT` (token 79) consumes one `RECT`. Both paths reject
negative or inverted edges and rectangles extending beyond the active render
target, then route the rectangle to Nine's `SetScissorRect`. The XP path
forwards a fixed-width rectangle through its broker, while Win98 calls Nine
in the HAL process. `SCISSORTESTENABLE` is accepted as a render state and the
scissor raster cap is advertised in D3DCAPS9. The D3DCAPS8 blocks use the
Direct3D 8 raster-bit definitions and omit the DX9-only scissor and depth-bias
bits. This follows
Microsoft's [scissor test rules](https://learn.microsoft.com/en-us/windows/desktop/direct3d9/scissor-test).
Both legacy render-state paths also accept `D3DRS_DEPTHBIAS` and
`D3DRS_SLOPESCALEDEPTHBIAS`; their D3DCAPS9 responses advertise the matching
raster caps. D3DCAPS8 uses its own raster-bit definitions and reports only
capabilities represented by Direct3D 8.
The XP worker ignores the DP2 command's reserved byte, as required by the
Microsoft [D3DHAL_DP2COMMAND contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2command).

For DP2 input, `dwVertexLength` is a count of vertices while
`dwVertexOffset` is a byte offset. The Win98 helper converts the count to a
byte span using the accepted FVF stride and supports `USERMEMVERTICES` by
reading the runtime-provided pointer in user mode. The XP kernel callback
performs the same checked conversion for both system-memory surfaces and
`USERMEMVERTICES`. For user-memory vertices it checks pointer arithmetic and
checks the complete span against the user address range, then copies exactly
the bounded `dwVertexLength * stride` bytes into the broker payload while the
callback is active; the separate worker never receives or dereferences the
runtime pointer. The x86 guard uses the conservative default 2-GB split, so
user buffers above 2 GB with `/3GB` are rejected. Microsoft's callback contract states that
the driver need not probe command or vertex buffers for readability and must
stay within the supplied command and vertex lengths. See the
[DrawPrimitives2 callback contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/nc-d3dhal-lpd3dhal_drawprimitives2cb)
and [input structure](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_drawprimitives2data).
The eight accepted legacy layouts use strides of 16, 20, 24, 28, 28, 32,
36, and 40 bytes for `0x42`, `0x44`, `0x142`, `0x144`, `0x52`, `0xd2`,
`0x152`, and `0x1d2`, respectively, matching the Nine worker's FVF table.
The `0xd2` and `0x1d2` forms add specular vertex color to the supported
normal-bearing fixed-function layouts.

The opt-in context callbacks validate the initial target dimensions, pitch,
format, and DirectDraw surface token, then synchronously submit a bounded
context request through the existing broker round trip. The worker creates or
destroys a Mesa Nine device for that context. `DrawPrimitives2` parses bounded
DP2 render-state, texture-stage-state, viewport, world/view/projection
transforms, target-clear, constrained full-surface `TEXBLT`, point batches,
line lists/strips, and indexed/non-indexed triangle list/strip/fan commands.
Draw vertices may use `XYZRHW+diffuse`, `XYZRHW+diffuse+TEX1`,
`XYZ+diffuse`, or `XYZ+diffuse+TEX1`. DP2 world transform state 1 is mapped
to D3D9 world matrix 0 in Nine. The callback copies validated command, vertex, and
texture bytes into bounded broker payloads; the worker applies supported
state and submits triangles through Nine. It captures rendered output to a
system-memory surface, and the DDI copies pixels back in chunks no larger than
the broker result slot. It does not pass `fpVidMem` to the worker.
`ValidateTextureStageState` round-trips to Nine's `ValidateDevice` and returns
its HRESULT and pass count. Both legacy parsers reject texture-stage indices
above zero, matching the one-stage caps.
Color and alpha texture operations support `DISABLE`, `SELECTARG1`,
`SELECTARG2`, and `MODULATE`; the DX8/9 caps and extended caps report those
four operations. The single supported texture-coordinate set is zero, and
nonzero texture-coordinate generation or transform flags are rejected because
those capabilities are not advertised.

This is still a narrow renderer. It accepts color/depth clear, allowlisted
render and texture-stage state, viewport, constrained full-surface RGB texture
upload, and indexed or non-indexed pretransformed triangle list/strip/fan
commands. The kernel callback treats empty command buffers and zero-primitive triangle
commands as successful no-ops. It applies state, clear, viewport, and
texture-upload commands through individual broker operations, and submits each
bounded nonempty draw command separately. It then continues through the original command buffer,
preserving ordering for texture uploads and state changes on either side of a
draw. D16 is the only depth format, stencil clears are unsupported, and
non-system-memory color targets remain unsupported. `SetRenderTarget` accepts
registered compatible system-memory RGB targets while preserving the context's
validated Z attachment. Releasing the Z surface detaches it and blocks further
Z-enabled state and depth clears. It has not been validated in an XP guest.

The opt-in path also answers `GUID_Miscellaneous2Callbacks` with
`CreateSurfaceEx`. It tracks the runtime-provided surface handle against the
current process and DirectDraw local object, removes entries when DirectDraw
reports a surface release, invalidates contexts still targeting that surface,
and clears the surface and target bindings atomically with `SetRenderTarget`,
then holds the binding lock through worker-side texture unbinding and
destruction so another DP2 draw cannot race surface teardown.
`ContextDestroy` also holds the same binding lock through worker teardown and
removes each context entry only after the worker confirms destruction. The XP
callback table leaves `ContextDestroyAll` null, as Microsoft requires for
Windows 2000 and later; the runtime destroys contexts individually. On PDEV
disable, the DDI also makes best-effort worker `DESTROY_CONTEXT` requests for
remaining contexts before clearing their kernel records. A bounded kernel
context table binds each
generated context ID to
its PID, PDEV, DirectDraw local object, and initial target; destroy validates
that ownership before forwarding to the worker. Context creation checks that
the initial target is in the surface registry and holds the binding lock until
the worker context is created, so a concurrent surface-release callback cannot
leave a newly created worker context referring to an already released target.
This supplies the lifetime/identity layer for the bounded copy protocol; it
does not expose an `fpVidMem` value to the worker.

For the DX9 texture path, do not build around the legacy
`D3DHAL_TEXTURECREATE`/`D3DHAL_TEXTUREDESTROY` callbacks: Microsoft requires
those members to be NULL for Windows 2000 and later and says texture
management is handled through `DrawPrimitives2` opcodes. See the
[D3DHAL_CALLBACKS reference](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_callbacks).
The existing `CreateSurfaceEx` registry is the appropriate starting point for
associating runtime surface handles with validated DirectDraw surfaces. The
next resource step is to implement the relevant DP2 texture-management
opcodes and per-context texture ownership using bounded surface metadata and
opaque broker tokens. `CreateSurfaceEx` supplies the runtime surface handle;
DP2 texture state and operations must resolve that handle through the
process/DirectDraw-scoped registry. The XP prototype now supports the narrow
full-surface `D3DDP2OP_TEXBLT` case: system-memory source, matching dimensions
and one of the advertised RGB pixel masks, with `DDPF_RGB` set and FOURCC,
YUV, and Z-buffer flags rejected; it also requires zero destination origin,
the full source rectangle, and a broker payload that fits one slot. The worker creates/replaces a single-level Nine
texture keyed by the destination runtime handle and releases it when
`CreateSurfaceEx` reports that surface freed. `D3DTSS_TEXTUREMAP` binds
that texture per context. `D3DDP2OP_SETTEXLOD` accepts LOD zero for a
registered texture surface, matching the one-level resource; nonzero LOD,
partial blits, mip chains, preload-to-handle-zero, and video-memory sources
remain unsupported. The
worker receives only bounded copied pixels and opaque handles, never kernel
or application pointers. Microsoft documents the [TEXBLT payload and handle
semantics](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2texblt) and
[texture LOD payload](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2settexlod).

`src_shared/nvx_nine_com.h` provides `NvxNineComCreateTextureFromMemory`, used
by the XP worker to create a single-level managed Nine texture from a checked
pitched system-memory image in RGB565, XRGB8888, or A8R8G8B8. Win98 uses the
same Nine texture upload helper from its bounded DP2 `TEXBLT` path. When an XP
`TEXBLT` replaces the object for an existing surface handle, the worker
rebinds every stage that referenced the old Nine object before releasing it,
so an unchanged `D3DTSS_TEXTUREMAP` binding sees the updated texture.

The current implementation has bounded color/depth clear, render-state, texture-stage-state, viewport, scissor, material, and light handling, plus pretransformed indexed and non-indexed triangle lists, strips, and fans, transformed line lists and strips, indexed line lists and strips, and point batches. The shared render-state allowlist includes fixed-function lighting enable, material-source, local-viewer, normal-normalization, and specular controls; material and light DP2 operations are bounded to eight light indices. XYZ normal-bearing FVF layouts are accepted by both legacy draw paths. Each `POINTS` record validates its own start/count span and draws at the advertised one-pixel maximum size. XP D3DHAL parses supported `CLEAR`, `RENDERSTATE`, `TEXTURESTAGESTATE`, `VIEWPORTINFO`, `SETSCISSORRECT`, `SETTEXLOD` at LOD zero for registered single-level textures, constrained full-surface `TEXBLT`, and these primitive variants. `LINELIST` and `LINESTRIP` consume their DP2 start-vertex record and submit validated vertex spans to Nine; indexed line strips are normalized into indexed line-list pairs, while immediate-mode line variants remain unsupported. Line caps report the supported texture, depth, blend, alpha comparison, fog, and color-write behavior. Texture upload accepts a system-memory source and matching one-level RGB or A8 surface, copies pixels into a bounded broker slot, creates a Nine texture keyed by the runtime destination handle, and binds it through `D3DTSS_TEXTUREMAP`. It copies rendered readback into the DirectDraw system-memory target. The worker validates all referenced 16-bit indices against the copied vertex span and expands indexed input to bounded TL vertices before calling Nine. The legacy texture-stage values share one mapping helper with Win98 and map address/filter states to D3D9 sampler states. `D3DTSS_TEXTUREMAP` with a zero handle unbinds a stage; nonzero handles bind only after the supported full-surface `TEXBLT` upload. Win98 also uploads these formats directly from registered system-memory surfaces. Microsoft's DP2 layouts matter here: line and triangle list/strip/fan records identify a start vertex, followed by the primitive's vertex sequence; indexed strips/fans carry a base vertex and `wPrimitiveCount + 2` indices. These layouts are checked against the [Microsoft D3DHAL reference for point batches](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2points), the [Microsoft D3DHAL reference for indexed line lists](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2indexedlinelist), the [Microsoft D3DHAL reference for line lists](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2linelist), [triangle lists](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2trianglelist), [indexed strips](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2indexedtrianglestrip), and [fans](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2trianglefan). Each draw is submitted in its own bounded broker payload, so following state and texture commands keep their original order. The request ABI uses bounded fixed-width payloads, opaque target tokens, and sequence-based completion; it carries no cross-process pointers. Before parsing DP2, the worker checks that command and vertex offsets fit inside the published payload. The worker opens its own NVX 3D client session and queue mapping, while the display DDI submits and waits through the broker completion path. This is synchronous for the callback and uses a finite timeout; it is not the earlier proposed asynchronous submission model.

The standalone worker build and the experimental XP DDI build are outside
`package.sh` and the normal release path. Build the DDI explicitly with
`make -C src_disp NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1`, then build the worker
with `src_disp/xddm_d3d9/build_xp_nine_worker.sh`. For a self-contained manual
test bundle, run `src_disp/xddm_d3d9/stage_xp_d3d9_experimental.sh`; it stages
the opt-in x86/x64 display DLLs, the 32-bit worker, its `mesa99.dll`, and a
worker launch command under `build/xp_d3d9_experimental/`. Copy the matching
display DLL into the installed driver and reboot, then launch the worker in
the interactive desktop session before starting a D3D9 application. This
staging path does not alter `package.sh` or install the experimental DDI. The
offline helper `vm/install_xp_d3d9_experimental.sh` can copy a selected staged
variant into a shut-down guest image and preserve the prior `nvxdisp.dll` for
rollback. The
default XP/NT4 callback tables remain inert. Keep the XP DDI adapter under
`src_disp/xddm_d3d9/`, reuse
the XP Mesa/Nouveau winsys only below Nine, and do not link WDDM callback
structures into the XDDM display DLL.

The normal XP installer sets D9Switcher to `nineforce`, which routes
applications directly to Gallium Nine and bypasses the Microsoft runtime. To
exercise this DDI, set a per-executable D9Switcher string override to `system`
so the switcher loads the preserved `msd3d9.dll`. On XP x64, configure the
32-bit application override in the Wow6432Node registry view. Confirm the
preserved runtime DLL is present before launching the app with the worker.

The implemented slice supports system-memory render targets, allowlisted render and texture-stage states, bounded color/depth clear, validated viewport changes, DP2 material/light state (up to eight light indices), and indexed/non-indexed pretransformed triangle lists, strips, and fans plus transformed line and point primitives. It accepts the DX8+ `SETSTREAMSOURCEUM`/`DRAWPRIMITIVE` path for one user-memory stream, stream zero, and non-indexed point, line, and triangle primitives, normalizing those draws into the existing bounded worker protocol. Registered system-memory stream 0 buffers are supported through `SETSTREAMSOURCE`/`SETSTREAMSOURCE2`; the DX9 `DRAWPRIMITIVE2` token is converted from its byte offset to the worker's bounded vertex-index representation. Registered system-memory 16-bit and 32-bit index buffers can be bound with `SETINDICES`; `DRAWINDEXEDPRIMITIVE2` triangle lists, strips, and fans validate byte ranges, MinIndex/NumVertices bounds, base-offset alignment, and adjusted indices before converting them to the worker's bounded 16-bit index format. Additional streams, other indexed primitive types, and shader opcodes remain unsupported. XYZ normal-bearing FVF layouts, material/light DP2 operations, and fixed-function lighting states are implemented. The experimental caps now advertise hardware transform and lighting with eight point, spot, or directional lights; guest runtime behavior remains unvalidated. XP `D3DHAL_GLOBALDRIVERDATA` advertises transformed TL vertices, Gouraud RGB, no-cull plus clockwise/counter-clockwise culling, D16 depth, and a 9,000-vertex ceiling matching the 3,000-triangle broker limit. Texture support is limited to one-level RGB565, XRGB8888, or A8R8G8B8 uploads from full system-memory `TEXBLT` surfaces; it rejects mipmaps, partial blits, video-memory sources, and textures larger than one broker payload. It rejects non-system-memory targets and non-DX9 runtime versions, and does not support general resource synchronization. Callback ABI behavior, worker lifetime/security across teardown, and actual rendering still require XP guest validation. The Win98 and WDDM paths remain separate implementations.

The XP callback handles one stream-0 `D3DHAL_DP2SETSTREAMSOURCEUM`,
`D3DHAL_DP2SETSTREAMSOURCE`, or `D3DHAL_DP2SETSTREAMSOURCE2` record at a
time. It normalizes both `D3DDP2OP_DRAWPRIMITIVE` and the DX8+ byte-offset
`D3DDP2OP_DRAWPRIMITIVE2` records, in order, to the older list/strip/fan/point
format already understood by the worker. Bound 16-bit indices from
`SETINDICES` and `DRAWINDEXEDPRIMITIVE2` are normalized to the worker's
indexed triangle commands. See Microsoft's references for
[`SETSTREAMSOURCEUM`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2setstreamsourceum)
and [`DRAWPRIMITIVE`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive),
[`DRAWPRIMITIVE2`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawprimitive2), and
[`DRAWINDEXEDPRIMITIVE2`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_dp2drawindexedprimitive2).

The XP DDI also exposes `D3DHAL_CALLBACKS2.SetRenderTarget`. It validates
the context owner and replacement surface through the process/DirectDraw
registries, then sends only its opaque surface token and checked dimensions,
pitch, and RGB format to the worker. The worker binds a new Nine render-target
surface on the existing device, creates a matching system-memory readback
surface, and resets the viewport; render state and uploaded textures remain
on the existing device. Context readback and copyback then use the new target.
The shared surface validator checks row pitch and backing allocation size
against the complete image before either context creation or target switching,
so readback copyback cannot trust undersized DirectDraw metadata. Depth
surfaces are rejected. This callback path is compile-verified but still needs
an XP runtime test.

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
create callback carries `dwPID`; context creation now requires that PID to
match the calling process before it uses the process-to-PDEV binding.

The display DDI now records `DHPDEV` against `EngGetCurrentProcessId()` when
`GetDriverInfo` runs, exposes a locked PID lookup for the upcoming context
callback, rejects conflicting adapter bindings for the same process, and
removes bindings on `DrvDisablePDEV`. This is a single-adapter per-process
prototype key; multiple NVX adapters in one process need a stronger
DirectDraw-object key before they can be supported. Callback discovery now
fails closed when the runtime omits `dhpdev` or the PID-to-PDEV table cannot
bind the request, instead of returning a successful empty table for an
unbound adapter. XP context creation consumes the lookup and binds generated
context IDs to the selected PDEV and process.

The worker registers with the display DDI only after opening the broker,
loading `mesa99.dll`, and successfully creating `IDirect3D9`. The DDI now
checks that registration before advertising D3D in `DD_HALINFO`, returning
D3D callback tables, or serving D3D caps/format queries. It also checks
registration before allocating a context record and reports
`DDERR_NOTINITIALIZED` if no ready worker exists. The broker round trip still
checks readiness, covering a worker exit between discovery/context precheck
and submission. The XP broker currently tracks one active worker/PDEV session.
When a worker registers, registration is serialized with DDI callbacks and
every old context record is invalidated, including records for a different
PDEV, even if Windows reused the worker PID: every registration is a new Nine
process session with an empty context table. Orderly worker unregister also
invalidates its context records before releasing the binding lock. This
prevents stale context IDs from being sent to a new worker. It does not
notify a running D3D9 runtime or recreate its devices; applications must still
tear down and recreate their D3D device after worker loss.

### VelocityNT comparison

VelocityNT is the closest public architecture reference for this XP/Windows
2000 path because it is a new NT display driver for the same XDDM family, not
a Win9x port. Its first target is Windows 2000 SP4 x86, with XP x86 next. The
published layout has a VIDEO miniport for discovery, modes, and memory; a
kernel GDI/DirectDraw display driver; per-family chipset backends; and planned
render, OpenGL, and Glide components. Its emulator milestones through GDI and
DirectDraw are reported passing on Windows 2000 SP4 and XP SP3; physical
bring-up is in progress. The published project page lists Direct3D as a later
planned interface and says the initial Trio64 family has no 3D engine.
VelocityNT therefore offers no D3D callback implementation or source code to
transplant. See the
[VelocityNT project status](https://velocitydrivers.org/velocitynt/).

The useful correspondence is:

| VelocityNT area | NVX counterpart | D3D9 implication |
|---|---|---|
| VIDEO miniport: discovery, modes, memory | `src_driver/` XDDM miniport and OpenRM boundary | Keep modes and GPU resource ownership in their existing interfaces; D3D callbacks should not create a second hardware-control path. |
| Kernel display: GDI and DirectDraw | `src_disp/` plus `src_disp/xddm_d3d9/xp_ddi.c` | The D3DHAL callback table is the Microsoft-runtime adapter. Track DirectDraw surfaces and process/context lifetime there, then copy bounded DP2 inputs into the worker protocol. |
| Chip-family backends | Mesa/Nouveau NVX winsys and OpenRM backend | Keep chipset details below the DDI; route normalized rendering through Mesa Nine. |
| Shared render core (planned) | `src_shared/nvx_nine_com.h` and the worker’s Nine calls | Share D3D-to-Nine state and draw mappings; keep XDDM callback ABI, worker transport, and DirectDraw surface ownership specific to XP/2000. |

The useful transfer from VelocityNT is its NT-specific layering and its
validation order, not a D3D implementation: the project has not published
one. For our XP path, retain the existing miniport and add the Microsoft D3D9
runtime contract at the XDDM display-driver boundary. Because the D3DHAL runs
in kernel context while Gallium Nine is user mode, the bounded broker/worker
is an NVX-specific bridge; it must preserve callback ordering and validate
every pointer, byte span, and surface owner before crossing that boundary.
Do not route D3D through a new miniport interface or make the XP callback
depend on the WDDM `D3DDDI_DEVICEFUNCS` ABI.

The practical implementation lesson is to finish the XDDM display/DirectDraw
preconditions before expanding the 3D command set. VelocityNT's published
milestones establish modes, lifecycle, owned GDI, and DirectDraw surfaces
before its planned 3D work. NVX already has these driver layers, so the open
gate is the runtime's transition from adapter/mode enumeration to D3DHAL
callback delivery. The XP x86 probe sees 17 X8R8G8B8 modes, and the worker now
registers with the broker after calling the private `ExtEscape` directly;
`QUERYESCSUPPORT` was returning zero without reaching our `DrvEscape`. Even
with D3D fields populated in `DD_HALINFO`, HAL `CheckDeviceType` and
`GetDeviceCaps` still return `D3DERR_NOTAVAILABLE`. The latest trace has no
`GetDriverInfo` callback events, so the next gate is determining why the
Microsoft runtime rejects or bypasses the advertised D3DHAL data before
callback-table discovery. The DP2 parser and Nine draw path remain untested.

Follow VelocityNT's staged gates: prove driver discovery and truthful caps,
then context and surface lifetime, clear/readback, fixed-function DP2 draw,
texture upload, buffer draws, and teardown/recovery. The XP prototype now parses
registered system-memory stream-zero buffers and 16-bit or 32-bit bound index
buffers for triangle list/strip/fan commands, but this is compile-level
evidence only. The worker-facing normalized indices remain 16-bit and are
range checked.
Windows 2000 and XP need separate guest runs; the same XDDM callback source
compiling for both does not prove either runtime dispatches it correctly. The
first XP x86 probe (2026-12-24, `vm/test_logs/xp_v2_20261224-013322.log`)
found `msd3d9.dll` loaded and one adapter, but zero X8R8G8B8 modes;
`GetDeviceCaps(HAL)` and `CreateDevice(HAL)` returned `D3DERR_NOTAVAILABLE`,
with no XDDM D3D callback trace. A later XP x86 run
(`vm/test_logs/xp_v2_20261224-033533.log`) exercised the named-primary-DC
change: `msd3d9.dll` loaded, but still reported zero X8R8G8B8 modes;
`CheckDeviceType(HAL,current-format)` returned `D3DERR_INVALIDCALL`, and
`GetDeviceCaps(HAL)` / `CreateDevice(HAL)` returned
`D3DERR_NOTAVAILABLE`. The worker log says the primary display DC opened and
`NVX_ESCAPE_3D_CLIENT_OPEN` failed; consequently the worker did not register
and no D3D callbacks were reached. A trace-enabled worker and display DDI were
then installed in the XP x86 image. Their installed SHA-256 hashes match the
staged binaries (`712b92e6...d1cbbec` for `nvx9worker.exe` and
`a09efaf6...35f94bf` for `nvxdisp.dll`). The next targeted runs,
`xp_v2_20261224-035754.log` and `xp_v2_20261224-041011.log`, both stopped at
an OpenRM/miniport bugcheck (`0x1000007F`, trap 8) during initialization. The
last serial record is the one-page display-NISO allocation, after
display-capability queries and before any probe or DDI escape trace. The
repeated `p2=0x80042000` signature is also present in the December 6 XP log
and its existing kernel dump; a December 8 run completed multiple similar
NISO allocations. The last NISO record is therefore only the logged event,
not evidence that the allocation caused the trap. The December 6 dump's saved
x86 context has `EIP=0xB64A693B`; it is not symbolized because no matching XP
x86 map or PDB is present in the worktree.

The `xp_v2_20261224-043529.log` probe did reach interactive startup, but the
guest's installed `nvxdisp.dll` was zero bytes; its worker reported
`QUERYESCSUPPORT` unsupported, so that run does not test the staged DDI. The
bundle was reinstalled and hash-verified, then `xp_v2_20261224-044232.log`
ran the Microsoft-runtime probe against it. The runtime loaded `msd3d9.dll`,
reported two X8R8G8B8 modes and a 640×480 current mode, but
`CheckDeviceType(HAL,current-format)` and `GetDeviceCaps(HAL)` returned
`D3DERR_NOTAVAILABLE`; `CreateDevice(HAL,HWVP)` returned `0x8876086C`. The
worker registration timed out and no `D30A`, `D308`, `D309`, or D3D callback
trace appeared. This is the current XP gate: determine why the worker never
registers and no display-DDI escape trace appears, then resume callback
validation. XP x64 and Windows 2000 still need their own ABI and worker
checks; Windows 2000 has not run in a guest and XP x64 still needs its runtime
probe. The updated XP/2000 probe binaries compile and pass their import-floor
checks.

Follow-up instrumentation (2026-12-24): the XP x86 serial diagnostic path had
its own event-stage filter, which excluded the `D30A`/`D308`/`D309` worker
escape records even when `NVX_DISP_SERIAL_DIAGNOSTIC=1` was enabled. The
filter now admits D3D discovery stages `0xD301` through `0xD30A` and display
DDI startup stages 16-17. The partial-filter XP x86 run still showed the
worker's `QUERYESCSUPPORT` result as unsupported and HAL creation as
unavailable. The startup-marker build (`435bf730...83f7b78f`) was then
installed, and `xp_v2_20261224-050733.log` completed with the one-shot probe.
The installed display DLL hash matches the staged build, and the active NVX
device registry entry names `nvxdisp` in `InstalledDisplayDrivers`; however,
neither the `DrvEnableDriver` markers nor the D3D escape markers reached COM1.
The runtime still found two X8R8G8B8 modes, while `CheckDeviceType` and
`GetDeviceCaps` returned `D3DERR_NOTAVAILABLE`, and
`CreateDevice(HAL,HWVP)` returned `0x8876086C`. The worker log still reports
unsupported `QUERYESCSUPPORT`. This narrows the next investigation to actual
display-DDI loading/dispatch or its serial diagnostic path, before the Nine
worker can register. The earlier external autoretry run
`xp_v2_20261224-045955.log` terminated after five empty-serial boots and added
no runtime evidence. The worker's `worker startup failed error=183` follows
the unsupported query; because the startup path logs `GetLastError()` after
the failure, 183 may be stale and does not establish that another singleton
worker exists.

The XP x86 halprobe records `IDirect3D9` mode counts and caps but previously
did not record the DirectDraw mode's actual pixel format. It now reports the
active DirectDraw width, height, pitch, bpp, pixel-format flags, and RGB masks
before D3D9 enumeration. This helps separate a zero-mode result caused by the
active display format from a D3DHAL-discovery failure without changing the
display mode. XP x86 and x64 probe variants compile and pass the XP
import-floor audit. The XP x86 probe was staged and run below.

The rebuilt diagnostic was then staged and run on XP x86
(`vm/test_logs/xp_v2_20261224-052919.log`). DirectDraw reports a 640×480,
32-bpp mode with pitch 2560 and masks `00FF0000/0000FF00/000000FF`, matching
the expected X8R8G8B8 layout. Microsoft `msd3d9.dll` reports two
X8R8G8B8 modes. This rules out the active display format as the cause of the
HAL caps failure. The worker still logs `3D client open QUERYESCSUPPORT`
returning 0, followed by an unsupported escape; no client-open IOCTL or DDI
trace reaches COM1. `CheckDeviceType` and `GetDeviceCaps` still return
`0x8876086A`, and `CreateDevice` returns `0x8876086C`. The next XP task is to
prove which display DDI handles the worker's primary-display DC and why that
DDI does not accept `NVX_ESCAPE_3D_CLIENT_OPEN`, then rerun before changing
D3D caps or the Nine command path. The rebuilt XP x86 probe SHA-256 is
`50a3494a538b75f261936907c45a00f3d18ae2b909fc91d5c275ee01c14193ef`; the
installed `nvxdisp.dll` matched its staged hash at install time.

A second XP x86 run (`vm/test_logs/xp_v2_20261224-053650.log`) instrumented the
worker's primary display DC. `EnumDisplayDevicesA(NULL, 0)` selected
`\\.\DISPLAY1` with primary/attached flags, but `QUERYESCSUPPORT` returned 0
for all three tested escapes: `OPENGL_GETINFO`,
`NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN`, and `NVX_ESCAPE_3D_CLIENT_OPEN`. The actual
client-open escape consequently returned unsupported, before any miniport
client-open request. This is broader than a missing D3D9 callback: the
worker's primary-display DC does not expose even the NVX OpenGL escape. The
next step is to determine why this DC is not reaching NVX's `DrvEscape` despite
the active XP display registry entries naming `nvxdisp`; do not widen the D3D
caps or DP2 implementation until that binding/escape path works. The worker
log now includes the enumerated display name and the three escape-query
results for that investigation.

The worker's `QUERYESCSUPPORT` calls were changed from `ExtEscape` to the
system-defined `Escape` API, following Microsoft's guidance to use `Escape`
for system-defined escape values and to use `ExtEscape` for driver-defined
values ([Escape API](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-escape),
[ExtEscape API](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-extescape)).
The XP x86 rerun (`vm/test_logs/xp_v2_20261224-054113.log`) still returned 0
for all three queries, so the API choice did not fix the observed dispatch.

To determine whether D3D broker initialization was aborting `DrvEnableDriver`
before its existing trace, XP x86 now emits serial markers immediately before
and after `NvxXpD3d9Initialize`. The rebuilt DLL passed the XP import-floor
check and its installed SHA-256 matched the staged DLL
(`f34dfe87f11280e6cc1ab8035dcbd949e90029ad56930594c3ce84fee1707cc8`). The
active SYSTEM hive has `Current=1`; both the active `nvxmp\\Device0` key and
the NVIDIA `Control\\Video` instances name `nvxdisp` in
`InstalledDisplayDrivers`. Still, no new `DrvEnableDriver` marker appeared in
`xp_v2_20261224-054624.log`. The exact failure point is therefore not yet
identified: establish whether Win32k loads this image for `DISPLAY1` and
enters `DrvEnableDriver`, then follow its callback registration into
`DrvEscape` before returning to the D3D9 runtime path.

Registry comparison found another XP setup error: the built-in `VgaSave`
service's `VideoID` matches its `Control\\Video\\{GUID}` key, while NVX's
`VideoID` was `{5F8C6A12-DBEB-11F1-8017-806D6172696F}` and its actual
`Control\\Video` key was `{865B5B33-8D25-4F8A-BF3F-D85CEFD368C2}`. After
backing up the SYSTEM hive to
`/WINDOWS/system32/config/system.pre-videoid-test`, the XP x86 probe was run
with the NVX `VideoID` corrected to that active `Control\\Video` GUID
(`vm/test_logs/xp_v2_20261224-055325.log`). Microsoft D3D9's X8R8G8B8 mode
count increased from 2 to 7, but all three escape queries still returned 0,
HAL caps remained unavailable, and the new `DrvEnableDriver` markers remained
absent. The registry fix improves runtime mode enumeration but does not solve
the escape/DDI binding failure. `vm/install_xp32_driver_and_tests.sh` now
synchronizes `VideoID` from the existing `Control\\Video` instance whose
`Video\\Service` is `nvxmp`; its shell syntax check passes. XP's active hive
now has the matching GUID. The SYSTEM hive backup remains available for
rollback.

The worker now enumerates display devices and opens only an adapter whose
`Control\\Video\\{GUID}\\0000` registry instance lists `nvxdisp` in
`InstalledDisplayDrivers`. In the XP x86 run at
`vm/test_logs/xp_v2_20261224-060710.log`, enumeration returned only
`DISPLAY1` (VgaSave), `DISPLAYV1` (NetMeeting), and `DISPLAYV2` (RDPDD); no
NVX-backed display device was exposed. The worker correctly refused to open
the VgaSave DC, but registration timed out and the Microsoft D3D9 runtime
still returned `D3DERR_NOTAVAILABLE` for HAL caps. An offline read of the
post-run SYSTEM hive confirms `nvxmp\\Video\\VideoID` matches the existing
NVX Control\\Video GUID and that the NVX instance lists `nvxdisp`; therefore
VideoID synchronization alone is insufficient. The next XP gate is to find
why Win32k exposes VgaSave as the only primary display adapter despite the
NVX miniport and display registration, then repeat the worker escape and
`DrvEnableDriver` checks on the resulting NVX device.

Any proposed kernel-stack expansion fix must preserve the XP x86 import floor:
Microsoft documents `KeExpandKernelStackAndCallout` as available on x64
Windows Server 2003 and on all architectures starting with Vista, so it must
not be directly imported by the XP x86 miniport. See the
[Microsoft DDI availability](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntddk/nf-ntddk-keexpandkernelstackandcallout).
Record the runtime version and callback sequence, then verify a Nine renderer,
NVX submission/fence, and actual target readback independently. A successful
caps query alone is only the first gate.

VelocityNT is described as GPL-3.0-or-later, but its source and D3D callbacks
are not publicly available. This comparison uses its published architecture
and milestones only; no source dependency is introduced.

XP x86 follow-up (`vm/test_logs/xp_v2_20261224-075757.log`): re-queued the
one-shot after discovering it deletes itself following each run. The updated
worker now skips the ineffective `QUERYESCSUPPORT` precheck, opens the NVX 3D
client through `ExtEscape`, opens the broker, and registers successfully.
`DrvGetDirectDrawInfo` now advertises the implemented D3DHAL fields even when
the worker was not alive during earlier discovery; D3D callbacks still check
worker readiness when invoked. The run logs D3D fields and three texture
formats in `DD_HALINFO`, but `CheckDeviceType`/`GetDeviceCaps` remain
`D3DERR_NOTAVAILABLE`, and no `GetDriverInfo` callback trace appears. The
runtime now gets past worker startup but still rejects or bypasses D3DHAL
discovery, so context creation and DP2 drawing remain unproven.

The next XP x86 run (`vm/test_logs/xp_v2_20261224-080507.log`) confirms that
the worker reaches broker registration and that Direct3D9 enumerates two NVX
adapters (`\\.\DISPLAY1` and `\\.\DISPLAY2`) with 17 X8R8G8B8 modes each.
However, `IDirectDraw::GetCaps` reports no `DDCAPS_3D`, while the DDI's
`0xD307` trace shows `DD_HALINFO.ddCaps.dwCaps` set to that bit and the D3D
global data/callback pointers populated. HAL `CheckDeviceType` and
`GetDeviceCaps` remain unavailable, and there is still no `GetDriverInfo`
trace. This confirms the unresolved point is between the DDI's `DD_HALINFO`
output and DirectDraw/D3D runtime discovery, rather than worker startup or
adapter enumeration.

`DrvGetDirectDrawInfo` now clears the full `DD_HALINFO` output structure on
each discovery call before filling it. That prevents stale mode or capability
bits from leaking across repeated discovery passes and makes the advertised
3D flags deterministic. The latest `DD_HALINFO.ddCaps.ddsCaps` only advertised
`DDSCAPS_TEXTURE`; the D3D surface capability `DDSCAPS_3DDEVICE` was missing.
The XP path now advertises both because its D3D device renders to tracked
DirectDraw surfaces. The XP x86/x64 experimental display build completed
with these changes. A subsequent XP x86 guest run showed that the public
DirectDraw caps still contain `DDCAPS_NOHARDWARE` and no 3D surface caps, so
the runtime still rejects HAL device checks and creation. This rules out the
missing `DDSCAPS_3DDEVICE` bit as the only discovery issue.

The DDI now offers experimental `CanCreateSurface`/`CreateSurface` callbacks
for its supported system-memory 3D surfaces. DirectDraw owns allocation;
`CreateSurfaceEx` continues to register the surfaces for the Nine worker. It
also advertises `DDSCAPS_OFFSCREENPLAIN`, matching the actual offscreen
system-memory surface class used by the render targets. This does not claim
BLT acceleration or video-memory allocation. A diagnostic XP x86 run
(`vm/test_logs/xp_v2_20261224-082849.log`) captured the driver's `DD_HALINFO`
with `DDCAPS_3D`, `DDSCAPS_TEXTURE`, and `DDSCAPS_3DDEVICE` (before the new
offscreen capability), but the public caps still reported
`DDCAPS_NOHARDWARE`.
The added `0xD312` trace in `DrvEnableDirectDraw` and `0xD313`/`0xD314` traces
in the surface callbacks did not appear. Since the `0xD304`-`0xD307` events
did appear, the diagnostic build was active; this points to GDI not entering
`DrvEnableDirectDraw` or the surface callbacks on this no-heap, 3D-only
configuration. The worker registered, and `GetDeviceCaps(HAL)` remained
`D3DERR_NOTAVAILABLE`. The follow-up build added `DDSCAPS_OFFSCREENPLAIN` and
was installed and run in XP x86 (`vm/test_logs/xp_v2_20261224-083846.log`).
The public result remained `DDCAPS_NOHARDWARE`, zero hardware surface caps,
and unavailable HAL checks; `DrvEnableDirectDraw` still had no trace. The bit
alone is insufficient. The current XP prototype now advertises a narrow
software BLT contract and implements same-format SRCCOPY and color fill for
bounded RGB system-memory surfaces. It registers `DDHAL_SURFCB32_BLT`, reports
the matching ROP and system-memory capabilities, and leaves stretching,
color-key operations, and video-memory surfaces unsupported. It also
registers `Lock` and `Unlock` for validated RGB system-memory surfaces; Lock
returns a checked pointer to the requested rectangle and Unlock completes the
matching no-op synchronization path. Video-memory locks remain unsupported.
A primary-only
linear heap over the mapped scanout framebuffer was then advertised in
`DrvGetDirectDrawInfo`; the XP run `xp_v2_20261224-085431.log` shows this
caused `DrvEnableDirectDraw` and D3D callback-table discovery to run. The
runtime queried D3DCallbacks3 before worker startup, so discovery was changed
to return capability tables without requiring a live worker; actual execution
still requires it. `xp_v2_20261224-090634.log` confirms callback-table return
before worker registration. The latest query trace
(`xp_v2_20261224-091051.log`) shows format enumeration, DX9 caps, DDI version,
and query-count requests reaching the handler, but public DirectDraw still
reports `DDCAPS_NOHARDWARE`; HAL checks return `D3DERR_NOTAVAILABLE` and device
creation fails. The subsequent run `xp_v2_20261224-091918.log` confirms
`D3DCallbacks3` was returned and all queried DDI2 requests succeeded, but
`DirectDrawGetCaps` still reports `DDCAPS_NOHARDWARE` (`0x02000000`) and zero
HAL surface caps. Lock/Unlock were not called because device creation did not
reach surface setup. `DDCORECAPS.ddsCaps` now includes `DDSCAPS_PRIMARYSURFACE`.
The `VIDEOMEMORY.ddsCaps` field lists surface types forbidden from a heap, so
the primary heap excludes offscreen, texture, Z, flip, overlay, and mipmap
surfaces while allowing the primary; this follows the
[Microsoft VIDEOMEMORY contract](https://learn.microsoft.com/en-us/windows/win32/api/ddrawint/ns-ddrawint-videomemory).
The `xp_v2_20261224-093345.log` run confirms that exclusion mask and nonzero
heap extent, but DirectDraw still reports `DDCAPS_NOHARDWARE` with zero surface
caps. That rules out the heap mask alone as the fix. D3D query count is
explicitly zero, adapter-group ID is zero, and deferred AGP awareness is
acknowledged because this path uses no AGP allocations. No D3D context or draw
has yet been reached through the Microsoft runtime.

The XP primary-only heap experiment was not a valid final `VIDEOMEMORY` model.
Microsoft defines the `pvmList` entries as display-memory chunks available for
offscreen allocation. In the runs above, the miniport mapped only the active
scanout allocation; the diagnostic heap described that primary range as free
heap space and did not prove DirectDraw accepted a real offscreen heap.

The opt-in XDDM bundle now builds a separate miniport that reserves 16 MiB
after the largest advertised scanout mode, maps that range, and describes only
that backed range as the DirectDraw heap. The standard miniport build remains
unchanged. The bundle stages XP x86/x64 and Windows 2000 x86 miniport variants;
the Windows 2000 image uses a 5.0 subsystem stamp. The XP x86 miniport/DDI
bundle compiled, passed its XP import-floor checks, and is installed in
`vm/disks/winxp_x32.qcow2`. The Microsoft-runtime probe is queued for the next
logon; guest confirmation that DirectDraw accepts the heap and proceeds to HAL
device creation is pending.

The output target is described by a DirectDraw surface object, whose global
surface record has `fpVidMem`, pitch, width, and height. The XP surface
registry binds its opaque runtime token to the callback's process and
DirectDraw object. The worker receives that token and bounded metadata, never
the process-local `fpVidMem`, and returns pixels through bounded broker result
chunks. Microsoft documents the runtime-version values in
[D3DHAL_CONTEXTCREATEDATA](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dhal/ns-d3dhal-_d3dhal_contextcreatedata),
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
`DDHAL_SetInfo`. The shared block also carries a versioned DirectDraw surface
capability policy from the 32-bit helper to the 16-bit display driver. The tree now has an experimental helper in
`src_win98/nvx_d3d9/`. `WIN98_D3D9_HAL=1` builds and stages it, changes the
helper name to `nvxdd9.dll`, and includes `mesa99.dll`; the default still uses
WINVBE’s `wvbdd32.dll`. The helper publishes `D3DHAL_GLOBALDRIVERDATA`, a
`D3DHAL_CALLBACKS` table, and `GetDriverInfo`. It advertises
`DDHALINFO_GETDRIVERINFO2`, reports the runtime/DX9 DDI versions, and answers
the D3DCAPS8 and D3DCAPS9 queries with the implemented fixed-function subset,
including one stream and a 40-byte maximum vertex stride.
Its DDI2 format queries enumerate RGB565, XRGB8888, and A8R8G8B8. It creates a
Mesa Nine device,
accepts only the D3DHAL runtime version values for DX8 and DX9, and binds
context cleanup to the callback’s application PID. Its `D3DHAL_CALLBACKS3.Clear2`
slot stays NULL as required for DX7 and later; clear is handled through the DP2
`CLEAR` opcode. Its `ValidateTextureStageState` callback asks Nine to validate
the current state and returns the resulting HRESULT and pass count. It
translates a DP2 clear
into Nine and copies the readback into the DirectDraw
target. It handles bounded non-indexed and indexed DP2 triangle lists, strips,
and fans, plus DP2 point batches, line lists/strips, and indexed line lists/strips,
with XYZRHW+diffuse and XYZ+diffuse vertex layouts (each optionally with one
texture coordinate) through Nine. The DX8+ `SETSTREAMSOURCEUM` token is
validated for stream zero and the advertised FVF stride, and non-indexed
`DRAWPRIMITIVE` point, line-list/strip, and triangle-list/strip/fan commands
process one or more draw records in order, with a 1,024-primitive aggregate
limit and bounded vertex spans. Win98 supports the user-memory
`SETSTREAMSOURCEUM` path plus stream-0 system-memory vertex buffers through
`SETSTREAMSOURCE`/`SETSTREAMSOURCE2`; `DRAWPRIMITIVE2` byte offsets are
validated and converted to bounded vertex spans. Inline indexed DP2
records remain supported, and registered system-memory 16-bit or 32-bit index
buffers can be bound with `SETINDICES` for triangle list, strip, and fan
`DRAWINDEXEDPRIMITIVE2` commands. The path checks the index byte range,
`MinIndex`/`NumVertices`, base-offset alignment, and adjusted vertex spans
before submitting. Additional streams remain unsupported.
It
applies DP2 world/view/projection
transforms, mapping the legacy world transform enum to D3D9 world matrix 0. Lines advertise blending only; depth and texture line
caps are not claimed. Both
`INDEXEDTRIANGLELIST2` consumes its `D3DHAL_DP2STARTVERTEX` base, while the
legacy `INDEXEDTRIANGLELIST` uses absolute indices and rejects edge flags.
All indexed draws validate every 16-bit index
against the vertex span, and strip winding is expanded before submission. It now
translates a bounded set of
DP2 render states into `IDirect3DDevice9_SetRenderState`, maps legacy texture
stage address/filter states to Nine sampler states, and forwards supported
texture operations through `SetTextureStageState`. `CreateSurfaceEx` now tracks
surface handles per process and DirectDraw object. The bounded texture path
accepts full-surface RGB `TEXBLT` uploads from system-memory surfaces after the
same RGB-flag, mask, and unsupported-format checks, and binds
the resulting one-level Nine texture through `D3DTSS_TEXTUREMAP`. Triangle draws accept either XYZRHW+diffuse or XYZ+diffuse vertices, each
with or without one two-dimensional UV set, allowing a bound texture to be
sampled. The caps
response now exposes one texture stage, system-memory textures, power-of-two
texture dimensions up to 2048, and point/linear minification and magnification
with wrap/clamp addressing. The legacy D3DHAL global data now exposes the same
texture subset and three explicit pixel formats (RGB565, XRGB8888, and
A8R8G8B8), so the runtime can discover formats before issuing texture commands. `GUID_D3DExtendedCaps`
reports matching one-stage texture-operation limits. Surface removal also
releases any per-context Nine texture created for that handle and clears the
active stage-0 binding. Releasing a surface that is still a context's current
render target clears that context's target pointer; subsequent draws fail
until `SetRenderTarget` binds another live surface. Context creation and
`SetRenderTarget` now require
their target surface handle to resolve to the exact surface pointer registered
by `CreateSurfaceEx` for the same process and DirectDraw object; depth targets
are not accepted as color render targets. When the runtime supplies a matching
16-bit Z surface during context creation, the Nine device enables an internal
D16 depth buffer and accepts depth clears; unsupported Z formats or dimensions
are rejected. Mipmaps, partial blits, video-memory sources, shaders,
and broader vertex formats remain unsupported. Win98 `SetRenderTarget` accepts
only a registered surface with the context's existing dimensions and pixel
format, matching the fixed Nine device and readback allocation created with
the context. Releasing the active target invalidates its context binding, and
the runtime must select another live target before drawing again. The shared
16/32-bit WINVBE
handoff now carries an explicit DirectDraw surface-capability policy: this
helper requests texture surfaces only, while the existing WVBDD32 helper keeps
its previous alpha, depth, and mipmap defaults. The DP2 parser has a
3,072-vertex limit.
The callback checks command-buffer offset/length against the DirectDraw
surface's allocated byte count with overflow-safe subtraction bounds. Surface
pitch, dimensions, and total allocation size are checked
before readback copies; DP2 clear flags permit target and D16 depth clears
only when that context owns a validated Z surface. Opaque context handles are checked against the calling process's
live list before dereference. Because the helper DLL uses shared PE data, its
context lists and heaps are now stored in PID-owned slots; it never traverses
another process's private pointers. Process detach clears the slot and reclaims
its heap without calling Mesa under the loader lock. The callback/context path
uses a per-context busy gate for draw, clear, render-target changes, and
context teardown. Surface release waits for active context calls, removes the
surface from the registry before invalidating target/texture bindings, and
context creation holds a registry reference until its context is published or
rolled back. This keeps the shared process-state lock around table changes
rather than Mesa calls. Concurrent destroy requests currently return
`DDERR_WASSTILLDRAWING` and must be retried by the runtime. The helper compiles as a
32-bit PE DLL and has had its first Win98 runtime probe (2026-12-24,
`vm/test_logs/win98-20261224-014304.attempt1.log`). The probe found
`msd3d9.dll` loaded and one adapter, but zero X8R8G8B8 modes; both
`GetDeviceCaps(HAL)` and `CreateDevice(HAL)` returned
`D3DERR_NOTAVAILABLE`. Callback tracing was disabled on the guest build, so
runtime dispatch remains unverified. The updated probe also records the module
owning `IDirect3D9::GetAdapterCount`, which distinguishes a loaded runtime alias
from the implementation behind the returned COM object; that probe has not yet
run in Win98.
Build with `NVX_WIN98_D3D9_TRACE=1` to capture the helper's bounded
`DriverInit`, `GetDriverInfo` GUID/size, context-create, and draw-entry records
in `C:\test_accel\win98\nvxdd9_trace.log` on the next guest run. The traced
DLL builds and passes the Win98 import-floor audit. It was uploaded directly
from `build/cache/nvx-win98-d3d9/nvxdd9.dll` into the stopped guest; its
SHA-256 matches the installed helper. The later opt-in build refreshed
`dist_win98/nvxdd9.dll` with tracing enabled; this diagnostic staging DLL is
not intended for the release package.
The later Win98 run `vm/test_logs/win98-20261224-020234.attempt1.log` passed
the separate Gallium Nine 60-frame triangle test, but did not run the
Microsoft-runtime one-shot probe and therefore adds no DDI-dispatch evidence.
The rebuilt Microsoft-runtime probe now also records
`GetAdapterDisplayMode` dimensions/format/refresh and
`CheckDeviceType(HAL,current-format)` to distinguish missing mode enumeration
from a device-type refusal. The Win98 runner writes the per-executable
`D9Switcher` value `halprobe.exe=system` immediately before launching it, so
the probe selects the preserved `msd3d9.dll` backend while the separate Nine
smoke test retains its explicit `nineforce` route. Five subsequent VFIO
attempts on the updated Win98 image were empty-log launches because
`/dev/vfio/13` was owned by the active NT4 guest; the probe remains queued and
has not run yet. The later run `win98-20261224-022154.attempt1.log` did run the
one-shot and confirmed `msd3d9.dll` ownership, but again found zero
X8R8G8B8 modes and `GetDeviceCaps(HAL)` / `CreateDevice(HAL)` returned
`D3DERR_NOTAVAILABLE`. The guest helper was built without DDI trace, so this
run still does not establish whether `DriverInit` or a callback was reached.
The traced run `win98-20261224-023346.attempt1.log` again selected
`MSD3D9.DLL` and returned zero X8R8G8B8 modes; no DDI trace file appeared.
With `[WINVBE] Debug=1`, the follow-up
`win98-20261224-023803.attempt1.log` explicitly reported `DIB engine: not
used ... ini=0`. `dd_possible()` requires `dibeng_on`, so this guest
configuration prevents the 16-bit display driver from advertising its
DirectDraw/D3D HAL at all. The existing updater has an opt-in
`NVX_WIN98_DIB_ENGINE=1` setting; use it for this D3D prototype because the
normal GDI test image defaults to `DibEngine=0`. A run with `DibEngine=1` is
queued in the guest, but the next VFIO attempts were empty because another
NT4 QEMU had reacquired `/dev/vfio/13`; callback dispatch is still pending.
The Win98 run `win98-20261224-024815.attempt1.log` confirmed `DIB engine: on`
but still returned zero modes and `D3DERR_NOTAVAILABLE`; no helper trace file
or `DD HAL` message appeared. The `Control` log did show `DCICOMMAND`, so the
next diagnostic needs its command version and ID to determine why the
DirectDraw HAL negotiation does not reach `DDGET32BITDRIVERNAME`. A debug-only
version/command record is now in `src_win98/winvbe_drv/enable.c`; the rebuilt
driver and trace helper are installed with matching hashes, and the one-shot
probe is queued again. An NT4 QEMU currently owns VFIO, so that build has not
yet had a guest run. The queued `halprobe.exe` was expanded to call
`DirectDrawCreate`/`GetCaps` first and log hardware/HEL caps before it calls
`Direct3DCreate9`; the Win98 subsystem/import-floor audit passed. This will
show whether DirectDraw exposes the D3DHAL independently of the D3D9 runtime's
zero-mode result.
The 2026-12-24 Win98 run `win98-20261224-051241.attempt1.log` used the
newly rebuilt HAL/VxD package with `[WINVBE] DibEngine=1`. DirectDraw created
an object and returned caps, but the Microsoft runtime still enumerated zero
X8R8G8B8 modes, returned zero width/height/format from
`GetAdapterDisplayMode`, and failed HAL `CheckDeviceType`, `GetDeviceCaps`,
and `CreateDevice`. This package did not have `NVX_WIN98_D3D9_TRACE=1`, so it
does not establish whether the helper's `DriverInit` or `GetDriverInfo` ran.
The traced helper was rebuilt separately and passed the Win98 import-floor
audit; it is staged in `dist_win98/nvxdd9.dll` for installation after the
current Win98 VM exits.
Context lifetime, surface mapping, remaining D3D state translation, and
present behavior still need runtime validation before it can be called a
usable D3D9 HAL. The Win98 Nine bundle
uses a Win98-specific Mesa build that omits optional process/thread CPU-time
reporting because Win98 does not implement `GetProcessTimes` or
`GetThreadTimes`; the generated D3D9 load chain (`d3d9.dll`, `wined9.dll`,
`wined3d.dll`, and `mesa99.dll`) is checked against the Win98 import floor.

The 2026-12-24 run `vm/test_logs/win98-20261224-151120.attempt1.log` passes the
Gallium Nine 60-frame triangle test: `mesa99.dll` reports a Zink Vulkan device
on NVIDIA, `CreateDevice(HAL)` succeeds, and the test reports
`PASS-D3D9-60-frame-triangle`. NVX logs completed copy-engine batches with
matching source and scanout hashes. This verifies the Mesa Nine/Zink render
and present route only. The runner then launched 3DMark03; it did not enter
the Microsoft-runtime one-shot branch (`ms-runtime-once.txt`), so this run
adds no Microsoft D3D9 callback-dispatch evidence. Keep the two results
separate when reporting Win98 status.
After that session exited, the Win98 disk was prepared offline for the
Microsoft-runtime probe by removing the runner completion marker and creating
`C:\\test_accel\\win98\\ms-runtime-once.txt`. The five-attempt autoretry run
`vm/test_logs/win98-ms-runtime-20261224-151640.attempt1.log` through
`attempt5.log` did not boot: every serial log was empty because the NT4 VFIO
guest owned `/dev/vfio/13`. The one-shot marker remains queued in the Win98
image; do not interpret these launches as DDI results.
The Win98 disk still contained the non-traced helper at both
`WINDOWS/SYSTEM/nvxdd9.dll` and `DRIVERS/NVX/nvxdd9.dll` (SHA-256
`204fcdebe5f1372487741e19bd54cd3b9e16120ab0624ee13dd73f331acbfb99`), so
those failed launches could not have produced callback-entry traces even if
the guest had booted. While the Win98 image was offline, both copies were
replaced with `build/cache/nvx-win98-d3d9-trace/nvxdd9.dll`; the guest copies
now match its SHA-256
`177cc3fed40d1905c73db90463f4c4f001482d831535d82a35fa80c601a4d66e`. The
Microsoft-runtime one-shot marker remains queued. The active NT4 VM still
owns `/dev/vfio/13`, so the traced helper has not yet run in the guest.
The `WIN98_D3D9_HAL=1` display build still expects that bundle to be staged
first.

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

The VxD surface available for that adapter is specific: DIOC `0x0001` reports
head 0's physical LFB and active width/height/pitch/bpp, and the miniport ABI
has a bounded `NVX_3D_PRESENT_COPY` operation for copying an owned client
buffer to scanout. The DIOC validator now admits fixed-size
`IOCTL_NVX_3D_MAP_BUFFER` requests as well as client open, buffer allocation,
and present-copy. The miniport ties the mapping to the caller's client token
and process context. This opens the transport needed for an FBHDA adapter to
allocate/map a GART staging buffer and implement `FBHDA_swap` with
present-copy; it does not itself provide the VMHAL framebuffer mapping or the
adapter. Filling `FBHDA_t` with the physical LFB address alone is still not a
usable VMHAL framebuffer mapping.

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

## Velocity project comparison

Velocity9x is useful as a Win98 architecture reference, but it is not a
drop-in DDI implementation. Its 16-bit display driver translates Windows
DDI structures into project-owned contracts; its mini-VDD owns mappings and
synchronisation; and its Direct3D HAL, OpenGL ICD, Glide and 3DCIF front ends
share a chip-family render core. This is the right general pattern for a
9x port: keep the Microsoft callback ABI at the edge, normalize it to a
small internal command/resource contract, then use a Mesa-backed NVX adapter
as the render backend. The important distinction is that Velocity9x's core
is mostly its own hardware engine implementation, whereas this project wants
Mesa to remain the translator. Reuse the boundary and capability discipline,
not its chip command backends. See the
[Velocity9x architecture](https://velocitydrivers.org/docs/architecture/).

VelocityNT is a useful XP-era display/DirectDraw reference, but its published
3D interfaces are still planned; there is no released Direct3D DDI
implementation to transplant. Its layout matches the basic Windows 2000/XP
split we already have: a Video miniport for discovery/modes/memory, a kernel
display driver for GDI and DirectDraw, and later render/OpenGL/Glide
components. Its emulator milestone sequence is useful evidence for ordering
our own gates, while its current physical-hardware phase also reinforces that
emulator and hardware results must be reported separately. The useful lesson
for our D3D path is the boundary: keep XDDM's
kernel display callback as the Microsoft runtime-facing adapter, use
project-owned bounded messages for work sent to a user-mode Mesa worker, and
keep OpenRM/NVX ownership in the existing miniport/winsys. That is already
the direction of `src_disp/xddm_d3d9/`; the remaining work is expanding its
runtime/resource coverage and validating the broker under XP/2000. See the
[VelocityNT architecture and status](https://velocitydrivers.org/velocitynt/).

This means VelocityNT is useful as a project-structure and milestone reference,
not as a D3D9 implementation source. Its public status page currently reports
Windows 2000 SP4 x86 emulator gates through GDI/DirectDraw and XP SP3 emulator
coverage for those same gates; it lists 3D interfaces as planned. In contrast,
NVX already has an experimental D3D9 HAL callback table and a Nine worker
broker, so its immediate missing proof is runtime discovery and callback
dispatch on XP. Keep the VelocityNT-style separation of miniport, display
driver, family backend, and render core, but adapt the D3D9 HAL to this
project's existing Mesa/Nine transport rather than adding a parallel backend.

This reinforces the OS-specific plan: use VMHAL9x's actual DDI 8 front end as
the Win98 reuse candidate, use the existing XP XDDM D3DHAL callback plus the
broker as the XP/2000 front end, and share only normalized state/draw
operations and policy below those adapters. NT4 remains a separate legacy
display/OpenGL target; it is not a DX9 runtime target.

For each OS path, progress independently through:

1. Runtime loads the driver and obtains truthful capabilities.
2. Context and render-target create/destroy work across process teardown.
3. Clear and one triangle produce a GPU submission and a verified readback.
4. Present reaches the physical scanout path.
5. Resource churn, textures, depth, and synchronization are validated before
   widening capabilities.
6. The experimental XDDM and Win98 paths now advertise
   `D3DDEVCAPS_HWTRANSFORMANDLIGHT` with normal-bearing FVF layouts, material/light
   DP2 state, and bounded `VertexProcessingCaps`. Validate that each Microsoft
   runtime actually submits and renders this path before treating the capability
   as supported.

Passing a build or runtime capability query alone is not evidence of hardware
rendering. Record the runtime version, callback sequence, Mesa renderer, NVX
submission/fence evidence, and scanout/readback result separately for each OS.
