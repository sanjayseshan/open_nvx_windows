# Working notes for contributors

## Targets

- Current driver goal: build the XP miniport around upstream OpenRM 535 and upstream NVKMS behavior, replacing GA104-specific handwritten initialization and display assumptions.
- Support target: broadly cover upstream-supported Turing, Ampere, and Ada devices through shared RM policy and minimal OS compatibility shims. Keep optional features disabled unless required for the core path.
- Runtime milestones are distinct: device initialization and performance state; working 2D presentation; GPU submission and 3D application rendering. Report build success, GPU submission, and rendered output separately, and do not claim broad support from one Ada/Ampere device test.
- Windows XP x64, including x86 applications through WoW64.
- Native Windows XP x86 (not a separate WoW64 target).
- Experimental single-monitor Windows 98 SE.
- Release packaging entrypoint: `./package.sh`; it builds all three targets and writes three ZIPs under `release_packages/`. Packaging uses explicit allowlists and excludes VNC setup.

## Build and test

- XP miniport: `make -C src_driver full full32`.
- XP display DDI: `make -C src_disp NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 all`.
- XP Mesa and WineD3D/Nine build commands are in `build/build_mesa_xp64.sh`, `build/build_wined3d_xp.sh`, and `build/build_d3d9_nine.sh`. `test/` contains test cases and test infrastructure; machine-specific VM automation belongs in ignored `vm/automation/`.
- Win98: source `src_win98/owenv.sh`, run `src_win98/build.sh`, then `build/build_win98_nine.sh` for the optional Nine runtime.
- VFIO test runners are machine-specific and live under ignored `vm/`; they are not included in a fresh clone. When present, use `NVX_AUTO_RETRY=1` for hardware runs. XP full test: `NVX_AUTO_RETRY=1 NVX_GR_CHANNEL_PROBE=1 NVX_GR_PROMOTE_PROBE=1 NVX_GR_SUBMISSION_PROBE=1 ./vm/test_full_driver.sh`. Win98: `NVX_AUTO_RETRY=1 ./vm/run_vfio_win98_autoretry.sh`.
- Check that no QEMU process owns a guest before changing its disk image. Never modify a guest image while its VM is running.
- For XP VFIO retries, use `NVX_AUTO_RETRY=1` and allow at least five attempts for empty-log boots. Retry only when the serial log is empty; a shutdown or reboot after serial output ends the run. Soft shutdown may time out; after the configured grace period the runner may force QEMU off through its monitor.
- Hardware cursor routing follows the primary/secondary NVKMS mode-set mapping: both connected DpyIds use `NvkmsDispHandles[0]`, with the secondary DDI targeting API head 1. Keep cursor hotspot/visibility/active state per PDEV. A visible zero-by-zero cursor-image IOCTL is a visibility restore using the existing surface and must not be rejected as a malformed image.
- OpenRM/NVKMS success and DP pre/post-set completion prove only the modeset transaction. Confirm actual scanout with framebuffer readback and physical monitor output; keep GDI/remote captures separate from physical-output evidence.
- For OpenRM-managed NVKMS scanout allocations, use OpenRM `MapToCpu`/`UnmapFromCpu` against the GPU subdevice handle, matching upstream `nvkms-surface.c` even when the RM memory object is device-owned. On the XP VFIO RTX 3070, BAR1 CPU writes did not update the RM allocation. Mapping via the device handle also read stale zeros; mapping via the subdevice made the upload and RM readback hashes match. Revalidate on other generations before generalizing.

## Porting conventions

- Prefer upstream Nouveau/OpenRM/Mesa/Wine behavior and small compatibility shims.
- Keep project-specific patches outside submodules (`patches/mesa9x/project/`, `patches/`, `patches/wine9x/project/`). Do not discard or reset modified submodule work; inspect it and preserve it.
- Keep `notes/handoff.txt` short and current: status, latest relevant log, known blockers, and next actions. Replace stale status instead of appending history.
- Record confirmed failures and fixes in both `AGENTS.md` (durable workflow/contributor guidance) and `notes/handoff.txt` (current run status); revise conclusions when later instrumentation narrows or disproves an earlier hypothesis.
- Separate build success, GPU submission evidence, and successful application rendering in reports. A renderer string or smoke test alone does not prove a complete accelerated application path.
- Win98 3D and Gallium Nine remain experimental; do not describe them as generally reliable.

## Release hygiene

- Package from explicit file allowlists. Never archive `dist_full/` wholesale. VM files, logs, VNC setup, and custom benchmark automation are local-only under ignored `vm/`; release packages must exclude them.
- Do not publish, push, or create a release unless the user explicitly requests it.

- Cursor visibility restores (zero width and height) must preserve the uploaded cursor pixels in NVKMS; clearing the shared surface on restore makes the pointer invisible after screen transitions.
- For split-display cursor handling, `DrvMovePointer` treats negative X as the off-PDEV sentinel. `DrvSetPointerShape` must mirror that behavior: upload a changed shape to the shared cursor allocation while keeping that head hidden, then show it when pointer movement returns to the PDEV. Showing the shape before processing a negative-X position can leave a clipped cursor fragment at the secondary display's top-left. NVKMS hidden shape updates may copy pixels but must submit a null surface handle for that head; zero-size visibility restores reuse the stored image.
- The fix was installed to the RTX 3070 XP x64 guest and the user confirmed no artifact appeared while moving the pointer between the two displays (`vm/test_logs/cursor-retest-20261207.log`).
- Offline driver updates must preserve the guest boot configuration. The former `/usepmtimer` updater accidentally appended a switch to the `default=` ARC path; the guest subsequently required boot repair.

- RTX 3070 XP x64 two-display cursor visibility confirmed by the user in `vm/test_logs/xp_v2_20261207-131314.log`: secondary requests target API head 1, PDEV state is independent, and visibility-only restores preserve pixels. Installing the built files onto the offline guest disk was necessary; attaching a new ISO alone did not update the running driver.

- Direct WGL scanout presentation must enumerate the system visible region. GetClipBox bounds can equal the full client rectangle even when foreground windows create holes; using those bounds for an unclipped whole-frame shortcut overwrites partial overlaps. Empty visible regions should complete without a copy.

- User confirmed partial foreground-window overlap works on the RTX 3070 XP x64 guest after installing the rebuilt x64/x86 ICDs with system-region clipping (`vm/test_logs/xp_v2_20261207-132227.log`).

- Nine fullscreen mode changes must propagate ChangeDisplaySettingsA failures instead of returning S_OK with unchanged desktop dimensions; compare only DEVMODE fields selected by dmFields. A successful Present/GPU submission alone does not prove 3DMark scene pixels rendered.

- One sampled x86 thread executed nouveau_bo_map's object-parent walk with allocator list nodes instead of a BO; the sample was not correlated to the entire benchmark. nouveau_mm_allocate must check mm_slab_new failure before list_entry on the free-list sentinel. Keep the fix in both Mesa 25 and bundled Mesa9x patch series; do not interpret a busy CPU or prior successful GPU batches as live frame progress.

- A 4949-point 3DMark05 run completed with black physical output. Do not explain that run as a permanent GPU/render-thread hang. Nine uses B8G8R8X8 present buffers: support XRGB as well as BGRA in the direct 32-bit GPU present path, and propagate its real result to Nine instead of unconditional TRUE. The user later reported seeing the game loading screen before output turned black. In log `vm/test_logs/xp_v2_20261207-165254.log`, Nine frames 2 onward have changing colored samples in both render target and present buffer, and sampled GART-to-scanout copies have nonzero color bytes with matching source/destination hashes. This proves those sampled pixels reached the RM scanout allocation, not that they appeared on the physical monitor.

- The custom Nine PresentBuffer callback uses the rendering Gallium pipe_context (XP staging resource_copy_region/flush; Win9x texture_map). Disable adapter thread_submit for both: upstream worker presentation assumes an external-buffer operation, while this bridge would race the next frame on the same context. User retest remained black at default resolution (720x480 backbuffer, 1920x1080 modeset); disabling thread_submit did not resolve the benchmark output.

- In the 2026-12-07 XP x64 3DMark run, buffer pressure reached all 8192 kernel slots (benchmark client held roughly 8181), followed by repeated allocation failures. Earlier runs had black presentation samples before exhaustion, so the resource limit alone does not explain all prior black output. The current log proves Nine is loaded (`[NINE-PIXELS]` and `[M99-PRESENT]`) and shows changing render-target/present-buffer samples before the user reports `IDirect3DDevice9::BeginScene: Invalid call`. The serial log does not capture that HRESULT. Upstream Nine returns `D3DERR_INVALIDCALL` from BeginScene when `in_scene` is already true; instrument BeginScene/EndScene state and correlate it with buffer allocation failures before assigning the cause.

- OpenRM graphics clients must not alias a single hardware GR channel while exposing separate Nouveau screens. The private-channel repair removes the shared-channel shortcut, shares OpenRM's device-wide usermode doorbell mapping, allocates each client its own channel/USERD/GPFIFO/TSG/GR context, obtains its submit token after engine-object allocation, and submits at the verified `backing+0x9000` FIFO offset. On the RTX 3070 XP x64 guest, logs verify distinct channels and successful batch completion; WGL gears produced nonzero render/present pixels and the user confirmed animated physical output.
- XP's system `opengl32.dll` imports `ddraw.dll`; the executable directory takes precedence during DLL lookup. Wine `ddraw.dll` loads WineD3D, whose x64 `wined3d.dll` imports `KERNEL32!InitOnceExecuteOnce`, absent on XP. Keep WGL/OpenGL test executables in `C:\test_accel\opengl` and `C:\test_accel\x86\opengl`, away from app-local Wine DirectX DLLs. During reorganization, the guest retained `nvx_run_test.bat` in All Users Startup, launching the old root-level OpenGL paths. The offline updater and installers now remove that obsolete script and stale root-level test binaries. In `vm/test_logs/xp_v2_20261207-192618.log`, both WGL gears processes returned 0, with nonzero render/present captures and no InitOnce/entry-point error. This confirms the test paths and captured GPU pixels; physical-screen output still requires user confirmation.
- The repository cleanup changed XP installers to restore the OS DirectX files and only stage Wine9x locally. That breaks system-wide x86 D3D9 backend selection: apps outside the staging directory no longer load the Wine9x `d3d9.dll` switcher and `mesa99.dll` used by `HKLM\Software\D9Switcher`. Keep the installer behavior from before cleanup: back up existing system files once, then deploy the packaged x86 switcher, Nine frontend, and WineD3D backends into `SysWOW64` (or native x86 `System32`). This path regression is now repaired in the installers, but it is not proven to cause the current 3DMark error because the active log also contains Nine traces. Separately, the same run filled all 8,192 miniport BO slots; retest backend selection and the reported BeginScene error after a safe VM update.
- Submitted fences are not completed fences. The OpenRM WAIT_FENCE IOCTL must check the GPU semaphore rather than returning success for any value below Nvx3dLastFence. With private channels, return channel->CompletedFence to its client and never satisfy a tracked channel's NOWAIT query from another channel's device-wide maximum. Copy retirement acquires the BO lock internally and must run before the presentation path takes it.
- After these synchronization and presentation repairs, the user confirmed a visible 3DMark05 game scene and a completed score of 21,919 on RTX 3070 / XP x64 (`vm/test_logs/xp_v2_20261207-170608.log`). This validates the benchmark run on that setup; it does not isolate which repair was decisive or establish broad compatibility. The separate native clear probe still fails its fence/readback check.
