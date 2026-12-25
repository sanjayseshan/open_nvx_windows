# OpenRM / NVKMS 620.85.02 port

The NVX hosts (XP x64/x86 XDDM miniport, NT 4.0, NT 3.1 NVX shim, the
Win98 `nvxrm.dll`, and the WDDM-hosted KMD) moved from open-gpu-kernel-modules
535.113.01 to the 620.85.02 release (the R620 long-term branch, Turing through
Blackwell). This file records what changed, what was dropped, the new OS
callbacks, the firmware mapping, the known hardware risks and the first-boot
plan. Nothing below has run on hardware yet; every result is from the build.

## Sources

| Item | Where |
| --- | --- |
| OpenRM/NVKMS fork | `submodules/open-gpu-kernel-modules`, branch `nvx/620` (github `sanjayseshan/open-gpu-kernel-modules`) |
| Base | tag `620.85.02` |
| Fork commits on top | 110: 99 of the 112 `nvx/535` commits, ported, plus 11 new 620 commits |
| Firmware | `tools/extract_nvidia_firmware.sh 620.85.02` (from `NVIDIA-Linux-x86_64-620.85.02.run`) |
| Version string | `NV_VERSION_STRING "620.85.02"` (OpenRM, NVKMS, Win98 builds) |

## Fork: ported and dropped commits

The 112 `nvx/535` commits were cherry-picked in order onto `620.85.02`.
Functional commits were all ported, keeping their `NVX_OPENRM_OS_XP` /
`NVX_OPENRM_OS_WIN98` / `NVX_NT31` guards. Trace commits were ported where the
traced code still exists. Where 620 restructured the code, the trace was moved
to the new location or reduced to its non-conflicting hunks.

Dropped entirely (13):

| 535 commit | Reason |
| --- | --- |
| 0011 xp-skip-deferred-dynamic-power-management | merged into the 0008 port: 620 folds S0ix and deferred dynamic PM into `RmInitPowerManagement`/`RmDestroyPowerManagement`, which 0008 already guards |
| 0037 xp-trace-gpu-child-object-failure | `gpuCreateChildObjects` is now a `COMMON_CREATE_CHILD` macro expansion; the traced loop is gone |
| 0043 xp-trace-gsp-rm-ready-wait | `kgspWaitForRmInitDone` was replaced by `kgspSendInitRpcs` (covered by the re-anchored 0042 trace) |
| 0047 xp-trace-gsp-bootstrap-memory | `kgspBootstrapRiscvOSEarly_GA102` was removed (GA10x boots through `kgspBootstrap_TU102`); replaced by the new `xp-trace-620-gsp-boot-flow` |
| 0048 xp-trace-gsp-queue-init-arguments | same: folded into `xp-trace-620-gsp-boot-flow` |
| 0054 xp-trace-golden-channel-failure | `kgraphicsCreateGoldenImageChannel` was rewritten (heap params, fixed handles); line tracing no longer maps |
| 0061 xp-trace-doorbell-region | `mem_mgr_gv100.c` (`memmgrScrubMapDoorbellRegion_GV100`) was deleted |
| 0071 xp-enable-openrm-consumer-gpus-by-default | obsolete: 620 removed the `OpenRmEnableUnsupportedGpus` gate |
| 0074 xp-x86-gsp-init-args-abi | obsolete: `gsp_init_args.h` is `NV_ABI_STABLE` with explicit `NvU64` queue offsets |
| 0077 win98-trace-vaspace-construction | `gvaspaceConstruct` no longer has `pGpuStates` |
| 0080 win98-diagnostic-skip-fifo-bar1-snoop-stop | obsolete: `kfifoStatePreUnload_GM107` no longer stops BAR1 USERD snooping |
| 0084 xp-trace-ga102-gsp-bootstrap-stages | `kgspBootstrapRiscvOSEarly_GA102` removed; folded into `xp-trace-620-gsp-boot-flow` |
| 0085 xp-trace-ga102-fwsec-frts-stage | same |

Partially ported (traces only, conflicting hunks kept upstream): 0038, 0044,
0050, 0060, 0064, 0089, and the NVKMS trace commits 0001, 0003, 0005-0008,
0011, 0012 and 0020. The FWSEC traces moved to `kern_vbios.c` /
`kern_vbios_tu102.c`; the GA102 DMA-poll trace moved into `s_dmaPoll_GA102`,
which uses a bounded poll under `NVX_OPENRM_OS_XP`.

New 620 fork commits:

- `xp-trace-620-gsp-boot-flow`: `kgspBootstrap_TU102` logs frtsSize, the
  WPR-meta and LibOS-args physical addresses, the falcon reset, FWSEC-FRTS
  and reset-into-RISC-V status (`NVX [OPENRM-GSP-BOOT]:` serial lines).
- `xp-trace-gsp-health-check: keep upstream health semantics` (fixes a
  mis-resolution that forced `bHealthy = NV_FALSE`).
- `xp-drop-optional-feature-class-and-child-entries` was redone on the 620
  tables, plus `xp-drop-hwpm-and-spdm-child-entries`,
  `xp-drop-sm-debugger-and-multicast-fabric-resources` and
  `xp-drop-mncc-session-and-multicast-imex-scan` (the MNCC session class is a
  confidential-compute class; the IMEX cache scan walks a class that is no
  longer registered).
- `os.c`: 620 `osUnmapSystemMemory` signature, `KeFlushWriteBuffer`
  declared stdcall directly, no `osApiLockAcquireConfigureFlags` rename (now a
  macro).
- `os_stubs.c`: NVX keeps its `osDbgBreakpointEnabled` (`KdDebuggerEnabled`).
  620 moved this function into `os_stubs.c` returning `NV_TRUE`, which would
  turn a `PORT_BREAKPOINT` into a bugcheck without a kernel debugger.
- `nv_cpuid.c` / `nv_rdcr.c` / `os_stubs.c`: `osNv_cpuid` and `osNv_rdcr4`
  are plain functions in 620 (no longer `OBJOS` hooks), and the x86 build fell
  back to stubs that return 0. The inline-asm versions are now built for
  32-bit NVX hosts.
- GA102 falcon traces use `osGetMonotonicTimeNs()` (the 620 time API).
- NVKMS: the XP push-buffer flush is unconditional (620 removed the BAR1
  shadow, `isBar1Mapping`), single `pb.control`, pixel clocks in Hz, and a
  locked-add store barrier in `EvoCoreKickoff` for 32-bit x86, which 620 no
  longer handles (`#error "unknown arch"`).

## Project-side changes

Build (`src_driver/tools/compile_openrm_manifest.sh`,
`compile_nvkms_manifest.sh`, `compile_openrm_core.sh`, `src_win98/build_vxd.sh`,
`src_driver/Makefile`):

- msgq moved to `src/nvidia/{inc,src}/libraries/msgq`; libspdm is 3.5.0.
- `PORT_MODULE_time=1`. The Unix time backend stays excluded; NVX provides it.
- `bitvector_nvlink.c` is now linked: it is a plain library that core RM uses.
  `g_mncc_session_nvoc.c` is excluded together with the rest of confidential
  compute. `GPU_GET_SPDM()` resolves to NULL when SPDM is compiled out, like
  the existing CC/CCU accessors.
- NVKMS flags follow the upstream Makefile: `NV_SMG_IN_NVKMS` and
  `NVHDMIPKT_NVKMS`. x64 NVKMS also gets `-mno-stack-arg-probe`, because
  `nv_smg.c` has a frame larger than 4 KiB; that code only runs for MIG
  devices.
- Head-surface shaders: turing, ampere, hopper, blackwell, gb20x.
  Maxwell/Pascal/Volta were removed upstream.
- `NVX_OPENRM_JOBS=N` runs the upstream manifest compile in parallel.

OS callbacks (`src_driver/nvx_openrm_os.c`):

| 620 change | Implementation |
| --- | --- |
| `os_get_current_tick`/`_time` became `os_get_monotonic_time_ns(_hr)`, `os_get_monotonic_tick_resolution_ns` and `os_get_system_time` | same QPC-calibrated monotonic clock and system time as on 535; `portTime*` (nvport time module) built on them |
| `os_flush_work_queue(queue, isUnload)` + `os_is_queue_flush_ongoing` | existing work-queue flush, with a flag set while a flush runs |
| `osNotifyEvent(..., isUserOsEvent)`, `osGetFbNumaInfo` (5 args), `osReleaseRmSema` (void), `osRmInitRm` (returns `NV_STATUS`), `osUnmapSystemMemory` (no pid), `nv_get_device_memory_config` (7 args) | signature updates, same behavior |
| `SYS_STATIC_CONFIG.osType` removed, `bOsCC*` added | CC flags false |
| new globals `os_max_page_size`, `os_cc_*`, `os_tdisp_enabled`, `os_imex_channel_is_supported`; `os_page_size` is `NvU64` | page size 4 KiB; the rest false |
| `os_get_is_openrm` | `NV_TRUE` |
| `os_check_access` | same answer as `os_is_administrator()` (false) |
| `os_is_init_ns` / `os_get_current_process_flags` / `os_cgroup_for_pid` / `os_get_reclaimable_memory_usage` | true / 0 / NULL / 0 |
| `os_supports_kernel_suspend_notifiers`, `os_is_bif_reset_supported`, `os_is_tdisp_tdi_run_state` | false |
| Tegra/BPMP/DCE/IMP/clk/I2C-adapter/IOMMU-SVA/IMEX/CXL/UVM-P2P/device-cert callbacks | `NV_ERR_NOT_SUPPORTED` (or a no-op for void callbacks) |
| `nv_get_current_irq_type` | `NV_SOC_IRQ_INVALID_TYPE` (SoC display only) |
| `nv_pci_read_gpu_pdi_from_dvsec` | not supported: the UUID path fails the same way it does on Linux without DVSEC |
| `osIsGridSupported`/`osGetGridCspSupport`/vGPU-VFIO queries | false / 0 / not supported |
| `osReadAdminProfilingRegkey` | upstream body (`RmProfilingAdminOnly` registry read) |
| `RmValidateIoctl` (escape.c is not built) | not supported |
| `osNv_cpuid`/`osNv_rdcr4` | fork asm files (see above); `osInitObjOS` no longer sets hooks |

nvport: `PORT_DEVICE` and `portDbgDevicePrintf` (CPER/op-event logs) go to
the same sink as `nv_printf`. `portUtilIsInterruptContext` is `os_is_isr()`,
as in the Unix backend. `portThreadExGet/SetPriority` are side-effect free:
they are only used by a Dxgkrnl workaround property that NVX never sets.
`debug_win_kernel.h` no longer includes `miniport.h`, because 620 `nv.h`
includes nvport and the two headers conflict with `<ddk/wdm.h>`. On x86 the
C11 `<stdatomic.h>` macros replace the out-of-line 64-bit atomics.

Disabled modules (`nvx_openrm_disabled.c`): CC, SPDM, NVLink and fabric-probe
entry points that 620 now calls from core RM fail closed.
`confComputeForceUnprotAlloc` returns `NV_TRUE`, which is the upstream answer
whenever TDISP is not trusted, i.e. every NVX target.

RMAPI: `RM_API Map`/`Unmap` take `NVOS46`/`NVOS47`, which grew to 64 and 48
bytes. The user-mode ABI keeps the 535 layout (56 and 40 bytes, see
`NVX_OPENRM_WIRE_NVOS46/47`), and `nvx_openrm_rmapi.c` translates between
the two. `patches/mesa9x/project/nvx_winsys.c` is therefore unchanged.

Lifecycle (`nvx_openrm_lifecycle.c`):

- `nv_get_firmware` serves both `NV_FIRMWARE_TYPE_GSP` and
  `NV_FIRMWARE_TYPE_UCODES` per family.
- `clc37a.h` is gone, so `NVC37A_CURSOR_IMM_CHANNEL_PIO` is defined locally.
  Cursor classes are C57A/C67A (C77D uses C67A).
- `NVA06F_CTRL_GET_CLASS_ENGINEID` is replaced by `NV906F_`.
- The DMA width comes from `GpuArch` (`gpuarchGetDmaAddrWidth`, else the
  system physical width), as in upstream `RmInitDeviceDma`.

NVKMS (`nvx_nvkms_os.c`, `nvx_nvkms_rm.c`, `nvx_nvkms_vblank.c`):

- `nvkms_open_gpu`/`nvkms_close_gpu` take `reset_aware`.
- The device id is now `NvKmsDeviceId.rmDeviceId`, with no MIG device.
- Flips are single-SD (no `sd` field, no `allowVrr`).
- `NV04_ALLOC` carries `NVOS64`.
- The vblank callback is registered on list 1, like NVKMS's own
  `NotifyVblankCallback`.
- New module-parameter callbacks return the Linux defaults: HDMI deep colour
  on, max 10 bpc, opportunistic display/flip sync on, overlay layers on, FRL
  and VRR concealment off.
- The KAPI PM lock is a no-op.

Legacy GSP probe sources (`nvx_gsp.c`, `nvx_gr_clients.c`): the C36F aliases
are gone in 620 (RM no longer exports `0xc36f01xx`), so they use the
canonical A06F/906F controls. The C097 TEXHEAD/TEXSAMP fields map to C597,
which is identical bit for bit.

GPU tables: `src_driver/include/nvx_gpu_table.h` is regenerated from the 620
`g_nv_name_released.h` for device IDs 0x1E00 and up (Turing through
Blackwell). `tools/generate_xp_inf_ids.py` reads it for the INF matches.

## Firmware

620 needs two blobs per family. `gsp_<fam>.bin` is the GSP-RM ELF
(`NV_FIRMWARE_TYPE_GSP`). `ucodes_<fam>.bin` is external bindata
(`NV_FIRMWARE_TYPE_UCODES`): RM copies it into a radix3 memdesc for GSP, and
`RmFetchGspRmImages` fails without it. Family selection is upstream
`nv-firmware.h`:

| Blob | Bytes | SHA-256 | Serves |
| --- | --- | --- | --- |
| `gsp_tu10x.bin` | 16,704,400 | `ee3b9fef8ecde17587c825d92cc12a9f920fa7f26a64df34ecd3f47cfa0c4f71` | TU10x, TU11x, GA100 |
| `ucodes_tu10x.bin` | 12,532,480 | `a6446051dabda54b14bb96da08cfe6988fa35bf6b0b0442679da932818df421a` | TU10x, TU11x, GA100 |
| `gsp_ga10x.bin` | 18,290,840 | `2da65872affcb63ff5e72277e56aef1ccb879112c94c9dbade924690caf8e422` | GA10x, AD10x, GH100, GB10x, GB20x (and GB10Y/GB20Y/GR10x) |
| `ucodes_ga10x.bin` | 56,128,512 | `2104976ffcb0104362fd0c2b7738bb1a5c5ad17e3903adcf05f1609906a92b64` | same as `gsp_ga10x.bin` |

There are no separate Hopper or Blackwell blobs. The GA10x ELF carries
`.fwsignature_{ga10x,ad10x,gh100,gb10x,gb10y,gb20x,gb20y,gr10x}` and their
CC variants. The runfile SHA-256 is
`71fb23fadfbfd219d6eab943fe1f8576605278ab88256bb4e4fdb2d34ef4a81e`. The blobs
are not tracked in git: run `tools/extract_nvidia_firmware.sh` (set
`NVX_FETCH_RUNFILE=1` to download the runfile).

Embedding:

- XP x64, XP x86, NT4 and the WDDM KMD embed all four blobs (objcopy objects
  `$arch-fw-<blob>.o`). The `.sys` files grow from 73.7 MB / 71.9 MB (535) to
  125.3 MB / 122.9 MB.
- Win98 loads `GSPGA10X.BIN` and `UCGA10X.BIN` from disk through the VxD
  staging (GA10x only, as before).
- NT 3.1 loads `GSP_GA10X`, `GSP_TU10X`, `UC_GA10X` and `UC_TU10X.BIN` from
  System32.

## Hardware risks

1. Memory footprint. The driver image grows by about 50 MB, and GSP boot
   then copies the 56 MB `ucodes_ga10x.bin` into a radix3 sysmem buffer, on
   top of the ELF image. XP x86, NT4 and 2 GB guests are the tightest:
   watch for `NV_ERR_NO_MEMORY` around `kgspCreateRadix3` and for
   system-PTE exhaustion when the image loads. If it fails, load the blobs
   from disk (like Win98/NT3.1) and free them after boot.
2. GA104 GSP boot path. In 620, GA10x boots through `kgspBootstrap_TU102` and
   the FSP/FWSEC split was reworked (`kgspBootstrapRiscvOSEarly_GA102` no
   longer exists). The 535 bring-up workarounds that targeted the old
   function are gone or re-anchored. The new `NVX [OPENRM-GSP-BOOT]:` lines
   are the first thing to compare against a good 535 boot log.
3. WPR2 handling. The `NVX_OPENRM_UNLOAD_STALE_WPR2` path (NT4) and the
   GSP-reservation pre-allocation (WDDM) were ported mechanically. FRTS size
   and WPR layout come from 620 GSP-RM and may differ from 535.
4. Blackwell and Hopper are untested. They use the FSP boot path
   (`kern_fsp_gh100.c` and the GB10x/GB20x HALs), which is compiled in but
   has never run under NVX. The hand-written XP EVO path in
   `nvx_openrm_select_display_classes` only knows the C37/C57/C67/C77 cores;
   C97x/CA7x/CB7x/CC7x display goes through NVKMS only.
5. NVKMS behavior. Opportunistic display/flip sync and HDMI deep colour now
   follow the Linux defaults, and the single-SD flip path is new.
6. x86 atomics. 64-bit nvport atomics are now C11 (cmpxchg8b), so they need
   a Pentium or later.
7. Legacy probe code. `nvx_openrm_invalidate_external` (legacy GSP probe)
   still passes a stub `OBJGPU` into the upstream TLB-invalidate HAL in the
   production link. This was already the case on 535; it is only reached from
   `nvx_gsp.c`.

## First-boot test plan (RTX 3070, XP x64 first)

The order follows AGENTS.md: XP x64, then XP x86, Win98 SE, Win7 x64 (Aero),
NT4. These steps cover the 620 driver core on XP x64.

1. Build:
   `tools/extract_nvidia_firmware.sh 620.85.02`, then
   `JOBS=8 make -C src_driver full full32` (or `./package.sh xp-x64`). Check
   that `objdump -p src_driver/nvxmp.sys` imports exactly the 106 symbols of
   the 535 build (this was verified at build time).
2. Install `nvxmp.sys` into the XP x64 image offline (QEMU stopped; never
   touch a disk image that a running QEMU owns). Keep the 535 driver as
   `nvxmp535.sys` for rollback.
3. Boot with `NVX_AUTO_RETRY=1 MAX_RETRIES=5 vm/run_vfio_xp_autoretry.sh`.
   Retry only on an empty serial log.
4. Serial checkpoints, in order:
   - `NVX [OPENRM-INIT]` up to `osInitObjOS`;
   - `nv_get_firmware` for GSP and UCODES `ga10x`, both with non-zero sizes;
   - `NVX [OPENRM-GSP-BOOT]: frtsSize=...`, then `FWSEC-FRTS status=0`, then
     `reset into RISC-V status=0`;
   - GSP INIT_DONE (`kgspSendInitRpcs`), RM init success, NVKMS
     `ALLOC_DEVICE`;
   - modeset to the panel's preferred mode.

   Stop at the first missing checkpoint and compare with the 535 log at the
   same stage.
5. Physical output: confirm the desktop on the monitor with the USB camera
   (`/dev/video0`, ffmpeg single frame), separately from GDI/framebuffer
   readback. Check the cursor (C57A/C67A PIO class) and mode switches.
6. 3D: run the Zink/NVK and nvc0 smoke tests from `test/`, then 3DMark05
   (affinity pinned to one CPU).
7. Shutdown and reboot: a clean guest shutdown followed by a second boot
   checks the WPR2/GSP unload path.
8. Then XP x86 (same steps, `nvxmp32.sys`): watch memory first (risk 1).
   Then Win98 (`UCGA10X.BIN` must sit next to `GSPGA10X.BIN`), Win7 WDDM,
   and NT4.
