#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OPEN_GPU="$ROOT/submodules/open-gpu-kernel-modules"
OUT=$(mktemp -d /tmp/nvx-openrm-core.XXXXXX)
trap 'rm -rf "$OUT"' EXIT

COMMON=(
    -std=gnu11 -DNVRM -D_LANGUAGE_C -D__NO_CTYPE
    '-DNV_VERSION_STRING="535.113.01"'
    -DPORT_IS_KERNEL_BUILD=1 -DPORT_IS_CHECKED_BUILD=0
    -DPORT_MODULE_atomic=1 -DPORT_MODULE_core=1 -DPORT_MODULE_cpu=1
    -DPORT_MODULE_crypto=1 -DPORT_MODULE_debug=0 -DPORT_MODULE_memory=1
    -DPORT_MODULE_safe=1 -DPORT_MODULE_string=1 -DPORT_MODULE_sync=1
    -DPORT_MODULE_thread=1 -DPORT_MODULE_util=1 -DPORT_MODULE_example=0
    -DPORT_MODULE_mmio=0 -DPORT_MODULE_time=0
    -DPORT_ATOMIC_64_BIT_SUPPORTED=1 -DNV_CONTAINERS_NO_TEMPLATES
    -DLOCK_VAL_ENABLED=0
    -include "$OPEN_GPU/src/common/sdk/nvidia/inc/cpuopsys.h"
    -include "$ROOT/src_driver/openrm_xp/compile_probe.h"
    -include "$OPEN_GPU/src/common/nvlink/interface/nvlink.h"
    -include "$OPEN_GPU/src/common/sdk/nvidia/inc/ctrl/ctrl0000/ctrl0000unix.h"
)

INCLUDES=(
    "$ROOT/src_driver"
    "$ROOT/src_driver/openrm_xp"
    "$OPEN_GPU/src/nvidia/kernel/inc"
    "$OPEN_GPU/src/nvidia/interface"
    "$OPEN_GPU/src/common/sdk/nvidia/inc"
    "$OPEN_GPU/src/common/sdk/nvidia/inc/hw"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/common/inc/gsp"
    "$OPEN_GPU/src/nvidia/arch/nvalloc/unix/include"
    "$OPEN_GPU/src/nvidia/inc"
    "$OPEN_GPU/src/nvidia/inc/os"
    "$OPEN_GPU/src/common/shared/inc"
    "$OPEN_GPU/src/common/shared/msgq/inc"
    "$OPEN_GPU/src/common/inc"
    "$OPEN_GPU/src/common/uproc/os/libos-v2.0.0/include"
    "$OPEN_GPU/src/common/uproc/os/common/include"
    "$OPEN_GPU/src/common/uproc/os/libos-v2.0.0/debug"
    "$OPEN_GPU/src/common/inc/swref"
    "$OPEN_GPU/src/common/inc/swref/published"
    "$OPEN_GPU/src/nvidia/generated"
    "$OPEN_GPU/src/common/nvswitch/kernel/inc"
    "$OPEN_GPU/src/common/nvswitch/interface"
    "$OPEN_GPU/src/common/nvswitch/common/inc"
    "$OPEN_GPU/src/common/inc/displayport"
    "$OPEN_GPU/src/common/nvlink/interface"
    "$OPEN_GPU/src/common/nvlink/inband/interface"
    "$OPEN_GPU/src/nvidia/src/mm/uvm/interface"
    "$OPEN_GPU/src/nvidia/inc/libraries"
    "$OPEN_GPU/src/nvidia/src/libraries"
    "$OPEN_GPU/src/nvidia/inc/kernel"
)

SOURCES=(
    src/kernel/core/system.c
    src/kernel/core/locks.c
    src/kernel/core/thread_state.c
    src/kernel/gpu_mgr/gpu_mgr.c
    src/kernel/gpu/gpu.c
    src/kernel/core/hal_mgr.c
    src/kernel/gpu/fifo/kernel_fifo_init.c
    src/kernel/gpu/fifo/kernel_fifo_ctrl.c
    src/kernel/gpu/gpu_access.c
    generated/g_rpc_iom.c
    kernel/vgpu/nv/rpc.c
    src/kernel/core/hal/hal.c
    src/kernel/core/hal/hals_stub.c
)

compile_target() {
    local compiler=$1
    local arch=$2
    local source
    local index=0
    local flags=()
    for include in "${INCLUDES[@]}"; do flags+=("-I$include"); done
    for source in "${SOURCES[@]}"; do
        echo "[$arch] $source"
        "$compiler" "${COMMON[@]}" "${flags[@]}" \
            -c "$OPEN_GPU/src/nvidia/$source" \
            -o "$OUT/$arch-$index.o"
        index=$((index + 1))
    done
}

compile_target x86_64-w64-mingw32-gcc x64
compile_target i686-w64-mingw32-gcc x86
echo "OpenRM core object compile checks passed for XP x64 and x86."
echo "This target performs relocatable compile checks; it does not link a complete RM or driver runtime."

# Compile the same core slices against project-owned XP headers too. The shared
# generated OBJOS translation unit uses the XP-owned os_custom overlay; Unix
# OS implementation files remain excluded.
XP_SOURCES=(
    src/libraries/nvoc/src/runtime.c
    src/libraries/nvport/core/core.c
    src/libraries/nvport/cpu/cpu_common.c
    src/libraries/nvport/crypto/crypto_random_xorshift.c
    src/libraries/nvport/string/string_generic.c
    generated/g_os_nvoc.c
    generated/g_system_nvoc.c
    generated/g_object_nvoc.c
    generated/g_client_nvoc.c
    generated/g_client_resource_nvoc.c
    generated/g_resource_nvoc.c
    generated/g_gpu_nvoc.c
    generated/g_gpu_mgr_nvoc.c
    generated/g_gpu_group_nvoc.c
    generated/g_gpu_db_nvoc.c
    generated/g_gpu_acct_nvoc.c
    generated/g_eng_state_nvoc.c
    generated/g_platform_request_handler_nvoc.c
    generated/g_hal_mgr_nvoc.c
    generated/g_hal_nvoc.c
    generated/g_rpc_iom.c
    generated/g_rs_client_nvoc.c
    generated/g_rs_resource_nvoc.c
    generated/g_rs_server_nvoc.c
    src/kernel/os/os_init.c
    src/kernel/rmapi/rpc_common.c
    src/kernel/core/system.c
    src/kernel/core/hal/hal.c
    src/kernel/core/locks.c
    src/kernel/core/thread_state.c
    src/kernel/gpu_mgr/gpu_mgr.c
    src/kernel/gpu/gpu.c
    src/kernel/core/hal_mgr.c
    src/kernel/gpu/fifo/kernel_fifo_init.c
    src/kernel/gpu/fifo/kernel_fifo_ctrl.c
    src/kernel/gpu/gpu_access.c
    src/kernel/gpu/arch/turing/kern_gpu_tu102.c
    src/kernel/gpu/arch/ampere/kern_gpu_ga100.c
    src/kernel/gpu/arch/ada/kern_gpu_ad102.c
    src/kernel/gpu/fifo/arch/turing/kernel_fifo_tu102.c
    src/kernel/gpu/gr/arch/turing/kgraphics_tu102.c
    src/kernel/gpu/gsp/arch/ada/kernel_gsp_ad102.c
    src/kernel/gpu/gsp/arch/ampere/kernel_gsp_ga102.c
    src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c
    src/kernel/gpu/gsp/kernel_gsp.c
    src/kernel/gpu/gsp/kernel_gsp_booter.c
    src/kernel/gpu/gsp/kernel_gsp_fwsec.c
    src/kernel/gpu/gpu_gspclient.c
    src/kernel/gpu/gpu_device_mapping.c
    src/kernel/gpu/gpu_engine_type.c
    src/kernel/gpu/gpu_register_access_map.c
    src/kernel/gpu/gpu_registry.c
    src/kernel/gpu/gpu_rmapi.c
    src/kernel/gpu/gpu_resource.c
    src/kernel/gpu/gpu_resource_desc.c
    src/kernel/rmapi/rmapi.c
    src/kernel/rmapi/client.c
    src/kernel/rmapi/client_resource.c
    src/kernel/rmapi/resource.c
    src/kernel/rmapi/resource_desc.c
    src/kernel/rmapi/alloc_free.c
    src/kernel/rmapi/control.c
    src/kernel/rmapi/entry_points.c
    src/kernel/mem_mgr/mem.c
    src/kernel/mem_mgr/vaspace.c
    src/kernel/mem_mgr/virt_mem_mgr.c
    src/kernel/mem_mgr/phys_mem.c
    src/kernel/mem_mgr/video_mem.c
    src/kernel/mem_mgr/system_mem.c
    src/kernel/os/os_stubs.c
)
XP_INCLUDES=("$ROOT/src_driver" "$ROOT/src_driver/openrm_xp")
for include in "${INCLUDES[@]}"; do
    [[ "$include" == */arch/nvalloc/unix/include ]] || XP_INCLUDES+=("$include")
done

compile_xp_target() {
    local compiler=$1
    local arch=$2
    local source
    local index=0
    local flags=()
    for include in "${XP_INCLUDES[@]}"; do flags+=("-I$include"); done
    for source in "${XP_SOURCES[@]}"; do
        echo "[$arch XP OS headers] $source"
        "$compiler" "${COMMON[@]}" -UPORT_MODULE_debug \
            -DPORT_MODULE_debug=1 "${flags[@]}" \
            -c "$OPEN_GPU/src/nvidia/$source" \
            -o "$OUT/$arch-xp-$index.o"
        index=$((index + 1))
    done
    echo "[$arch XP OS headers] project XP osInitObjOS hook"
    "$compiler" "${COMMON[@]}" "${flags[@]}" \
        -DNVX_OPENRM_FULL_RM=1 -c "$ROOT/src_driver/nvx_openrm_os.c" \
        -o "$OUT/$arch-xp-os-hook.o"
    echo "[$arch XP HAL] project registration entry point"
    "$compiler" "${COMMON[@]}" "${flags[@]}" \
        -c "$ROOT/src_driver/nvx_openrm_hal.c" \
        -o "$OUT/$arch-xp-hal-hook.o"
    echo "[$arch XP NvPort] project VideoPort and generic memory backends"
    "$compiler" "${COMMON[@]}" -UPORT_MODULE_debug \
        -DPORT_MODULE_debug=1 "${flags[@]}" \
        -c "$ROOT/src_driver/nvx_openrm_port.c" \
        -o "$OUT/$arch-xp-port.o"
    "$compiler" "${COMMON[@]}" -UPORT_MODULE_debug \
        -DPORT_MODULE_debug=1 "${flags[@]}" \
        -c "$ROOT/src_driver/nvx_openrm_memory.c" \
        -o "$OUT/$arch-xp-memory.o"
    echo "[$arch XP NvPort] upstream memory tracking implementation"
    "$compiler" "${COMMON[@]}" -UPORT_MODULE_debug \
        -DPORT_MODULE_debug=1 -DPORT_MEM_TRACK_PRINT_LEVEL=0 "${flags[@]}" \
        -c "$OPEN_GPU/src/nvidia/src/libraries/nvport/memory/memory_tracking.c" \
        -o "$OUT/$arch-xp-memory-tracking.o"
}

compile_xp_target x86_64-w64-mingw32-gcc x64
compile_xp_target i686-w64-mingw32-gcc x86

echo "Generated family HAL registration entrypoints compiled for x64:"
x86_64-w64-mingw32-nm -g --defined-only "$OUT/x64-xp-hal-hook.o" \
    | awk '{print $NF}' | rg '^registerHalModule_(TU|GA|AD|GH)' | sort -u
echo "Generated family HAL registration entrypoints compiled for x86:"
i686-w64-mingw32-nm -g --defined-only "$OUT/x86-xp-hal-hook.o" \
    | awk '{name=$NF; sub(/^_/, "", name); print name}' \
    | rg '^registerHalModule_(TU|GA|AD|GH)' | sort -u

# Combine the XP OS/system/generated classes into one relocatable object. This
# is deliberately not a driver link: unresolved RM services are retained and
# summarized so the next porting work is based on actual ABI dependencies.
x86_64-w64-mingw32-ld -r "$OUT"/x64-xp-*.o -o "$OUT/x64-rm-lifecycle.o"
echo "XP lifecycle slice unresolved symbols (relocatable link only):"
x86_64-w64-mingw32-nm -u "$OUT/x64-rm-lifecycle.o" \
    | sed 's/^[[:space:]]*U //' \
    | rg '^(os|port|obj|rm|threadState|registerHal|nvAssert|nvCheck|DBG|NVLOG|rpc|halmgr|gpu|memdesc|dma|hypervisor|prb|resserv|server|clSync|g_pSys|__nvoc)' \
    | sort -u | head -160 || true
echo "Unresolved x64 generated HAL registry symbols (expected none):"
x64_unresolved_registry=$(x86_64-w64-mingw32-nm -u "$OUT/x64-rm-lifecycle.o" \
    | sed 's/^[[:space:]]*U //' \
    | rg '^registerHalModule(_|$)' || true)
if [[ -n "$x64_unresolved_registry" ]]; then
    printf '%s\n' "$x64_unresolved_registry"
    exit 1
fi
echo "x64 generated HAL registry dependencies resolved by shared HAL manager."
for callback in osRmInitRm osMapKernelSpace osUnmapKernelSpace osMapGPU osUnmapGPU; do
    if x86_64-w64-mingw32-nm -u "$OUT/x64-rm-lifecycle.o" \
            | sed 's/^[[:space:]]*U //' | rg -q "^${callback}$"; then
        echo "Unresolved x64 XP VideoPort mapping callback: $callback" >&2
        exit 1
    fi
done
i686-w64-mingw32-ld -r "$OUT"/x86-xp-*.o -o "$OUT/x86-rm-lifecycle.o"
echo "XP x86 lifecycle slice unresolved symbols (relocatable link only):"
i686-w64-mingw32-nm -u "$OUT/x86-rm-lifecycle.o" \
    | sed 's/^[[:space:]]*U //' \
    | sed 's/^_//' \
    | rg '^(os|port|obj|rm|threadState|registerHal|nvAssert|nvCheck|DBG|NVLOG|rpc|halmgr|gpu|memdesc|dma|hypervisor|prb|resserv|server|clSync|g_pSys|__nvoc)' \
    | sort -u | head -160 || true
echo "Unresolved x86 generated HAL registry symbols (expected none):"
x86_unresolved_registry=$(i686-w64-mingw32-nm -u "$OUT/x86-rm-lifecycle.o" \
    | sed 's/^[[:space:]]*U //' \
    | sed 's/^_//' \
    | rg '^registerHalModule(_|$)' || true)
if [[ -n "$x86_unresolved_registry" ]]; then
    printf '%s\n' "$x86_unresolved_registry"
    exit 1
fi
echo "x86 generated HAL registry dependencies resolved by shared HAL manager."
for callback in osRmInitRm osMapKernelSpace osUnmapKernelSpace osMapGPU osUnmapGPU; do
    if i686-w64-mingw32-nm -u "$OUT/x86-rm-lifecycle.o" \
            | sed 's/^[[:space:]]*U //' | sed 's/^_//' \
            | rg -q "^${callback}$"; then
        echo "Unresolved x86 XP VideoPort mapping callback: $callback" >&2
        exit 1
    fi
done
echo "OpenRM core slices compile against XP shim headers for x64 and x86."
