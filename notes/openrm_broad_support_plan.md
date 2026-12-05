# OpenRM broad GPU support plan

## Goal and scope

Use NVIDIA OpenRM 535 for XP GPU initialization and lifecycle across supported
Turing, Ampere, and Ada devices. Keep the Windows XP VideoPort boundary and
existing PCI, DMA, memory, and user-mapping foundations where their contracts
match upstream. Do not edit the OpenRM submodule; keep compatibility changes in
`patches/openrm/`.

Core XP scope is firmware startup, RM/HAL initialization, display/scanout,
performance policy, and GPU submission needed by 2D and 3D. Confidential
compute/SPDM, vGPU/hypervisor, MIG, UVM, accounting/monitoring, HWPM,
NVLink/fabric, and GSync remain disabled unless required by a demonstrated
core dependency. Unsupported optional requests must fail explicitly.

Ada initialization and display remain in scope. Ada 3D implementation and
validation are deferred. Validate 3D first on Turing and Ampere.

## Architecture

- XP `full` and `full32` use the complete OpenRM 535 adapter lifecycle and the
  upstream family HAL registry. Family firmware is selected through OpenRM:
  TU10x/TU11x and GA100 use `gsp_tu10x.bin`; GA10x and AD10x use
  `gsp_ga10x.bin`.
- XP integration implements the OS contracts around upstream RM/HAL with
  VideoPort services. Keep XDDM callbacks as the Windows display adapter.
  Display discovery, DP link policy/training, stream configuration, timing
  validation, and EVO modeset sequencing should come from upstream
  NVKMS/DPLib behind a Windows OS-interface shim. Do not grow handwritten
  equivalents for these functions. RM display/EVO objects remain the hardware
  interface.
- Existing XP foundations that can back this port: `nvx_openrm_core_control`
  already issues RMAPI controls against the display-common object; the current
  discovery path already exercises DP AUX and RM link-training controls; the
  OpenRM lifecycle already allocates `NV04_DISPLAY_COMMON` and generation
  display/EVO objects; and the VideoPort timer adapter already provides the
  kernel timer/DPC primitives. Keep these contracts and adapt them to the
  upstream DPLib provider interfaces.
- Initial display port: all upstream DPLib sources now build and link into the
  XP x64 and x86 miniports. The XP provider wraps existing OpenRM controls,
  VideoPort timers and XDDM event/EDID state, and forwards attach-begin/end
  around the EVO commit. This is not yet equivalent to NVKMS. Missing pieces
  include full RM display capability/topology probing, NVKMS connector/device
  state, multi-head/multi-stream allocation, and the complete modeset lifecycle.
  The six upstream `nvdp-*` wrappers depend on NVKMS `NVConnectorEvoRec`/
  `NVDevEvoRec`; wire them only when those records and callbacks exist.
- Upstream generated tables include per-chip implementations, including
  GA104. Their presence is upstream support data, not a project-owned GA104
  selection or initialization path.
- The legacy SEC2/FWSEC bootstrap is excluded from the XP OpenRM release PE.
  Legacy source retained for Win98 or explicit diagnostics is not evidence of
  XP OpenRM runtime support and must not be selected by XP release targets.
- Keep project changes outside submodules. Do not claim support from PCI IDs,
  class tables, renderer strings, successful links, or a single smoke test.

## Evidence and current status — 2026-12-03

**Build:** x64 and x86 full OpenRM builds compile all 676 upstream manifest
sources, compile/link the upstream DPLib and XP provider, and produce
`nvxmp-openrm.sys` and `nvxmp-openrm32.sys`. The XP package import/subsystem
audit passed before DPLib was linked; rerun it on these outputs.

**RTX 3070 runtime:** an earlier run reached GSP `INIT_DONE`, completed
`RmInitAdapter`, allocated RMAPI root/device/subdevice/display-common objects,
and received acceptance for the performance boost request. After allocating a
generation-specific `NVC670_DISPLAY` object, OpenRM returned four heads and
eight windows. All 17 EVO channels allocated, and the first core stream's PUT
and GET reached `0x40`.

**Current ISR change:** source inspection showed OpenRM can enable GPU IRQs
before its outer RM API lock is released. The XP ISR now defers while the GPU
lock or current-thread RM API lock is held; deferred work is dispatched after
the API unlock. Both architectures compile and link with this change. It has
not yet been confirmed on hardware.

**Current hardware condition:** the DPLib-linked driver boots to the desktop
and now allocates the C67D/C67E EVO channels. A five-retry run after the latest
detach change reaches the core modeset transaction but times out its notifier
(`exception=0x80`, `data=1`); physical scanout is not demonstrated.

**Output coverage:** RM supported/connected-display queries and EDID import are
implemented. The current custom EVO path has fixed two-head plumbing and
recognizes DP and TMDS protocol IDs; upstream DPLib is connected for DP attach.
This is not complete NVKMS connector/topology/modeset integration. DP, HDMI,
DVI, arbitrary high-resolution/high-refresh timings, and multi-monitor output
remain unverified and must not be described as supported.

## Remaining work

1. Compare core head detach/modeset submission and notifier/resource ownership
   against upstream NVKMS. Fix the current core notifier timeout.
2. Retest with `NVX_AUTO_RETRY=1` and at least five attempts. Confirm a physical
   scanout before proceeding to output-specific validation.
3. Validate DP, HDMI/DVI TMDS, monitor-provided timings, and two independent
   outputs. Port upstream NVKMS topology and modeset lifecycle where the current
   fixed-head glue is insufficient.
4. Validate 2D copy/fill and 3D command submission, fences, and rendered
   applications on the RTX 3070. Keep GPU submission evidence separate from
   successful application rendering.
5. Repeat init/display on representative Turing and Ada hardware, then test
   Turing 3D. Ada 3D remains deferred.
6. Audit device IDs and INF matches against upstream 535 support. Report each
   generation by separate evidence for build, firmware/init, display, GPU
   submission, and application rendering.

No broad Turing/Ampere/Ada support claim is justified until those runtime
checks pass on representative hardware.
