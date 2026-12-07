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
- XP Mesa and WineD3D/Nine build commands are in `test/build_mesa_xp64.sh`, `test/build_wined3d_xp.sh`, and `build_d3d9_nine.sh`.
- Win98: source `src_win98/owenv.sh`, run `src_win98/build.sh`, then `test/build_win98_nine.sh` for the optional Nine runtime.
- For VFIO hardware tests, use `NVX_AUTO_RETRY=1`. XP full test: `NVX_AUTO_RETRY=1 NVX_GR_CHANNEL_PROBE=1 NVX_GR_PROMOTE_PROBE=1 NVX_GR_SUBMISSION_PROBE=1 ./test/test_full_driver.sh`. Win98: `NVX_AUTO_RETRY=1 ./test/run_vfio_win98_autoretry.sh`.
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

- Package from explicit file allowlists. Never archive `dist_full/` wholesale: it contains `dist_full/vnc/` setup files.
- Do not publish, push, or create a release unless the user explicitly requests it.

- Cursor visibility restores (zero width and height) must preserve the uploaded cursor pixels in NVKMS; clearing the shared surface on restore makes the pointer invisible after screen transitions.
- Offline driver updates must preserve the guest boot configuration. The former `/usepmtimer` updater accidentally appended a switch to the `default=` ARC path; the guest subsequently required boot repair.

- RTX 3070 XP x64 two-display cursor visibility confirmed by the user in `test_logs/xp_v2_20261207-131314.log`: secondary requests target API head 1, PDEV state is independent, and visibility-only restores preserve pixels. Installing the built files onto the offline guest disk was necessary; attaching a new ISO alone did not update the running driver.

- Direct WGL scanout presentation must enumerate the system visible region. GetClipBox bounds can equal the full client rectangle even when foreground windows create holes; using those bounds for an unclipped whole-frame shortcut overwrites partial overlaps. Empty visible regions should complete without a copy.

- User confirmed partial foreground-window overlap works on the RTX 3070 XP x64 guest after installing the rebuilt x64/x86 ICDs with system-region clipping (`test_logs/xp_v2_20261207-132227.log`).

- Nine fullscreen mode changes must propagate ChangeDisplaySettingsA failures instead of returning S_OK with unchanged desktop dimensions; compare only DEVMODE fields selected by dmFields. A successful Present/GPU submission alone does not prove 3DMark scene pixels rendered.

- One sampled x86 thread executed nouveau_bo_map's object-parent walk with allocator list nodes instead of a BO; the sample was not correlated to the entire benchmark. nouveau_mm_allocate must check mm_slab_new failure before list_entry on the free-list sentinel. Keep the fix in both Mesa 25 and bundled Mesa9x patch series; do not interpret a busy CPU or prior successful GPU batches as live frame progress.

- A 4949-point 3DMark05 run completed with black physical output. Do not explain that run as a permanent GPU/render-thread hang. Nine uses B8G8R8X8 present buffers: support XRGB as well as BGRA in the direct 32-bit GPU present path, and propagate its real result to Nine instead of unconditional TRUE. The user later reported seeing the game loading screen before output turned black. In log `test_logs/xp_v2_20261207-165254.log`, Nine frames 2 onward have changing colored samples in both render target and present buffer, and sampled GART-to-scanout copies have nonzero color bytes with matching source/destination hashes. This proves those sampled pixels reached the RM scanout allocation, not that they appeared on the physical monitor.

- The custom Nine PresentBuffer callback uses the rendering Gallium pipe_context (XP staging resource_copy_region/flush; Win9x texture_map). Disable adapter thread_submit for both: upstream worker presentation assumes an external-buffer operation, while this bridge would race the next frame on the same context. User retest remained black at default resolution (720x480 backbuffer, 1920x1080 modeset); disabling thread_submit did not resolve the benchmark output.

- In the 2026-12-07 XP x64 3DMark run, buffer pressure reached all 8192 kernel slots (benchmark client held roughly 7500), followed by repeated allocation failures. Earlier runs had black presentation samples before exhaustion, so the resource limit alone does not explain all prior black output. The latest run now reaches a loading screen and produces colored Nine render-target/present-buffer samples before the user reports black output. Correlate the physical transition with buffer-table pressure, and inspect later rendered pixels and actual scanout before claiming a cause.

- OpenRM graphics clients must not alias a single hardware GR channel while exposing separate Nouveau screens. The private-channel repair removes the shared-channel shortcut, shares OpenRM's device-wide usermode doorbell mapping, allocates each client its own channel/USERD/GPFIFO/TSG/GR context, obtains its submit token after engine-object allocation, and submits at the verified `backing+0x9000` FIFO offset. On the RTX 3070 XP x64 guest, logs verify distinct channels and successful batch completion; WGL gears produced nonzero render/present pixels and the user confirmed animated physical output.
- Submitted fences are not completed fences. The OpenRM WAIT_FENCE IOCTL must check the GPU semaphore rather than returning success for any value below Nvx3dLastFence. With private channels, return channel->CompletedFence to its client and never satisfy a tracked channel's NOWAIT query from another channel's device-wide maximum. Copy retirement acquires the BO lock internally and must run before the presentation path takes it.
- After these synchronization and presentation repairs, the user confirmed a visible 3DMark05 game scene and a completed score of 21,919 on RTX 3070 / XP x64 (`test_logs/xp_v2_20261207-170608.log`). This validates the benchmark run on that setup; it does not isolate which repair was decisive or establish broad compatibility. The separate native clear probe still fails its fence/readback check.
