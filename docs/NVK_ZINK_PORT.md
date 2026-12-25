# NVK + Zink port (prototype / design)

Status: **prototype renders on hardware on XP x64 (RTX 3070, Zink GL 4.6 on NVK); other OSes untested.**

Proven (all on the Debian host, runtime checks under Wine):
- NVK + NAK (Rust) + the NVX `nvkmd` backend cross-build to
  `libvulkan_nouveau.dll` for **x86_64** (XP x64/Vista+/Win7), **i686** (XP x86,
  WoW64) and **i586** (NT4/Win9x, no SSE: zero xmm references in NAK) with
  `build/build_nvk_win.sh [x64|x86|x86-9x]`, using the project's mingw-w64 and
  the rust9x GNU std (`build/build_rust9x_gnu_std.sh`).
- `test/nvk/nvk_icd_smoke.c`: the x64 ICD loads, negotiates interface v5,
  `vkCreateInstance` succeeds and `vkEnumeratePhysicalDevices` returns 0 devices
  cleanly (no NVX adapter under Wine).
- All three DLLs pass the smoke test under Wine. The 32-bit builds use
  `-Wl,--kill-at` (plain `vk_icd*` export names); the i586 build uses
  `-Dsse2=false` and contains only 3 SSE instructions (Mesa's runtime-dispatched
  SSE4.1 memcpy; run NT4 with `GALLIUM_OVERRIDE_CPU_CAPS=nosse`).
- The DLL imports only KERNEL32/USER32/GDI32/WS2_32/msvcrt; the XP-unsafe
  `GetTickCount64` import is replaced by the repo's `nvx_win32_xp_tick.c`.
- Miniport side (`NVK_EXEC` 0x260 / `NVK_WAIT` 0x261, escapes 0x8020/0x8021,
  caps `NVX_3D_FEATURE_NVK_EXEC`) is implemented in `src_driver` and forwarded
  by the XP/NT4, Win98 and WDDM paths; `make -C src_driver check` and the
  `full full32` builds pass.

NOT proven: any run on a real adapter. The GPFIFO kick, the kernel tail push
placement (channel backing 0xa000..0xe000 was found unused by reading, not
measured), whether the client VA space is private to the RM client, and the
whole pdev/dev_info path are TODO(hw). Zink, WSI and the Windows loader/ICD
registration are not done. Untested on real XP/NT4/9x.

Reproduce: `tools/nvk_probe.sh` (native host proof), then
`build/build_rust9x_gnu_std.sh` once, then `build/build_nvk_win.sh <arch>`.
rust9x 1.100.1 is in `~/.local/rust9x` (see the build scripts for the layout).

## Idea
The macOS NullMoth driver (as publicly described; I have not read its source)
ports NVIDIA's open RM to the host OS and puts NVK under a Metal->SPIR-V
frontend. Same shape here: OpenRM 535 + GSP is already ported (miniports,
VxD, WDDM KMD); replace the nouveau/nvc0 *Gallium* path with
`app GL -> Zink -> NVK -> nvkmd_nvx -> NVX escapes -> OpenRM` and let
Gallium Nine (D3D9) sit on Zink too, since Nine is driver-agnostic Gallium.
Payoff: one maintained Vulkan driver (Mesa's) instead of our nvc0 fork-by-shim,
and Ampere/Ada features nvc0 never had.

## The seam: nvkmd
NVK's only kernel dependency is `src/nouveau/vulkan/nvkmd/`. Upstream has one
backend (`nouveau/`, DRM VM_BIND + EXEC). `nvkmd_nvx.c` is a second backend
mapped onto escapes that **already exist** (`src_*/nvx_winsys.h`):

| nvkmd op | NVX primitive | exists? |
|---|---|---|
| alloc_mem / free | `NvxWinsysOpenRmAllocMemory` / `FreeObject` | yes |
| mem map | `NvxWinsysOpenRmMapMemory` | yes |
| alloc_va | user-mode `util_vma_heap` over one NV50_MEMORY_VIRTUAL (`OpenRmAllocVirtual`) | yes |
| va bind / unbind | `OpenRmMapMemoryDma` / `UnmapMemoryDma` (fixed offset) | yes (needs sparse/null-page handling) |
| ctx exec | `NvxWinsysNvkExec`: GPFIFO entries by GPU VA + GPPUT kick | yes (ABI/miniport/winsys done; hardware TODO) |
| ctx sync / wait | `NvxWinsysNvkWait` on channel fence | yes (reuses the fence slot) |
| timeline sync | `vk_sync_type` over channel semaphore | **NO** |
| pdev dev_info | `NVX_3D_QUERY_CAPS` + RM GPU-info controls -> `nv_device_info` | partial |

## Why the current kernel ABI is not enough
`NVX_ESCAPE_3D_SUBMIT_BATCH` is NVC0-shaped: kernel-assigned per-buffer GPU VAs,
buffer reference + relocation lists, kernel-side validation. NVK expects an
explicit client-managed VA space and raw pushbuffers addressed by VA. So the
miniport needs a second submit path (`NVK_EXEC`) with only: entry-count cap,
VA-inside-client-VA-space check, channel ownership. Per-client VA isolation
(RM VA space per client) is what makes skipping command validation acceptable,
same trust model as nouveau EXEC. Channel creation (`OpenNouveauChannel`)
already allocates GR+compute classes; NVK additionally wants a COPY engine
channel and a dedicated bind path (not needed: RM binds are synchronous).

## Hardware bring-up (XP x64, RTX 3070, 2026-12-23)
`C:\nvx_renderer.txt`=zink, `nvxogl64.dll` built with `NVX_MESA_ZINK=1`, `nvx_nvk.dll` in system32.
Diagnostics written by the guest: `C:\nvx_zink.log` (bridge), `C:\nvx_zink_trace.log`
(Zink screen/instance failure sites and line stages), `C:\nvx_nvk.log` (pdev/CreateDevice
stages, allocs, binds, execs), `C:\nvx_push.bin` (first pushes; decode with
`nv_push_dump.exe` from the NVK cross build under Wine, see `tools/decode_nv_push.py` for the
record format), `C:\nvx_crash.log` (faulting module+offset, stack words in our DLLs).

Fixed on the way to `zink_create_screen OK`:
1. NVK's ICD entry has no `vkEnumerateInstanceLayerProperties`; Zink required it (now: zero layers).
2. `sync_types[0]` was NULL (crash in `nvk_upload_queue_init`): a CPU sync type
   (`nvx_cpu_sync_type`, binary+timeline, polled, GPU_WAIT+WAIT_PENDING -> ASSISTED timeline mode)
   is correct because every submit completes on the CPU before its signals are written.
3. NVOS02 `AllocMemory` with class 0x40 returns a whole-FB/dummy handle, not VRAM:
   memory is now `RmAlloc` (NVOS21) of `NV01_MEMORY_LOCAL_USER`/`NV01_MEMORY_SYSTEM` with
   `NV_MEMORY_ALLOCATION_PARAMS`, and each mem gets a VA + bind like the upstream nouveau backend.
4. Binds passed `flags=1` (= ACCESS_READ_ONLY) and no `dmaOffset`: now
   `NvxWinsysOpenRmMapMemoryDmaAt` (PAGE_SIZE_4KB | DMA_OFFSET_FIXED at NVK's VA); unbind tracks the
   bound memory handle (RM unmap needs it).
5. The init push stalled with no fault: `NVK_MME_SET_PRIV_REG` (`SET_FALCON04` + spin on MME scratch
   `FALCON_0`) never completes on the OpenRM GR channel. Both users (helper-invocation loads,
   OOR-address exception mask) are now opt-in via `NVX_NVK_PRIV_REG=1`. TODO: do these writes
   through RM (regops) or find why the FECS method is not answered.
6. The VA space is shared with other RM clients/processes: a fixed client window collided with a
   previous process's mappings. The heap is now an RM-reserved `NV50_MEMORY_VIRTUAL` range
   (32 GiB, inside [4 GiB, 2^40)).
7. Classes come from the miniport's channel lease (`NouveauObjectBindings`), not a table
   (GA10x is AMPERE_B / COMPUTE_B / DMA_COPY_B).
8. WGL MakeCurrent crashed in `zink_kopper_displaytarget_create` (NULL `vkCreateWin32SurfaceKHR`:
   NVK exposes no surface extensions here). For NVX, stw no longer treats the screen as kopper-Zink
   (`stw_dev->zink=false`), so plain render targets are presented by `wgl_present`'s CPU readback +
   `StretchDIBits`; the nvc0 GPU-present attempt is skipped for Zink screens.
9. PTE kinds: NVK's images bind VAs with kinds (3 = S8Z24 depth, 6 = generic block-linear) and the
   first frame's submit wedged GR (DEVICE_LOST, no fault visible). RM applies a kind per virtual
   object (`NVOS46_FLAGS_PAGE_KIND_VIRTUAL`), so kinded VAs get their own `NV50_MEMORY_VIRTUAL`
   with the miniport depth-BO attrs.
Status (XP x64, `test_gpu_accel`): `GL_RENDERER = zink Vulkan 1.4(NVIDIA GPU 2488 (NVX) (NVK NV174)
(MESA_NVK))`, GL 4.6 compat, Mesa 25.1.6. With fix 9: `[OPENGL_RESULT] RENDERED`, 300 frames in
10.5 s (28.5 FPS, CPU readback present), centre pixel 0,255,0, FBO/PBO proof OK, ~15k exec fences
with 0 timeouts. wglgears seen rendering on the physical monitor (camera). The later nvc0
"TEST 3D" sections of `test_gpu_accel` (bounded C797 clear submit) still FAIL in the same run;
fixed since (client-channel clears, see below).

Performance pass (XP x64, same hardware): wglgears 230 -> ~3100 FPS, `test_gpu_accel` 27 -> 42 FPS,
all tests PASS. Changes in `nvkmd_nvx.c`: (a) the per-submit `C:\nvx_nvk.log` fopen/fclose is gone
(logging is opt-in: `NVX_NVK_LOG=1` or `C:\nvx_nvk_log.txt`; lines with FAIL always log);
(b) queue signals no longer block: a vk_sync point is pending on the exec fence and resolves when
NVK_WAIT (timeout 0 = query) reports it retired; CPU waits block in the miniport on the needed fence
instead of `Sleep(1)` polling; exec ctxs wait only for *submission* of points on the shared in-order
channel; (c) GART is mapped cached (snooped) and BAR1 VRAM WC instead of WC/UC
(`NVX_NVK_LEGACY_CACHING=1` restores the old attributes; refused attributes fall back).

Zero-copy present (XP x64 run xp15, 2026-12-23): wglgears ~3100 -> 7800-9000 FPS, `test_gpu_accel`
42 -> 52 FPS, all tests PASS, gears seen on the physical monitor (camera). `wgl_present` for Zink
(`src/gallium/targets/wgl/wgl.c` in the Mesa fork) GPU-copies the back buffer into one of two >= 4 MiB linear staging
buffers (dedicated VkDeviceMemory, offset 0), waits for the Zink fence, and hands the memory to
`nvx_nvk_present_import` (nvx_nvk.dll export). That registers NVK's RM memory as a miniport GART BO
(`NVX_ESCAPE_3D_IMPORT_RM` / `IOCTL_NVX_3D_IMPORT_RM`). Then `nvx_wgl_present_gpu_buffer` sends the
clipped PRESENT_BATCH, so the copy engine copies to scanout. No CPU readback and no GDI blit. Any
failure falls back to the readback path; after 8 failures in a row the zero-copy path turns itself
off. `NVX_ZINK_READBACK_PRESENT=1` forces readback.

## Known gaps in the prototype (all marked TODO in code)
- Sync is CPU-side (`nvx_cpu_sync_type`): correct, but serialises queues.
- Memory: PTE kinds go through per-VA `NV50_MEMORY_VIRTUAL` objects (fix 9); sparse still TODO,
  sysmem is write-combined, no sparse null page,
  GPU timestamp, VRAM usage, no replay/BDA capture (`ALLOC_FIXED` refused).
- `signal` / `wait` do CPU waits: correct but serialises queues.
- Meson wiring, Windows source changes and the `nvkmd_nvx` backend are commits on the Mesa fork
  (`submodules/mesa`, https://github.com/sanjayseshan/mesa branch `nvx/26.3` = Mesa 26.3.3, commits
  "nvx: NVK for legacy Windows" and "nvx: NVK: adapt the NVX nvkmd backend to Mesa 26.3");
  `build/build_nvk_win.sh` builds that tree out of tree. The i586 Win9x/NT4 import fallbacks are
  the fork's `-Dnvx-legacy-compat=true` option. Mesa 26.3 needs host `mesa_clc`/`vtn_bindgen2`
  built from 26.3 (`~/.local/mesa-clc-26.3/bin`, override with `NVX_MESA_CLC_BIN`); NVK on
  Windows builds without libelf (no VK_NVX_binary_import).

## Blockers / open items
1. ~~Rust toolchain~~ solved: rust9x 1.100.1 plus its GNU targets
   (`{i586,i686,x86_64}-rust9x-windows-gnu`, known to the compiler but shipped
   without std) built from source with `-Zbuild-std` by
   `build/build_rust9x_gnu_std.sh`. 32-bit GNU also needs `rsbegin.o/rsend.o`
   (rtstartup), compiled by the same script. The rust9x community releases are
   MSVC-only; GNU is what lets NAK link with Mesa's mingw C.
2. ~~Rust vs. our OS floor~~ builds for all three flavours. Still to prove at
   runtime on real XP/NT4/98: NAK's float code on i586 (x87; rust9x warns
   non-SSE2 float is unsound, rust-lang/rust#114479), the allocator (rust9x
   advises dlmalloc on 9x), and `unicows` for 9x/Me (`-Zunicows=no` is used now).
3. **Vulkan loader + WSI.** The DLL has no WSI that works on XP-class OSes yet:
   Mesa's win32 WSI is D3D12-oriented (DirectX-Headers are pulled in only to
   compile). A GDI-blit present path is needed, and Zink-on-WGL needs
   `vulkan-1` or direct ICD linking.
4. **Zink integration (screen creation works on XP x64 hardware; no rendering yet).** Zink is built into the
   Nine UMD and the WGL ICD and drives NVK in its own DLL:
   - The fork's Zink loader change (commit "nvx: Zink-on-NVK loader, present and legacy-Windows fixes"): `-DNVX_NVK_DLL="nvx_nvk.dll"` loads the NVK ICD
     and uses its `vk_icdGetInstanceProcAddr` (no `vulkan-1.dll` on 98/NT4/XP); `-DNVX_STATIC_NVK`
     links NVK into the same image instead (`GALLIUM_DRIVERS=zink build/build_nvk_win.sh`).
   - NVK exports `nvx_nvk_set_transport(escape, opaque)`; the WDDM UMD hands it its D3DKMTEscape
     transport before `zink_create_screen`. The XP/WGL ICD uses NVK's display-DC transport.
   - Renderer: `NVX_RENDERER=nvc0` (default, unchanged) | `zink` | `auto`. A missing `nvx_nvk.dll`
     or a failing Zink screen falls back to nvc0.
   - Builds: `NVX_NINE_ZINK=1 build/build_wddm_nine64.sh` (separate `*-zink-*` Mesa trees),
     `make -C src_wddm build/nvx_umd64_zink.dll build/nvx_umd32_zink.dll`,
     `build/build_mesa.sh --arch x64|x86 --os xp|nt4|win98 --zink 1` (-> `build/cache/zink_icd/`),
     `build/build_zink_matrix.sh` builds, audits and stages every target below in `build/cache/zink_preview/<os>/`.
   - Present for Zink (WDDM UMD): the Nine render target is read back through a gallium transfer into
     the source allocation and the KMD's regular present blits it (CPU readback, no copy engine; the
     nouveau-BO `NVX_ESC_PRESENT_GPU` path is nvc0 only). The WGL ICD keeps its own present path (untested with Zink).
   - Verified: all binaries link; `test/nvk/nvk_icd_smoke.c --fake-transport` (Wine, x64+x86) proves the
     transport hand-off reaches NvxWinsysInit. On hardware (XP x64): Zink creates its screen on NVK,
     NVK_EXEC runs NVK's context-init push (see "Hardware bring-up"). Not verified: rendering.
5. **Footprint.** NVK + NAK + Zink in a 32-bit WoW64 DLL on a 2 GB guest; the
   Win7 DWM working-set limit (event 9024) already bit softpipe at ~590 MB.
   The x64 ICD DLL is ~23 MB.

## Next steps
1. Run pdev bring-up on hardware: `vkEnumeratePhysicalDevices`
   should report the RTX 3070 in the Win7 x64 guest (`test/nvk/nvk_icd_smoke.c`).
2. First compute/clear submission through `NVK_EXEC` on hardware (TODO(hw) list
   above), then a Vulkan triangle with a GDI-blit WSI.
3. Boot the Win7 guest with `build/cache/zink_preview/x64/*` and `NVX_RENDERER=zink`; first goal: `vkEnumeratePhysicalDevices` sees the GPU, then a Nine clear/triangle through NVK_EXEC.
4. Package into the WDDM/XP dist trees and the installer; ICD registration.

## OS / arch matrix (`build/build_zink_matrix.sh`)

| Stage dir | OS | NVK DLL (`nvx_nvk.dll`) | Consumer |
|---|---|---|---|
| `vista7-x64` | Vista/7 x64 (WDDM) | x64 | `nvx_umd64_zink.dll` (Nine UMD) |
| `vista7-x86` | Vista/7 x86 + WoW64 | x86 | `nvx_umd32_zink.dll` |
| `xp-x64` | XP x64 / 2003 x64 | x64 | `nvxogl64.dll` (WGL ICD) |
| `xp-x86` | XP x86 / 2000 | x86 | `nvxogl32.dll` |
| `nt4` | NT 4.0 | x86-9x (i586, no SSE) | `nvxogl32.dll` (NT4 build) |
| `win98` | 98 SE / Me | x86-9x | `nvxogl32.dll` (Win98 DIOC build) |

- `tools/audit_pe_imports.py` fails the build if a DLL imports an API its floor OS lacks (Vista+ APIs on XP/NT4/98,
  Win9x/NT4-missing kernel32/user32/msvcrt entries). The x86-9x NVK DLL links `patches/mesa9x/nvk/nvx_legacy_compat.c`
  (runtime-resolved VEH, GetConsoleWindow, GlobalMemoryStatusEx, SwitchToThread, monitor APIs...), so one DLL serves NT4 and 9x.
- Known gaps: Nine on XP x86/NT4/98 (`mesa99.dll`, older Mesa tree) is not wired to Zink and stays on nvc0;
  Win9x/Me needs `unicows.dll` for the 26 kernel32 `*W` calls rust9x std makes (`-Zunicows=no` today);
  NT 3.1 has no 3D; Win2000 uses the XP x86 files; Vista/7 x64 is the only target with a boot-tested KMD.
- Only syntax, link, import and Wine smoke checks exist for every row; no row has run NVK on a GPU.
