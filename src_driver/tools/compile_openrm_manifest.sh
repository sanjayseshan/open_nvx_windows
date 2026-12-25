#!/usr/bin/env bash
set -euo pipefail

ROOT=${NVX_OPENRM_ROOT:-$(cd "$(dirname "$0")/../.." && pwd)}
OPEN_GPU="$ROOT/submodules/open-gpu-kernel-modules"
OUT=${NVX_OPENRM_OUTPUT_DIR:-$(mktemp -d /tmp/nvx-openrm-manifest.XXXXXX)}
read -r -a ARCHES <<< "${NVX_OPENRM_ARCHES:-x64 x86}"
mkdir -p "$OUT"
if [[ "${NVX_OPENRM_KEEP_OUTPUT:-0}" == 1 ]]; then
    trap 'echo "[diagnostic] retained manifest objects: $OUT"' EXIT
else
    trap 'rm -rf "$OUT"' EXIT
fi

COMMON=(
    -std=gnu11 -DNVRM -D_LANGUAGE_C -D__NO_CTYPE
    # Match upstream utils.mk: RM aliases wire structures as NvU64 words.
    -O2 -fno-strict-aliasing
    '-DNV_VERSION_STRING="535.113.01"'
    -DPORT_IS_KERNEL_BUILD=1 -DPORT_IS_CHECKED_BUILD=0
    -DNVX_OPENRM_FULL_RM=1
    -DPORT_MODULE_atomic=1 -DPORT_MODULE_core=1 -DPORT_MODULE_cpu=1
    -DPORT_MODULE_crypto=1 -DPORT_MODULE_debug=1 -DPORT_MODULE_memory=1
    -DPORT_MODULE_safe=1 -DPORT_MODULE_string=1 -DPORT_MODULE_sync=1
    -DPORT_MODULE_thread=1 -DPORT_MODULE_util=1 -DPORT_MODULE_example=0
    -DPORT_MODULE_mmio=0 -DPORT_MODULE_time=0 -DNVX_OPENRM_OS_PORTED=1
    -DNVX_OPENRM_OS_XP=1
    -DPORT_ATOMIC_64_BIT_SUPPORTED=1 -DNV_CONTAINERS_NO_TEMPLATES
    -DLOCK_VAL_ENABLED=0
    -ffunction-sections -fdata-sections -Wa,-mbig-obj
    -include "$OPEN_GPU/src/common/sdk/nvidia/inc/cpuopsys.h"
    -include "$ROOT/src_driver/openrm_xp/compile_probe.h"
    -include "$OPEN_GPU/src/common/nvlink/interface/nvlink.h"
    -include "$OPEN_GPU/src/common/sdk/nvidia/inc/ctrl/ctrl0000/ctrl0000unix.h"
)
if [[ "${NVX_NT31:-0}" == 1 ]]; then
    COMMON+=(
        -DNVX_NT31=1
        -DKeFlushWriteBuffer=NvxNt31FlushWriteBuffer
        -DKeClearEvent=NvxNt31ClearEvent
        -DKeInitializeTimerEx=NvxNt31InitializeTimer
        -Dstrlen=NvxNt31StringLength
        -Dmemmove=NvxNt31MemoryMove
        -DPsGetCurrentProcessId=NvxNt31GetCurrentProcessId
        -DPsGetCurrentThreadId=NvxNt31GetCurrentThreadId
        -DPsGetVersion=NvxNt31GetVersion
        -DObfReferenceObject=NvxNt31ReferenceObject
        -DObfDereferenceObject=NvxNt31DereferenceObject
        -DMmMapLockedPagesSpecifyCache=NvxNt31MapLockedPagesSpecifyCache
        -DExAcquireResourceExclusiveLite=ExAcquireResourceExclusive
        -DExAcquireResourceSharedLite=ExAcquireResourceShared
        -DExDeleteResourceLite=ExDeleteResource
        -DExInitializeResourceLite=ExInitializeResource
        -DExReleaseResourceLite=NvxNt31ReleaseResource
    )
fi
if [[ "${NVX_OPENRM_DIRECT_LINK:-0}" == 1 ]]; then
    # mingw COFF's .pdata/.xdata keep dead function references alive in an
    # ld -r probe. Suppress only diagnostic unwind records so --gc-sections
    # reports the live OpenRM dependency closure; the production build keeps
    # the toolchain's normal unwind settings.
    COMMON+=(-fno-asynchronous-unwind-tables -fno-unwind-tables)
fi
INCLUDES=(
    "$ROOT/src_driver" "$ROOT/src_driver/openrm_xp"
    "$OPEN_GPU/src/nvidia/kernel/inc" "$OPEN_GPU/src/nvidia/interface"
    "$OPEN_GPU/src/common/sdk/nvidia/inc" "$OPEN_GPU/src/common/sdk/nvidia/inc/hw"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc/gsp"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc/deprecated"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/unix/include"
    "$OPEN_GPU/src/nvidia/inc" "$OPEN_GPU/src/nvidia/inc/os"
    "$OPEN_GPU/src/common/shared/inc" "$OPEN_GPU/src/common/shared/msgq/inc"
    "$OPEN_GPU/src/common/inc" "$OPEN_GPU/src/common/uproc/os/libos-v2.0.0/include"
    "$OPEN_GPU/src/common/uproc/os/common/include"
    "$OPEN_GPU/src/common/uproc/os/libos-v2.0.0/debug"
    "$OPEN_GPU/src/common/inc/swref" "$OPEN_GPU/src/common/inc/swref/published"
    "$OPEN_GPU/src/nvidia/generated" "$OPEN_GPU/src/common/nvswitch/kernel/inc"
    "$OPEN_GPU/src/common/nvswitch/interface" "$OPEN_GPU/src/common/nvswitch/common/inc"
    "$OPEN_GPU/src/common/inc/displayport" "$OPEN_GPU/src/common/nvlink/interface"
    "$OPEN_GPU/src/common/nvlink/inband/interface"
    "$OPEN_GPU/src/nvidia/src/mm/uvm/interface"
    "$OPEN_GPU/src/nvidia/inc/libraries" "$OPEN_GPU/src/nvidia/src/libraries"
    "$OPEN_GPU/src/nvidia/inc/kernel" "$OPEN_GPU/src/nvidia/src/kernel/rmapi"
)
FLAGS=()
for include in "${INCLUDES[@]}"; do FLAGS+=("-I$include"); done
for include in include include/hal os_stub/include os_stub; do
    FLAGS+=("-I$OPEN_GPU/src/nvidia/src/libraries/libspdm/2.3.1/$include")
done
FLAGS+=("-I$OPEN_GPU/src/nvidia/src/libraries/libspdm/nvidia")
COMMON+=('-DLIBSPDM_CONFIG="nvspdm_rmconfig.h"')
if [[ "${NVX_TRACE_FUNCTIONS:-0}" == 1 ]]; then
    # Record every upstream RM C function entry/return in the driver's
    # bounded binary trace ring. Function hooks themselves remain untraced.
    COMMON+=(-DNVX_TRACE_FUNCTIONS=1 -finstrument-functions
             -finstrument-functions-exclude-function-list=isTB3DeviceID)
fi
cat >"$OUT/openrm-xp-feature-config.h" <<'EOF'
#include <rmconfig.h>
#undef RMCFG_MODULE_CONF_COMPUTE
#define RMCFG_MODULE_CONF_COMPUTE 0
#undef RMCFG_MODULE_SPDM
#define RMCFG_MODULE_SPDM 0
#undef RMCFG_CLASS_NV_CONFIDENTIAL_COMPUTE
#define RMCFG_CLASS_NV_CONFIDENTIAL_COMPUTE 0
#undef RMCFG_MODULE_VGPUMGR
#define RMCFG_MODULE_VGPUMGR 0
#undef RMCFG_MODULE_KERNEL_VGPUMGR
#define RMCFG_MODULE_KERNEL_VGPUMGR 0
#undef RMCFG_MODULE_MIG_MANAGER
#define RMCFG_MODULE_MIG_MANAGER 0
#undef RMCFG_MODULE_KERNEL_MIG_MANAGER
#define RMCFG_MODULE_KERNEL_MIG_MANAGER 0
#undef RMCFG_MODULE_UVM
#define RMCFG_MODULE_UVM 0
#undef RMCFG_MODULE_GPUACCT
#define RMCFG_MODULE_GPUACCT 0
#undef RMCFG_MODULE_GPUMON
#define RMCFG_MODULE_GPUMON 0
#undef RMCFG_MODULE_KERNEL_HWPM
#define RMCFG_MODULE_KERNEL_HWPM 0
#undef RMCFG_MODULE_FABRIC
#define RMCFG_MODULE_FABRIC 0
#undef RMCFG_MODULE_KERNEL_NVLINK
#define RMCFG_MODULE_KERNEL_NVLINK 0
#undef RMCFG_MODULE_KERNEL_CCU
#define RMCFG_MODULE_KERNEL_CCU 0
#undef RMCFG_FEATURE_EXTDEV_GSYNC
#define RMCFG_FEATURE_EXTDEV_GSYNC 0
#undef RMCFG_FEATURE_EXTDEV_GSYNC_P2060
#define RMCFG_FEATURE_EXTDEV_GSYNC_P2060 0
#undef RMCFG_MODULE_HYPERVISOR
#define RMCFG_MODULE_HYPERVISOR 0
EOF
COMMON+=(-include "$OUT/openrm-xp-feature-config.h")
mkdir -p "$OUT/openrm-xp-include/gpu"
cp "$OPEN_GPU/src/nvidia/inc/kernel/gpu/gpu.h" \
    "$OUT/openrm-xp-include/gpu/gpu.h"
awk '
    /^#if RMCFG_MODULE_CONF_COMPUTE && GPU_CHILD_MODULE\(CONF_COMPUTE\)$/ { in_cc = 1; print; next }
    /^#if RMCFG_MODULE_KERNEL_CCU && GPU_CHILD_MODULE\(KERNEL_CCU\)$/ { in_ccu = 1; print; next }
    in_ccu && /^#endif$/ {
        print "#else"
        print "#define GPU_GET_KERNEL_CCU(pGpu) ((void)(pGpu), NULL)"
        print "#endif"
        in_ccu = 0
        next
    }
    in_cc && /^#endif$/ {
        print "#else"
        print "#define GPU_GET_CONF_COMPUTE(pGpu) ((void)(pGpu), NULL)"
        print "#endif"
        in_cc = 0
        next
    }
    { print }
' \
    "$OPEN_GPU/src/nvidia/inc/kernel/gpu/gpu_child_list.h" \
    > "$OUT/openrm-xp-include/gpu/gpu_child_list.h"
FLAGS=("-I$OUT/openrm-xp-include" "${FLAGS[@]}")
mapfile -t SOURCES < <(sed -n 's/^SRCS += //p' "$OPEN_GPU/src/nvidia/srcs.mk" \
    | awk '/\.c$/ \
        && (ENVIRON["NVX_OPENRM_INCLUDE_UNIX_OS"] == "1" || $0 !~ /^arch\/nvalloc\/unix\// || $0 ~ /^arch\/nvalloc\/unix\/x86emu\// || (ENVIRON["NVX_OPENRM_INCLUDE_OSINIT"] == "1" && $0 == "arch/nvalloc/unix/src/osinit.c") || (ENVIRON["NVX_OPENRM_INIT_SUPPORT"] == "1" && ($0 == "arch/nvalloc/unix/src/osapi.c" || $0 == "arch/nvalloc/unix/src/registry.c" || $0 == "arch/nvalloc/unix/src/vbioscall.c"))) \
        && $0 !~ /^\.\.\/common\/nvswitch\// \
        && $0 !~ /^\.\.\/common\/nvlink\// \
        && $0 !~ /^arch\/nvalloc\/unix\/src\/osnvlink\.c$/ \
        && $0 !~ /^src\/kernel\/gpu\/nvlink\// \
        && $0 !~ /^generated\/g_kernel_nvlink_nvoc\.c$/ \
        && $0 !~ /^src\/kernel\/gpu\/gpu_fabric_probe\.c$/ \
        && $0 !~ /^arch\/nvalloc\/unix\/src\/(unix_console|subdevice_ctrl_os_unix)\.c$/ \
        && $0 !~ /^src\/kernel\/mem_mgr\/mem_multicast_fabric\.c$/ \
        && $0 !~ /^generated\/g_mem_multicast_fabric_nvoc\.c$/ \
        && $0 !~ /^generated\/g_kernel_ioctrl_nvoc\.c$/ \
        && $0 !~ /^src\/kernel\/core\/hal\/hals_all\.c$/ \
        && $0 !~ /gpu\/conf_compute\// \
        && $0 !~ /gpu\/spdm\// \
        && $0 !~ /^generated\/g_(conf_compute|conf_compute_api|spdm)_nvoc\.c$/ \
        && $0 !~ /libraries\/libspdm\// \
        && (ENVIRON["NVX_OPENRM_INCLUDE_UNIX_OS"] != "1" || \
            ($0 !~ /^arch\/nvalloc\/unix\/src\/(escape|osapi|dynamic-power|os-hypervisor)\.c$/ || \
             (ENVIRON["NVX_OPENRM_INIT_SUPPORT"] == "1" && \
              $0 == "arch/nvalloc/unix/src/osapi.c"))) \
        && $0 !~ /nvport\/(memory|sync|thread|util)\/.*_unix_kernel_os\.c$/ {print}' \
    | sort -u)

compile_arch() {
    local cc=$1 arch=$2
    local index=0 failures=0 source
    : >"$OUT/$arch.failures"
    if [[ -f "$OUT/$arch.sources" ]]; then
        cp "$OUT/$arch.sources" "$OUT/$arch.sources.previous"
    fi
    : >"$OUT/$arch.sources"
    if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 ]]; then
        local osinit_rel=src/nvidia/arch/nvalloc/unix/src/osinit.c
        local osinit_copy="$OUT/openrm-patched/$osinit_rel"
        mkdir -p "$(dirname "$osinit_copy")"
        cp "$OPEN_GPU/$osinit_rel" "$osinit_copy"
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0001-xp-route-unix-os-hooks.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0008-xp-skip-optional-acpi-methods.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0011-xp-skip-deferred-dynamic-power-management.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0015-xp-bypass-unix-init-services.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0034-xp-trace-adapter-init-failure.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0063-xp-trace-post-device-init-locks.patch" >/dev/null
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 ]]; then
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0075-win98-skip-unimplemented-interrupt-sanity.patch" >/dev/null
            if [[ "${NVX_WIN98_DIAG_VASPACE:-0}" == 1 ]]; then
                local vaspace_rel=src/nvidia/src/kernel/mem_mgr/gpu_vaspace.c
                mkdir -p "$(dirname "$OUT/openrm-patched/$vaspace_rel")"
                cp "$OPEN_GPU/$vaspace_rel" "$OUT/openrm-patched/$vaspace_rel"
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0077-win98-trace-vaspace-construction.patch" >/dev/null
            fi
        fi
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0064-xp-trace-followup-adapter-init.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0065-xp-defer-optional-kernelrc-watchdog.patch" >/dev/null
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0071-xp-enable-openrm-consumer-gpus-by-default.patch" >/dev/null
        local unix_intr_rel=src/nvidia/arch/nvalloc/unix/src/unix_intr.c
        mkdir -p "$(dirname "$OUT/openrm-patched/$unix_intr_rel")"
        cp "$OPEN_GPU/$unix_intr_rel" "$OUT/openrm-patched/$unix_intr_rel"
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 ]]; then
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0076-win98-do-not-enable-unrouted-gpu-interrupts.patch" >/dev/null
        fi
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0023-xp-disable-tegra-soc-interrupt-branch.patch" >/dev/null
    fi

    local -a source_flags=("${FLAGS[@]}")
    if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
          "${NVX_WIN98_DIAG_SERIAL_RM_DEBUG:-0}" == 1 ]]; then
        source_flags+=(-DNVX_WIN98_DIAG_SERIAL_RM_DEBUG=1)
    fi
    if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 ||
          "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ]]; then
        local version_rel=src/common/inc/nvUnixVersion.h
        local version_copy="$OUT/openrm-patched/$version_rel"
        mkdir -p "$(dirname "$version_copy")"
        cp "$OPEN_GPU/$version_rel" "$version_copy"
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0002-xp-version-header.patch" >/dev/null
        local gsp_init_args_rel=src/nvidia/inc/kernel/gpu/gsp/gsp_init_args.h
        local gsp_init_args_copy="$OUT/openrm-patched/$gsp_init_args_rel"
        mkdir -p "$(dirname "$gsp_init_args_copy")"
        cp "$OPEN_GPU/$gsp_init_args_rel" "$gsp_init_args_copy"
        patch -p1 -d "$OUT/openrm-patched" \
            < "$ROOT/patches/openrm/0074-xp-x86-gsp-init-args-abi.patch" >/dev/null
        source_flags=("-I$OUT/openrm-patched/src/common/inc" "-I$OUT/openrm-patched/src/nvidia/inc/kernel" "${FLAGS[@]}")
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_SERIAL_RM_DEBUG:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_SERIAL_RM_DEBUG=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_VASPACE:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_VASPACE=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_FIFO_SKIP_PRESCHEDULE_DISABLE:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_FIFO_SKIP_PRESCHEDULE_DISABLE=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_FIFO_SKIP_PREALLOC_USERD_FREE:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_FIFO_SKIP_PREALLOC_USERD_FREE=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_FIFO_SKIP_BAR1_SNOOP_STOP:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_FIFO_SKIP_BAR1_SNOOP_STOP=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_FIFO_SKIP_SLI_BOOKKEEPING:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_FIFO_SKIP_SLI_BOOKKEEPING=1)
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_FIFO_SKIP_DUMMY_PAGE_FREE:-0}" == 1 ]]; then
            source_flags+=(-DNVX_WIN98_DIAG_FIFO_SKIP_DUMMY_PAGE_FREE=1)
        fi
    fi
    if [[ "${NVX_OPENRM_WIN98:-0}" == 1 ]]; then
        # The OpenRM manifest needs the target OS marker too; adapter-only
        # flags below do not reach upstream units such as osinit.c.
        source_flags+=(-DNVX_OPENRM_OS_WIN98=1)
    fi
    local rm_trace_patch_applied=0
    if [[ "${NVX_OPENRM_ADAPTERS_ONLY:-0}" != 1 ]]; then
    for source in "${SOURCES[@]}"; do
        printf '%s\t%s\n' "$index" "$source" >>"$OUT/$arch.sources"
        if [[ -n "${NVX_OPENRM_ONE:-}" &&
              ",${NVX_OPENRM_ONE}," != *",${source},"* ]]; then
            index=$((index + 1))
            continue
        fi
        local source_path="$OPEN_GPU/src/nvidia/$source"
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "kernel/vgpu/nv/rpc.c" ]]; then
            local rpc_alloc_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$rpc_alloc_trace_copy")"
            cp "$source_path" "$rpc_alloc_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0055-xp-trace-gsp-rm-allocation-failure.patch" >/dev/null
            source_path="$rpc_alloc_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/mem_mgr/arch/pascal/mem_mgr_scrub_gp100.c" ]]; then
            local scrub_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$scrub_trace_copy")"
            cp "$source_path" "$scrub_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0057-xp-trace-scrubber-construct-status.patch" >/dev/null
            source_path="$scrub_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/mem_mgr/mem_scrub.c" ]]; then
            local scrub_stage_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$scrub_stage_trace_copy")"
            cp "$source_path" "$scrub_stage_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0058-xp-trace-scrubber-init-stages.patch" >/dev/null
            source_path="$scrub_stage_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/mem_mgr/ce_utils.c" ]]; then
            local ce_utils_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$ce_utils_trace_copy")"
            cp "$source_path" "$ce_utils_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0059-xp-trace-ceutils-construction-stages.patch" >/dev/null
            source_path="$ce_utils_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/mem_mgr/arch/maxwell/mem_utils_gm107.c" ]]; then
            local memutils_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$memutils_trace_copy")"
            cp "$source_path" "$memutils_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0060-xp-trace-memutils-channel-init.patch" >/dev/null
            source_path="$memutils_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/mem_mgr/arch/volta/mem_mgr_gv100.c" ]]; then
            local doorbell_trace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$doorbell_trace_copy")"
            cp "$source_path" "$doorbell_trace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0061-xp-trace-doorbell-region.patch" >/dev/null
            source_path="$doorbell_trace_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu_mgr/gpu_mgr.c" ]]; then
            local gpumgr_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gpumgr_copy")"
            cp "$source_path" "$gpumgr_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0035-xp-trace-gpu-manager-attach.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0051-xp-trace-gpu-manager-state-load.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0073-xp-x86-oor-arch.patch" >/dev/null
            source_path="$gpumgr_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gpu.c" ]]; then
            local gpu_postconstruct_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gpu_postconstruct_copy")"
            cp "$source_path" "$gpu_postconstruct_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0036-xp-trace-gpu-postconstruct.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0037-xp-trace-gpu-child-object-failure.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0050-xp-trace-gpu-state-load-failure.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0062-xp-ignore-unsupported-optional-fabric-probe.patch" >/dev/null
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0077-win98-diagnostic-preunload-only.patch" >/dev/null
            fi
            source_path="$gpu_postconstruct_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/fifo/arch/maxwell/kernel_fifo_gm107.c" ]]; then
            local fifo_postload_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$fifo_postload_copy")"
            cp "$source_path" "$fifo_postload_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0052-xp-trace-kernel-fifo-post-load.patch" >/dev/null
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_FIFO_SKIP_PRESCHEDULE_DISABLE:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0078-win98-diagnostic-skip-fifo-preschedule-disable.patch" >/dev/null
            fi
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_FIFO_SKIP_PREALLOC_USERD_FREE:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0079-win98-diagnostic-skip-fifo-userd-free.patch" >/dev/null
            fi
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_FIFO_SKIP_BAR1_SNOOP_STOP:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0080-win98-diagnostic-skip-fifo-bar1-snoop-stop.patch" >/dev/null
            fi
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_FIFO_SKIP_SLI_BOOKKEEPING:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0081-win98-diagnostic-skip-fifo-sli-bookkeeping.patch" >/dev/null
            fi
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
                  "${NVX_WIN98_DIAG_FIFO_SKIP_DUMMY_PAGE_FREE:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0082-win98-diagnostic-skip-fifo-dummy-page-free.patch" >/dev/null
            fi
            source_path="$fifo_postload_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/fifo/kernel_fifo.c" ]]; then
            local fifo_callbacks_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$fifo_callbacks_copy")"
            cp "$source_path" "$fifo_callbacks_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0053-xp-trace-fifo-scheduling-callbacks.patch" >/dev/null
            if [[ "${NVX_OPENRM_WIN98:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0083-win98-trace-fifo-prescheduling-callbacks.patch" >/dev/null
            fi
            source_path="$fifo_callbacks_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gr/kernel_graphics.c" ]]; then
            local golden_channel_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$golden_channel_copy")"
            cp "$source_path" "$golden_channel_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0054-xp-trace-golden-channel-failure.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0056-xp-trace-graphics-post-scheduling-callback.patch" >/dev/null
            source_path="$golden_channel_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/kernel_gsp.c" ]]; then
            local kernel_gsp_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$kernel_gsp_copy")"
            cp "$source_path" "$kernel_gsp_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0038-xp-trace-kernel-gsp-construction.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0043-xp-trace-gsp-rm-ready-wait.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0049-xp-capture-gsp-startup-log-on-failure.patch" >/dev/null
            if [[ "${NVX_OPENRM_UNLOAD_STALE_WPR2:-0}" == 1 ]]; then
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0078-unload-stale-wpr2.patch" >/dev/null
            fi
            source_path="$kernel_gsp_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/arch/ampere/kernel_gsp_ga102.c" ]]; then
            local gsp_ampere_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gsp_ampere_copy")"
            cp "$source_path" "$gsp_ampere_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0047-xp-trace-gsp-bootstrap-memory.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0048-xp-trace-gsp-queue-init-arguments.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0084-xp-trace-ga102-gsp-bootstrap-stages.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0085-xp-trace-ga102-fwsec-frts-stage.patch" >/dev/null
            source_path="$gsp_ampere_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/arch/turing/kernel_gsp_frts_tu102.c" ]]; then
            local gsp_frts_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gsp_frts_copy")"
            cp "$source_path" "$gsp_frts_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0086-xp-trace-fwsec-execution.patch" >/dev/null
            source_path="$gsp_frts_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/arch/ampere/kernel_gsp_falcon_ga102.c" ]]; then
            local gsp_falcon_ga102_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gsp_falcon_ga102_copy")"
            cp "$source_path" "$gsp_falcon_ga102_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0087-xp-trace-ga102-hs-falcon.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0093-xp-diag-falcon-poll-limit-gsp.patch" >/dev/null
            source_path="$gsp_falcon_ga102_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/falcon/arch/turing/kernel_falcon_tu102.c" ]]; then
            local falcon_turing_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$falcon_turing_copy")"
            cp "$source_path" "$falcon_turing_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0093-xp-diag-falcon-poll-limit-turing.patch" >/dev/null
            source_path="$falcon_turing_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/kernel_gsp_fwsec.c" ]]; then
            local gsp_fwsec_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gsp_fwsec_copy")"
            cp "$source_path" "$gsp_fwsec_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0091-xp-fwsec-contiguous-sysmem.patch" >/dev/null
            source_path="$gsp_fwsec_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/falcon/arch/ampere/kernel_falcon_ga102.c" ]]; then
            local falcon_ga102_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$falcon_ga102_copy")"
            cp "$source_path" "$falcon_ga102_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0088-xp-trace-ga102-falcon-reset.patch" >/dev/null
            source_path="$falcon_ga102_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c" ]]; then
            local gsp_turing_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gsp_turing_copy")"
            cp "$source_path" "$gsp_turing_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0042-xp-trace-gsp-boot-turing.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0044-xp-trace-gsp-health-check.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0045-xp-trace-crashcat-report.patch" >/dev/null
            source_path="$gsp_turing_copy"
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "$source" == "src/kernel/mem_mgr/video_mem.c" ]]; then
            local video_mem_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$video_mem_copy")"
            cp "$source_path" "$video_mem_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0089-win98-trace-video-memory-allocation.patch" >/dev/null
            source_path="$video_mem_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "src/kernel/gpu/gsp/message_queue_cpu.c" ]]; then
            local message_queue_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$message_queue_copy")"
            cp "$source_path" "$message_queue_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0039-xp-trace-gsp-message-queue-init.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0046-xp-trace-gsp-queue-physical-layout.patch" >/dev/null
            source_path="$message_queue_copy"
        fi
        if [[ "$source" == "src/kernel/core/system.c" ||
              "$source" == "src/libraries/nvport/core/core.c" ||
              "$source" == "src/libraries/nvport/memory/memory_tracking.c" ]]; then
            if [[ "$rm_trace_patch_applied" == 0 ]]; then
                local rm_system_rel=src/nvidia/src/kernel/core/system.c
                local rm_port_rel=src/nvidia/src/libraries/nvport/core/core.c
                local rm_memory_rel=src/nvidia/src/libraries/nvport/memory/memory_tracking.c
                mkdir -p "$(dirname "$OUT/openrm-patched/$rm_system_rel")" \
                         "$(dirname "$OUT/openrm-patched/$rm_port_rel")" \
                         "$(dirname "$OUT/openrm-patched/$rm_memory_rel")"
                cp "$OPEN_GPU/$rm_system_rel" "$OUT/openrm-patched/$rm_system_rel"
                cp "$OPEN_GPU/$rm_port_rel" "$OUT/openrm-patched/$rm_port_rel"
                cp "$OPEN_GPU/$rm_memory_rel" "$OUT/openrm-patched/$rm_memory_rel"
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0032-xp-trace-global-rm-construction.patch" >/dev/null
                patch -p1 -d "$OUT/openrm-patched" \
                    < "$ROOT/patches/openrm/0033-xp-trace-nvport-memory-entry.patch" >/dev/null
                rm_trace_patch_applied=1
            fi
            source_path="$OUT/openrm-patched/src/nvidia/$source"
        fi
        if [[ "$source" == "generated/g_gpu_class_list.c" ||
              "$source" == src/kernel/gpu/arch/*/kern_gpu_*.c ]]; then
            # These upstream generated class/child tables contain entries for
            # optional RM features disabled by the XP profile. Filter only
            # those feature entries in temporary copies; keep GPU ID,
            # generation, and core-engine tables intact.
            local feature_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$feature_source_copy")"
            sed -e '/{ NV_CONFIDENTIAL_COMPUTE, ENG_CONF_COMPUTE },/d' \
                -e '/{ GP100_UVM_SW, ENG_SW },/d' \
                -e '/{ NV50_P2P, ENG_BUS },/d' \
                -e '/{ NV50_THIRD_PARTY_P2P, ENG_BUS },/d' \
                -e '/{ NVA081_VGPU_CONFIG, ENG_GPU },/d' \
                -e '/{ NVA084_KERNEL_HOST_VGPU_DEVICE, ENG_GPU },/d' \
                -e '/GPU_CHILD_PRESENT(ConfidentialCompute, 1),/d' \
                -e '/GPU_CHILD_PRESENT(KernelMIGManager, 1),/d' \
                -e '/GPU_CHILD_PRESENT(OBJGPUMON, 1),/d' \
                -e '/GPU_CHILD_PRESENT(OBJUVM, 1),/d' \
                -e '/GPU_CHILD_PRESENT(KernelNvlink, 1),/d' \
                -e '/GPU_CHILD_PRESENT(KernelCcu, 1),/d' \
                "$source_path" > "$feature_source_copy"
            source_path="$feature_source_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/osinit.c" ]]; then
            source_path="$OUT/openrm-patched/src/nvidia/$source"
        fi
        if [[ "$source" == "src/kernel/core/locks.c" ]]; then
            local gpu_locks_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gpu_locks_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$gpu_locks_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0070-xp-defer-isr-until-gpu-lock-release.patch" >/dev/null
            source_path="$gpu_locks_copy"
        fi
        if [[ "$source" == "src/kernel/rmapi/rmapi.c" ]]; then
            local rmapi_rel="src/nvidia/$source"
            local rmapi_copy="$OUT/openrm-patched/$rmapi_rel"
            mkdir -p "$(dirname "$rmapi_copy")"
            cp "$OPEN_GPU/$rmapi_rel" "$rmapi_copy"
            cp "$(dirname "$OPEN_GPU/$rmapi_rel")/entry_points.h" \
                "$(dirname "$rmapi_copy")/entry_points.h"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0072-xp-defer-isr-until-rmapi-unlock.patch" >/dev/null
            source_path="$rmapi_copy"
        fi
        if [[ "$source" == "src/kernel/gpu/intr/arch/turing/intr_tu102.c" ]]; then
            local turing_intr_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$turing_intr_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$turing_intr_copy"
            source_path="$turing_intr_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/unix_intr.c" ]]; then
            source_path="$OUT/openrm-patched/src/nvidia/$source"
        fi
        if [[ "$source" == "interface/deprecated/rmapi_gss_legacy_control.c" ]]; then
            local gss_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$gss_copy")"
            cp "$source_path" "$gss_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0024-xp-reject-deprecated-gss-control.patch" >/dev/null
            source_path="$gss_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/os.c" ]]; then
            local os_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$os_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$os_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0003-xp-os-source-compat.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0004-xp-keep-unix-os-backend-private.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0018-xp-disable-rm-initiated-pci-remove.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0020-xp-use-identity-iova-mappings.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0022-xp-reject-linux-user-cache-control.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0025-xp-disable-linux-crashlog-and-file-fbsr.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0026-xp-map-cache-flush-contracts.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0027-xp-disable-linux-fd-and-fabric-os-info.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0029-xp-route-memory-through-mdl-adapter.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0030-xp-route-platform-info-contracts.patch" >/dev/null
            source_path="$os_source_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/osunix.c" ]]; then
            local osunix_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$osunix_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$osunix_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0005-xp-route-osunix-policy-hook.patch" >/dev/null
            source_path="$osunix_source_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/unix_console.c" ]]; then
            local console_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$console_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$console_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0014-xp-reject-unix-console-controls.patch" >/dev/null
            source_path="$console_source_copy"
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 &&
              "$source" == "arch/nvalloc/unix/src/os-hypervisor.c" ]]; then
            local hypervisor_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$hypervisor_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$hypervisor_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0016-xp-disable-vgpu-hypervisor-hooks.patch" >/dev/null
            source_path="$hypervisor_source_copy"
        fi
        if [[ ( "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 ||
               "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ) &&
              "$source" == "arch/nvalloc/unix/src/osapi.c" ]]; then
            local osapi_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$osapi_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$osapi_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0017-xp-skip-linux-uefi-console-discovery.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0021-xp-disable-linux-i2c-adapter-registration.patch" >/dev/null
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0031-xp-disable-unix-user-events-mmap-and-p2p.patch" >/dev/null
            source_path="$osapi_source_copy"
        fi
        if [[ ( "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 ||
               "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ) &&
              "$source" == "arch/nvalloc/unix/src/dynamic-power.c" ]]; then
            local dynamic_power_source_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$dynamic_power_source_copy")"
            cp "$OPEN_GPU/src/nvidia/$source" "$dynamic_power_source_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0019-xp-disable-unix-dynamic-power.patch" >/dev/null
            source_path="$dynamic_power_source_copy"
        fi
        if [[ "$source" == "arch/nvalloc/unix/src/osmemdesc.c" ]]; then
            local osmemdesc_rel="src/nvidia/$source"
            local osmemdesc_copy="$OUT/openrm-patched/$osmemdesc_rel"
            mkdir -p "$(dirname "$osmemdesc_copy")"
            cp "$OPEN_GPU/$osmemdesc_rel" "$osmemdesc_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0013-xp-reject-unported-os-memory-imports.patch" >/dev/null
            source_path="$osmemdesc_copy"
        fi
        if [[ "$source" == "src/kernel/os/os_init.c" ]]; then
            local relative="src/nvidia/$source"
            local copy="$OUT/openrm-patched/$relative"
            mkdir -p "$(dirname "$copy")"
            cp "$OPEN_GPU/$relative" "$copy"
            patch -p1 -d "$OUT/openrm-patched" < "$ROOT/patches/openrm/0007-xp-query-supported-cpu-count.patch" >/dev/null
            source_path="$copy"
        fi
        if [[ "$source" == "src/kernel/rmapi/resource_desc.c" ]]; then
            local resource_desc_rel="src/nvidia/src/kernel/rmapi/resource_desc.c"
            local resource_list_rel="src/nvidia/src/kernel/rmapi/resource_list.h"
            local resource_desc_copy="$OUT/openrm-patched/$resource_desc_rel"
            mkdir -p "$(dirname "$resource_desc_copy")"
            cp "$OPEN_GPU/$resource_desc_rel" "$resource_desc_copy"
            cp "$OPEN_GPU/$resource_list_rel" "$OUT/openrm-patched/$resource_list_rel"
            cp "$OPEN_GPU/src/nvidia/src/kernel/rmapi/resource_desc.h" \
                "$OUT/openrm-patched/src/nvidia/src/kernel/rmapi/resource_desc.h"
            cp "$OPEN_GPU/src/nvidia/src/kernel/rmapi/resource_desc_flags.h" \
                "$OUT/openrm-patched/src/nvidia/src/kernel/rmapi/resource_desc_flags.h"
            cp "$OPEN_GPU/src/nvidia/src/kernel/rmapi/resource_list_required_includes.h" \
                "$OUT/openrm-patched/src/nvidia/src/kernel/rmapi/resource_list_required_includes.h"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0010-xp-disable-confidential-compute-resource-class.patch" >/dev/null
            awk '
                /^RS_ENTRY\(/ {
                    entry = $0
                    while (getline line > 0) {
                        entry = entry "\n" line
                        if (line ~ /^\)/)
                            break
                    }
                    if (entry ~ /GT200_DEBUGGER|MemoryMulticastFabric/)
                        next
                    print entry
                    next
                }
                { print }
            ' "$OUT/openrm-patched/$resource_list_rel" \
                > "$OUT/openrm-patched/$resource_list_rel.tmp"
            mv "$OUT/openrm-patched/$resource_list_rel.tmp" \
                "$OUT/openrm-patched/$resource_list_rel"
            if rg -q 'GT200_DEBUGGER|KernelSMDebuggerSession|MemoryMulticastFabric|NV_MEMORY_MULTICAST_FABRIC' \
                "$OUT/openrm-patched/$resource_list_rel"; then
                echo "XP resource overlay retained SM debugger registration" >&2
                return 1
            fi
            source_path="$resource_desc_copy"
        fi
        if [[ "$source" == "src/kernel/gpu/external_device/arch/kepler/kern_gsync_p2060.c" ]]; then
            local relative="src/nvidia/$source"
            local copy="$OUT/openrm-patched/$relative"
            mkdir -p "$(dirname "$copy")"
            cp "$OPEN_GPU/$relative" "$copy"
            patch -p1 -d "$OUT/openrm-patched" < "$ROOT/patches/openrm/0006-xp-gsync-control-token.patch" >/dev/null
            source_path="$copy"
        fi
        if [[ "$source" == "src/kernel/gpu/fifo/kernel_channel.c" ]]; then
            local channel_rel="src/nvidia/$source"
            local channel_copy="$OUT/openrm-patched/$channel_rel"
            mkdir -p "$(dirname "$channel_copy")"
            cp "$OPEN_GPU/$channel_rel" "$channel_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0009-xp-reject-cc-secure-channels.patch" >/dev/null
            source_path="$channel_copy"
        fi
        if [[ "$source" == "src/kernel/gpu/disp/disp_channel.c" ]]; then
            local disp_channel_rel="src/nvidia/$source"
            local disp_channel_copy="$OUT/openrm-patched/$disp_channel_rel"
            mkdir -p "$(dirname "$disp_channel_copy")"
            cp "$OPEN_GPU/$disp_channel_rel" "$disp_channel_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0072-xp-trace-display-context-channel-lookup.patch" >/dev/null
            source_path="$disp_channel_copy"
        fi
        if [[ "$source" == "src/kernel/rmapi/client.c" ]]; then
            local rm_client_rel="src/nvidia/$source"
            local rm_client_copy="$OUT/openrm-patched/$rm_client_rel"
            mkdir -p "$(dirname "$rm_client_copy")"
            cp "$OPEN_GPU/$rm_client_rel" "$rm_client_copy"
            source_path="$rm_client_copy"
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 &&
              "${NVX_WIN98_DIAG_VASPACE:-0}" == 1 &&
              "$source" == "src/kernel/mem_mgr/gpu_vaspace.c" ]]; then
            local vaspace_copy="$OUT/openrm-patched/src/nvidia/$source"
            mkdir -p "$(dirname "$vaspace_copy")"
            cp "$source_path" "$vaspace_copy"
            patch -p1 -d "$OUT/openrm-patched" \
                < "$ROOT/patches/openrm/0077-win98-trace-vaspace-construction.patch" >/dev/null
            source_path="$vaspace_copy"
        fi
        if [[ "$source" == "src/libraries/resserv/src/rs_client.c" ]]; then
            local rs_client_rel="src/nvidia/$source"
            local rs_client_copy="$OUT/openrm-patched/$rs_client_rel"
            mkdir -p "$(dirname "$rs_client_copy")"
            cp "$OPEN_GPU/$rs_client_rel" "$rs_client_copy"
            source_path="$rs_client_copy"
        fi
        if [[ "$source" == "src/libraries/resserv/src/rs_server.c" ]]; then
            local rs_server_rel="src/nvidia/$source"
            local rs_server_copy="$OUT/openrm-patched/$rs_server_rel"
            mkdir -p "$(dirname "$rs_server_copy")"
            cp "$OPEN_GPU/$rs_server_rel" "$rs_server_copy"
            source_path="$rs_server_copy"
        fi
        if [[ ( "${NVX_OPENRM_RELINK:-0}" == 1 ||
                "${NVX_OPENRM_RELINK_ARCH:-}" == "$arch" ) &&
              ( -z "${NVX_OPENRM_ONE:-}" ||
                ",${NVX_OPENRM_ONE}," != *",${source},"* ) &&
              -f "$OUT/$arch-$index.o" ]]; then
            local cached_source
            cached_source=$(awk -F '\t' -v i="$index" '$1 == i {print $2}' "$OUT/$arch.sources.previous")
            if [[ "$cached_source" != "$source" ]]; then
                echo "cached source mismatch at $arch/$index; rebuild without NVX_OPENRM_RELINK" >&2
                return 1
            fi
            index=$((index + 1))
            continue
        fi
        if ! "$cc" "${COMMON[@]}" "${source_flags[@]}" -c "$source_path" \
                -o "$OUT/$arch-$index.o" >"$OUT/$arch-$index.log" 2>&1; then
            failures=$((failures + 1))
            printf '%s\n' "$source" >>"$OUT/$arch.failures"
            rg -n -C 2 'error:|fatal error:|warning:' "$OUT/$arch-$index.log" \
                | head -80 >>"$OUT/$arch-errors.log" || true
        fi
        index=$((index + 1))
    done
    echo "[$arch] manifest C sources: ${#SOURCES[@]}"
    echo "[$arch] compiled: $((index - failures)); failed: $failures"
    if (( failures )); then
        cat "$OUT/$arch.failures"
        sed -n '1,160p' "$OUT/$arch-errors.log"
        return 1
    fi
    fi

    for source in nvx_openrm_os.c nvx_openrm_port.c nvx_openrm_memory.c \
                  nvx_openrm_usercopy.c \
                  nvx_openrm_timer.c \
                  nvx_openrm_disabled.c \
                  nvx_openrm_hal.c nvx_openrm_lifecycle.c \
                  nvx_openrm_rmapi.c nvx_mdl.c; do
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 && "$source" == nvx_mdl.c ]]; then
            # Win98 supplies the same opaque MDL contract over VMM-backed
            # page/common-buffer allocations in src_win98/shim/nvx_mdl_win98.c.
            continue
        fi
        adapter_flags=()
        if [[ "${NVX_NT31:-0}" == 1 ]]; then
            adapter_flags+=(-DNVX_NT31=1
                )
        fi
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 ]]; then
            # Compile the shared OpenRM adapters against the Win98 VxD ABI.
            # The upstream RM manifest remains the same; only the adapter
            # sources see the VxD target defines and its existing shims.
            adapter_flags+=(-D__VXDKERNEL__ -DNVX_WIN98=1
                            -DNVX_OPENRM_OS_WIN98=1
                            -DNVX_OPENRM_USE_UPSTREAM_MEMTRACK=1)
            if [[ "${NVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER=1)
            fi
            if [[ "${NVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS=1)
            fi
            if [[ "${NVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH=1)
            fi
            if [[ "${NVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST=1)
            fi
            if [[ "${NVX_WIN98_DIAG_SKIP_PERF_BOOST:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_SKIP_PERF_BOOST=1)
            fi
            if [[ "${NVX_WIN98_DIAG_DISABLE_NANO_TIMERS:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_DISABLE_NANO_TIMERS=1)
            fi
            if [[ "${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER=1)
            fi
            if [[ "${NVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER=1)
            fi
            if [[ "${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS=1)
            fi
            if [[ "${NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT=1)
            fi
            if [[ "${NVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT=1)
            fi
            if [[ "${NVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT=1)
            fi
            if [[ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS:-}" ]]; then
                if [[ ! "${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS}" =~ ^(0[xX])?[0-9a-fA-F]+$ ]]; then
                    echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS}" >&2
                    return 1
                fi
                adapter_flags+=(-DNVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS=${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS})
            fi
            if [[ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX:-}" ]]; then
                if [[ ! "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX}" =~ ^[0-9]+$ ]]; then
                    echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX}" >&2
                    return 1
                fi
                adapter_flags+=(-DNVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX=${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX})
            fi
            if [[ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN:-}" ]]; then
                if [[ ! "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN}" =~ ^[0-9]+$ ]]; then
                    echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN}" >&2
                    return 1
                fi
                adapter_flags+=(-DNVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN=${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN})
            fi
            for diag_index_var in NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN \
                                  NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX; do
                diag_index_value="${!diag_index_var:-}"
                if [[ -n "$diag_index_value" ]]; then
                    if [[ ! "$diag_index_value" =~ ^[0-9]+$ ]]; then
                        echo "Invalid $diag_index_var: $diag_index_value" >&2
                        return 1
                    fi
                    adapter_flags+=(-D${diag_index_var}=${diag_index_value})
                fi
            done
            if [[ "${NVX_WIN98_DIAG_PREUNLOAD_CONTINUE:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_PREUNLOAD_CONTINUE=1)
            fi
            if [[ "${NVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB:-0}" == 1 ]]; then
                adapter_flags+=(-DNVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB=1)
            fi
        fi
        if [[ "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ]]; then
            # These upstream units are present only in the init-support
            # profile. Keep fail-closed copies for the adapter-only profile.
            adapter_flags+=(-DNVX_OPENRM_HAS_UPSTREAM_OSAPI=1)
        fi
        # MinGW's x64 __try1 macro switches to .text internally; keep the
        # protected copier in the default text section and emit its unwind
        # procedure so its .seh handler metadata is attached to that function.
        if [[ "$source" == nvx_openrm_usercopy.c ]]; then
            adapter_flags+=(-fno-function-sections -fasynchronous-unwind-tables
                            -funwind-tables)
        fi
        "$cc" "${COMMON[@]}" "${FLAGS[@]}" "${adapter_flags[@]}" \
            -c "$ROOT/src_driver/$source" -o "$OUT/$arch-adapter-$source.o"
    done
    if [[ "${NVX_OPENRM_COMPILE_MINIPORT:-0}" == 1 ]]; then
        "$cc" "${COMMON[@]}" "${FLAGS[@]}" -c "$ROOT/src_driver/nvxmp.c" \
            -o "$OUT/$arch-miniport.o"
    fi
    if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 ]]; then
        cat >"$OUT/rm-init-root-$arch.c" <<'EOF'
#include <nv.h>
#include <osapi.h>
extern int RmInitRm(void);
int nvx_openrm_probe_global(void)
{
    return RmInitRm();
}
int nvx_openrm_probe_private(nv_state_t *nv)
{
    int status = RmInitPrivateState(nv);
    RmFreePrivateState(nv);
    return status;
}
int nvx_openrm_probe_adapter(nv_state_t *nv)
{
    int status = RmInitAdapter(nv);
    RmShutdownAdapter(nv);
    return status;
}
EOF
    else
        cat >"$OUT/rm-init-root-$arch.c" <<'EOF'
extern int RmInitRm(void);
int nvx_openrm_probe_global(void)
{
    return RmInitRm();
}
EOF
    fi
    "$cc" "${COMMON[@]}" "${FLAGS[@]}" \
        -c "$OUT/rm-init-root-$arch.c" -o "$OUT/rm-init-root-$arch.o"
}

for arch in "${ARCHES[@]}"; do
    case "$arch" in
        x64) compile_arch x86_64-w64-mingw32-gcc x64 ;;
        x86) compile_arch i686-w64-mingw32-gcc x86 ;;
        *) echo "unsupported NVX_OPENRM_ARCHES entry: $arch" >&2; exit 2 ;;
    esac
done

# The XP display miniport calls the upstream NVKMS kernel API directly.
# Compile the same upstream source manifest used by the diagnostic target and
# link those objects into the production PE, with nvx_nvkms_os.c providing the
# NT 5.x OS contract.
if [[ "${NVX_OPENRM_BUILD_FULL_DRIVER:-0}" == 1 ]]; then
    NVX_NVKMS_OUTPUT_DIR="$OUT/nvkms" \
        "$ROOT/src_driver/tools/compile_nvkms_manifest.sh"
fi

if [[ "${NVX_OPENRM_ADAPTER_ONLY:-0}" == 1 ]]; then
    echo "OpenRM XP adapter compile checks passed for x64 and x86."
    exit 0
fi

link_failures=0
for arch in "${ARCHES[@]}"; do
    if [[ "$arch" == x64 ]]; then
        linker=x86_64-w64-mingw32-ld
        nm=x86_64-w64-mingw32-nm
        bigobj_format=pe-bigobj-x86-64
        global_symbol=nvx_openrm_probe_global
        private_symbol=nvx_openrm_probe_private
        adapter_symbol=nvx_openrm_probe_adapter
        attach_symbol=nvx_openrm_attach_gpu
        detach_symbol=nvx_openrm_detach_gpu
    else
        linker=i686-w64-mingw32-ld
        nm=i686-w64-mingw32-nm
        bigobj_format=pe-bigobj-i386
        global_symbol=_nvx_openrm_probe_global
        private_symbol=_nvx_openrm_probe_private
        adapter_symbol=_nvx_openrm_probe_adapter
        attach_symbol=_nvx_openrm_attach_gpu
        detach_symbol=_nvx_openrm_detach_gpu
    fi
    # Restrict link inputs to exactly the current manifest. Reused output dirs
    # can contain obsolete objects from a previous, broader feature selection.
    manifest_objects=() adapter_objects=()
    while IFS=$'\t' read -r object_index object_source; do
        [[ -n "$object_index" ]] || continue
        manifest_objects+=("$OUT/$arch-$object_index.o")
    done <"$OUT/$arch.sources"
    for source in nvx_openrm_os.c nvx_openrm_port.c nvx_openrm_memory.c \
                  nvx_openrm_usercopy.c \
                  nvx_openrm_timer.c \
                  nvx_openrm_disabled.c \
                  nvx_openrm_hal.c nvx_openrm_lifecycle.c \
                  nvx_openrm_rmapi.c nvx_mdl.c; do
        if [[ "${NVX_OPENRM_WIN98:-0}" == 1 && "$source" == nvx_mdl.c ]]; then
            continue
        fi
        adapter_objects+=("$OUT/$arch-adapter-$source.o")
    done
    if [[ "$arch" == x64 ]]; then
        archiver=x86_64-w64-mingw32-ar
    else
        archiver=i686-w64-mingw32-ar
    fi
    "$archiver" rcs "$OUT/$arch-openrm-manifest.a" \
        "${manifest_objects[@]}" "${adapter_objects[@]}"
    if [[ "${NVX_OPENRM_DIRECT_LINK:-0}" == 1 ]]; then
        # Match NVIDIA's nv-kernel.o section-merging/garbage-collection link
        # shape, with COFF section names, and link the actual objects directly.
        # Diagnostic only: this relocatable closure reports unresolved
        # references retained by the selected roots; it is not a final link.
        direct_args=(-r --gc-sections --oformat="$bigobj_format"
                     -u "$global_symbol" -u "$private_symbol" -u "$adapter_symbol"
                     -u "$attach_symbol" -u "$detach_symbol")
        if [[ "$arch" == x64 ]]; then
            objcopy=x86_64-w64-mingw32-objcopy
            objdump=x86_64-w64-mingw32-objdump
            blob_format=pe-x86-64
            blob_machine=i386:x86-64
        else
            objcopy=i686-w64-mingw32-objcopy
            objdump=i686-w64-mingw32-objdump
            blob_format=pe-i386
            blob_machine=i386
        fi
        firmware_objects=()
        if [[ "${NVX_OPENRM_WIN98:-0}" != 1 ]]; then
            firmware_families=(ga10x tu10x)
            if [[ "${NVX_NT31:-0}" == 1 ]]; then
                # NT 3.1 cannot load a PE containing tens of MiB of firmware.
                # The NT31 callback reads the matching payload from System32.
                firmware_families=()
            fi
            for family in "${firmware_families[@]}"; do
                blob="$ROOT/dist_full/gsp_${family}.bin"
                blob_object="$OUT/$arch-gsp-${family}.o"
                [[ -f "$blob" ]] || { echo "missing firmware blob: $blob" >&2; exit 1; }
                (cd "$ROOT" && "$objcopy" -I binary -O "$blob_format" -B "$blob_machine" \
                    "dist_full/gsp_${family}.bin" "$blob_object")
                if [[ "$arch" == x86 ]]; then
                    "$objcopy" \
                        --redefine-sym "_binary_dist_full_gsp_${family}_bin_start=__binary_dist_full_gsp_${family}_bin_start" \
                        --redefine-sym "_binary_dist_full_gsp_${family}_bin_end=__binary_dist_full_gsp_${family}_bin_end" \
                        "$blob_object"
                fi
                firmware_objects+=("$blob_object")
            done
        fi
        "$linker" "${direct_args[@]}" \
            "$OUT/rm-init-root-$arch.o" \
            "${manifest_objects[@]}" "${adapter_objects[@]}" \
            "${firmware_objects[@]}" \
            -o "$OUT/$arch-openrm-direct.o"
        "$nm" -u "$OUT/$arch-openrm-direct.o" \
            | sed -E 's/^[[:space:]]*U[[:space:]]+//' \
            | sort -u > "$OUT/$arch-openrm-direct.undefined"
        "$objdump" -r "$OUT/$arch-openrm-direct.o" \
            | awk '/^[[:space:]]*[0-9a-fA-F]+[[:space:]]+(IMAGE_REL_|DISP32|DIR32|REL32)/ {print $NF}' \
            | sed -E 's/([+-]0x[[:xdigit:]]+)$//' \
            | sort -u > "$OUT/$arch-openrm-direct.relocations"
        comm -12 "$OUT/$arch-openrm-direct.undefined" \
            "$OUT/$arch-openrm-direct.relocations" \
            > "$OUT/$arch-openrm-direct.unresolved"
        echo "[$arch/direct-link] unresolved symbols: $(wc -l < "$OUT/$arch-openrm-direct.unresolved")"
        sed -n '1,160p' "$OUT/$arch-openrm-direct.unresolved"
        if [[ "${NVX_OPENRM_FINAL_LINK:-0}" == 1 ]]; then
            # A real PE link resolves platform imports and rejects every
            # remaining RM dependency. Never equate ld -r success with this.
            if [[ "$arch" == x64 ]]; then
                final_cc=x86_64-w64-mingw32-gcc
                import_paths=("-L$ROOT/src_driver")
            else
                final_cc=i686-w64-mingw32-gcc
                import_paths=()
            fi
            "$final_cc" -nostdlib -shared -Wl,--exclude-all-symbols \
                -Wl,--gc-sections -Wl,--entry="$global_symbol" \
                -Wl,--undefined="$private_symbol" -Wl,--undefined="$adapter_symbol" \
                -Wl,--undefined="$attach_symbol" -Wl,--undefined="$detach_symbol" \
                "$OUT/rm-init-root-$arch.o" \
                "${manifest_objects[@]}" "${adapter_objects[@]}" \
                "${firmware_objects[@]}" "${import_paths[@]}" \
                -lvideoprt -lntoskrnl -lhal -lgcc \
                -o "$OUT/$arch-openrm-link.dll" \
                >"$OUT/$arch-final-link.log" 2>&1 || {
                    cat "$OUT/$arch-final-link.log"
                    link_failures=$((link_failures + 1))
                }
            if [[ -f "$OUT/$arch-openrm-link.dll" ]]; then
                echo "[$arch] strict OpenRM PE link passed"
            fi
        fi
        continue
    fi
    if [[ "${NVX_OPENRM_BUILD_FULL_DRIVER:-0}" == 1 ]]; then
        # The combined miniport link below is the closure check for this mode.
        continue
    fi
    stages=(global)
    if [[ "${NVX_OPENRM_INCLUDE_OSINIT:-0}" == 1 ]]; then
        stages=(global private adapter)
    fi
    for stage in "${stages[@]}"; do
        case "$stage" in
            global) stage_symbol=$global_symbol ;;
            private) stage_symbol=$private_symbol ;;
            adapter) stage_symbol=$adapter_symbol ;;
        esac
        # BigObj permits large function-section closures; GC retains only the
        # selected lifecycle stage and the objects it references.
        "$linker" -r --gc-sections -u "$stage_symbol" \
            --oformat="$bigobj_format" \
            "$OUT/rm-init-root-$arch.o" \
            --start-group "$OUT/$arch-openrm-manifest.a" --end-group \
            -o "$OUT/$arch-$stage-closure.o"
        closure_unresolved=$("$nm" -u "$OUT/$arch-$stage-closure.o" \
            | sed 's/^[[:space:]]*U //' \
            | awk '$0 !~ /^\.(text|data|rdata|bss|pdata|xdata)(\$|$)/' \
            | sort -u | wc -l)
        echo "[$arch/$stage] partial COFF -r unresolved names (not a final link): $closure_unresolved"
        "$nm" -u "$OUT/$arch-$stage-closure.o" \
            | sed 's/^[[:space:]]*U //' \
            | awk '$0 !~ /^\.(text|data|rdata|bss|pdata|xdata)(\$|$)/' \
            | sort -u | head -60 || true
    done
done

if [[ "${NVX_OPENRM_BUILD_FULL_DRIVER:-0}" == 1 ]]; then
    for arch in "${ARCHES[@]}"; do
        if [[ "$arch" == x64 ]]; then
            cc=x86_64-w64-mingw32-gcc
            extra_flags=(-m64)
            entry=DriverEntry
            import_paths=("-L$ROOT/src_driver")
            definition_files=("$ROOT/src_driver/nvxmp.def")
            driver_output="$OUT/nvxmp-openrm.sys"
            if [[ "${NVX_WDDM_HOST:-0}" == 1 ]]; then
                # WDDM-hosted: the KMD (NVX_EXTRA_LINK_OBJECTS) owns DriverEntry
                # and the VideoPort services; nvxmp's entry is renamed.
                import_paths=()
                definition_files=()
                driver_output="$OUT/nvx-wddm-hosted64.sys"
            fi
        else
            cc=i686-w64-mingw32-gcc
            extra_flags=(-m32)
            entry=_DriverEntry@8
            import_paths=()
            definition_files=()
            driver_output="$OUT/nvxmp-openrm32.sys"
        fi

        manifest_objects=() adapter_objects=()
        while IFS=$'\t' read -r object_index object_source; do
            [[ -n "$object_index" ]] || continue
            manifest_objects+=("$OUT/$arch-$object_index.o")
        done <"$OUT/$arch.sources"
        for source in nvx_openrm_os.c nvx_openrm_port.c nvx_openrm_memory.c \
                      nvx_openrm_usercopy.c nvx_openrm_timer.c \
                      nvx_openrm_disabled.c nvx_openrm_hal.c \
                      nvx_openrm_lifecycle.c nvx_openrm_rmapi.c nvx_mdl.c; do
            adapter_objects+=("$OUT/$arch-adapter-$source.o")
        done

        if [[ "$arch" == x64 ]]; then
            objcopy=x86_64-w64-mingw32-objcopy
            blob_format=pe-x86-64
            blob_machine=i386:x86-64
        else
            objcopy=i686-w64-mingw32-objcopy
            blob_format=pe-i386
            blob_machine=i386
        fi
        firmware_objects=()
        firmware_families=(ga10x tu10x)
        if [[ "${NVX_NT31:-0}" == 1 ]]; then
            firmware_families=()
        fi
        for family in "${firmware_families[@]}"; do
            blob_object="$OUT/$arch-gsp-${family}.o"
            (cd "$ROOT" && "$objcopy" -I binary -O "$blob_format" \
                -B "$blob_machine" "dist_full/gsp_${family}.bin" "$blob_object")
            if [[ "$arch" == x86 ]]; then
                "$objcopy" \
                    --redefine-sym "_binary_dist_full_gsp_${family}_bin_start=__binary_dist_full_gsp_${family}_bin_start" \
                    --redefine-sym "_binary_dist_full_gsp_${family}_bin_end=__binary_dist_full_gsp_${family}_bin_end" \
                    "$blob_object"
            fi
            firmware_objects+=("$blob_object")
        done

        driver_flags=("${COMMON[@]}" "${FLAGS[@]}" "${extra_flags[@]}"
            -std=gnu11 -D_LANGUAGE_C -D__NO_CTYPE -O2 -nostdlib -fno-builtin
            -fno-stack-protector -Wall -Wextra -DNVX_OPENRM_FULL_RM=1
            -DNVX_ENABLE_EXPERIMENTAL_GSP=0
            -DNVX_ENABLE_UNSAFE_GSP_PROBE=0
            -DNVX_ENABLE_GR_CHANNEL_PROBE=0
            -DNVX_ENABLE_GR_PROMOTE_PROBE=0
            -DNVX_ENABLE_GR_SUBMISSION_PROBE=0
            -DNVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=0
            -DNVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=${NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP:-0}
            -DNVX_TRACE_HOTPATH=${NVX_TRACE_HOTPATH:-0}
            -DNVX_TRACE_ALLOCATIONS=${NVX_TRACE_ALLOCATIONS:-0}
            -DNVX_TRACE_FUNCTIONS=${NVX_TRACE_FUNCTIONS:-0}
            -DNVX_CAPTURE_NVC0_BATCHES=${NVX_CAPTURE_NVC0_BATCHES:-0}
            -DNVX_NVC0_PERF_SAMPLE_INTERVAL=${NVX_NVC0_PERF_SAMPLE_INTERVAL:-16384}
            -DNVX_OPENRM_USE_UPSTREAM_MEMTRACK=1
            -I"$ROOT/src_driver/include"
            -I"$OPEN_GPU/src/nvidia-modeset/os-interface/include"
            -I"$OPEN_GPU/src/nvidia-modeset/interface"
            -I"$OPEN_GPU/src/nvidia-modeset/include"
            -I"$OPEN_GPU/src/nvidia-modeset/kapi/interface"
            -I"$OPEN_GPU/src/common/modeset"
            -I"$OPEN_GPU/src/common/unix/common/inc")
        if [[ "${NVX_TRACE_FUNCTIONS:-0}" == 1 ]]; then
            driver_flags+=(-finstrument-functions)
        fi
        if [[ "${NVX_WDDM_HOST:-0}" == 1 ]]; then
            driver_flags+=(-DNVX_WDDM_HOSTED=1 -DDriverEntry=NvxMiniportDriverEntry -DExQueueWorkItem=NvxVpQueueWorkItem)
        fi
        if [[ "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ]]; then
            driver_flags+=(-DNVX_OPENRM_HAS_UPSTREAM_OSAPI=1)
        fi
        if [[ "${NVX_NT31:-0}" == 1 ]]; then
            driver_flags+=(-DNVX_NT31=1
                -DKeFlushWriteBuffer=NvxNt31FlushWriteBuffer)
        fi
        if [[ "${NVX_OPENRM_INCLUDE_UNIX_OS:-0}" == 1 ||
              "${NVX_OPENRM_INIT_SUPPORT:-0}" == 1 ]]; then
            driver_flags+=("-I$OUT/openrm-patched/src/common/inc")
        fi

        driver_sources=(
            "$ROOT/src_driver/nvxmp.c"
            "$ROOT/src_driver/nvx_gsp.c"
            "$ROOT/src_driver/nvx_gr_context.c"
            "$ROOT/src_driver/nvx_mmu.c"
            "$ROOT/src_driver/nvx_vbe.c"
            "$ROOT/src_driver/nvx_fw.c"
            "$ROOT/src_driver/nvx_vbios.c"
            "$ROOT/src_driver/nvx_rpc.c"
            "$ROOT/src_driver/nvx_seq.c"
            "$ROOT/src_driver/nvx_openrm_shim.c"
            "$ROOT/src_driver/nvx_nvkms_rm.c"
            "$ROOT/src_driver/nvx_nvkms_os.c"
            "$ROOT/src_driver/nvx_openrm_containers.c"
            "$ROOT/src_driver/nvx_openrm_policy.c"
            "$ROOT/src_driver/nvx_dplib_timer.c"
        )

        dplib_includes=(
            "$ROOT/src_driver" "$ROOT/src_driver/include"
            "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc"
            "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc/gsp"
            "$OPEN_GPU/src/common/shared/msgq/inc"
            "$OPEN_GPU/src/common/sdk/nvidia/inc"
            "$OPEN_GPU/src/common/sdk/nvidia/inc/hw"
            "$OPEN_GPU/src/common/shared/inc"
            "$OPEN_GPU/src/common/inc"
            "$OPEN_GPU/src/common/inc/displayport"
            "$OPEN_GPU/src/common/softfloat/nvidia"
            "$OPEN_GPU/src/common/softfloat/source/include"
            "$OPEN_GPU/src/common/unix/common/utils/interface"
            "$OPEN_GPU/src/common/unix/common/inc"
            "$OPEN_GPU/src/common/modeset"
            "$OPEN_GPU/src/common/modeset/timing"
            "$OPEN_GPU/src/nvidia-modeset/os-interface/include"
            "$OPEN_GPU/src/nvidia/arch/nvalloc/unix/include"
            "$OPEN_GPU/src/common/displayport/inc"
            "$OPEN_GPU/src/common/displayport/inc/dptestutil"
        )
        # The upstream NVKMS manifest already supplies the shared DisplayPort
        # library. Compile only the small XDDM-to-DPLib adapter here to avoid
        # duplicate DP symbols in the final driver.
        dplib_cpp_sources=(
            "$ROOT/src_driver/nvx_dplib.cpp"
            "$ROOT/src_driver/nvx_dplib_host.cpp"
        )
        dplib_objects=()
        if [[ "$arch" == x64 ]]; then
            cxx=x86_64-w64-mingw32-g++
        else
            cxx=i686-w64-mingw32-g++
        fi
        for dplib_source in "${dplib_cpp_sources[@]}"; do
            dplib_object="$OUT/$arch-dplib-$(basename "$dplib_source").o"
            dplib_flags=("${extra_flags[@]}" -std=gnu++11 -fno-rtti
                -fno-exceptions -fno-operator-names -fcheck-new
                -ffreestanding -fno-builtin -DNDEBUG -D_LANGUAGE_C
                -DNV_CPU_INTRINSICS_KERNEL -DNVX_OPENRM_FULL_RM=1)
            if [[ "${NVX_NT31:-0}" == 1 ]]; then
                dplib_flags+=(-DNVX_NT31=1)
            fi
            if [[ "${NVX_TRACE_FUNCTIONS:-0}" == 1 ]]; then
                dplib_flags+=(-finstrument-functions)
            fi
            if [[ "$arch" == x64 ]]; then
                dplib_flags+=(-mno-sse -mno-sse2 -mno-mmx -mno-3dnow)
            fi
            for include in "${dplib_includes[@]}"; do
                dplib_flags+=("-I$include")
            done
            "$cxx" "${dplib_flags[@]}" -c "$dplib_source" \
                -o "$dplib_object" >"$dplib_object.log" 2>&1 || {
                    cat "$dplib_object.log"
                    exit 1
                }
            dplib_objects+=("$dplib_object")
        done
        link_args=(-shared -Wl,--gc-sections -Wl,--entry="$entry"
            -Wl,--exclude-all-symbols
            -Wl,--subsystem=native:5.2 -Wl,--image-base,0x10000
            -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000
            -Wl,-Map="$OUT/$arch-nvxmp-openrm.map")
        extra_import_libraries=()
        if [[ -n "${NVX_EXTRA_IMPORT_LIBRARIES:-}" ]]; then
            read -r -a extra_import_libraries <<< "$NVX_EXTRA_IMPORT_LIBRARIES"
        fi
        runtime_libraries=(-lvideoprt "${extra_import_libraries[@]}" -lntoskrnl -lhal)
        if [[ "${NVX_WDDM_HOST:-0}" == 1 ]]; then
            runtime_libraries=(-lntoskrnl -lhal)
            link_args=("${link_args[@]/native:5.2/native:6.0}")
        fi
        if [[ "$arch" == x86 ]]; then
            # The PE32 driver exports no user-mode API; avoid auto-exporting
            # every RM/NVOC symbol, which would keep Linux-only sections live.
            link_args+=(-Wl,--exclude-all-symbols
                        "-Wl,--subsystem,native:${NVX_SUBSYSTEM_VERSION:-5.1}")
            runtime_libraries+=(-lgcc)
        fi

        nvkms_objects=("$OUT/nvkms/$arch/"[0-9]*.o)
        if [[ ! -f "${nvkms_objects[0]}" ]]; then
            echo "[$arch] missing linked upstream NVKMS objects" >&2
            exit 1
        fi

        # Upstream NVKMS embeds compressed head-surface shaders as read-only
        # objects; the driver must carry these binaries alongside its source
        # manifest just as the Linux module does.
        shader_objects=()
        for shader in maxwell pascal volta turing ampere hopper; do
            shader_file="$OUT/nvkms/$arch/${shader}_shaders.xz"
            shader_object="$OUT/nvkms/$arch/${shader}-shaders.o"
            xz -ce -C none \
                < "$OPEN_GPU/src/nvidia-modeset/src/shaders/g_${shader}_shaders" \
                > "$shader_file"
            (cd "$OUT/nvkms/$arch" && \
                "$objcopy" -I binary -O "$blob_format" -B "$blob_machine" \
                "${shader}_shaders.xz" "${shader}-shaders.o")
            if [[ "$arch" == x86 ]]; then
                "$objcopy" \
                    --redefine-sym "_binary_${shader}_shaders_xz_start=__binary_${shader}_shaders_xz_start" \
                    --redefine-sym "_binary_${shader}_shaders_xz_end=__binary_${shader}_shaders_xz_end" \
                    "$shader_object"
            fi
            shader_objects+=("$shader_object")
        done
        "${cc%gcc}windres" -I"$ROOT/build" "$ROOT/build/nvx_version.rc" "$OUT/$arch-version.o"
        if [[ "${NVX_WDDM_HOST:-0}" == 1 && "$arch" == x64 ]]; then
            # Win7 bugchecks (0xE4) on XP-style raw work items freed inside their
            # own routine; route the RM work queue through the shim's IO work items.
            "$objcopy" --redefine-sym ExQueueWorkItem=NvxVpQueueWorkItem \
                "$OUT/$arch-adapter-nvx_openrm_os.c.o"
        fi
        extra_link_objs=()
        if [[ -n "${NVX_EXTRA_LINK_OBJECTS:-}" ]]; then
            read -r -a extra_link_objs <<< "$NVX_EXTRA_LINK_OBJECTS"
        fi
        "$cc" "${driver_flags[@]}" "${driver_sources[@]}" \
            "${manifest_objects[@]}" "${adapter_objects[@]}" \
            "${dplib_objects[@]}" "${nvkms_objects[@]}" \
            "${shader_objects[@]}" "${firmware_objects[@]}" \
            "$OUT/$arch-version.o" "${definition_files[@]}" \
            "${extra_link_objs[@]}" \
            "${link_args[@]}" \
            "${import_paths[@]}" "${runtime_libraries[@]}" \
            -o "$driver_output" >"$OUT/$arch-full-driver-link.log" 2>&1 || {
                cat "$OUT/$arch-full-driver-link.log"
                exit 1
            }
        echo "[$arch] full OpenRM miniport PE link passed: $driver_output"
    done
fi

exit "$link_failures"
