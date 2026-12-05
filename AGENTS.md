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
- For XP VFIO retries, use `NVX_AUTO_RETRY=1` and run at least five attempts. Soft shutdown may time out; after the configured grace period the runner may force QEMU off through its monitor.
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
