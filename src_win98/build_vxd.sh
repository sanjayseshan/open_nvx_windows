#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

OBJ_DIR="$SCRIPT_DIR/obj_vxd"
mkdir -p "$OBJ_DIR"
mkdir -p "$ROOT_DIR/dist_win98"

CC="${CC:-i686-w64-mingw32-gcc}"
CXX="${CXX:-i686-w64-mingw32-g++}"
LD="${LD:-i686-w64-mingw32-ld}"
OBJCOPY="${OBJCOPY:-i686-w64-mingw32-objcopy}"
LIBGCC="${LIBGCC:-$($CC -print-libgcc-file-name)}"

OPEN_GPU_DIR="$ROOT_DIR/submodules/open-gpu-kernel-modules"
WIN98_SINGLE_MONITOR="${WIN98_SINGLE_MONITOR:-1}"
WIN98_OPENRM="${WIN98_OPENRM:-0}"
# Preserve the legacy VxD's historical GSP default when callers do not
# explicitly select the OpenRM profile.
NVX_ENABLE_EXPERIMENTAL_GSP="${NVX_ENABLE_EXPERIMENTAL_GSP:-1}"
# Legacy diagnostics remain available while the upstream OpenRM VxD path is
# being brought up. The OpenRM profile disables these custom GR probes.
NVX_ENABLE_GR_CHANNEL_PROBE="${NVX_ENABLE_GR_CHANNEL_PROBE:-1}"
NVX_ENABLE_GR_PROMOTE_PROBE="${NVX_ENABLE_GR_PROMOTE_PROBE:-1}"
NVX_ENABLE_GR_SUBMISSION_PROBE="${NVX_ENABLE_GR_SUBMISSION_PROBE:-0}"
NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE="${NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE:-0}"
CONTAINER_DIR="$OPEN_GPU_DIR/src/nvidia/src/libraries/containers"
CFLAGS="-m32 -O2 -ffunction-sections -fdata-sections -Wall -Wextra -Wno-unused-parameter -Wno-pointer-to-int-cast -fno-pie -fno-stack-protector -falign-functions=32 -falign-labels=16 -falign-loops=16 -falign-jumps=16 -D__VXDKERNEL__ -DNVX_WIN98=1 -DNVX_WIN98_SINGLE_MONITOR=$WIN98_SINGLE_MONITOR -I$ROOT_DIR/src_driver -I$ROOT_DIR/src_driver/include -I$ROOT_DIR/src_driver/openrm_xp -I$OPEN_GPU_DIR/src/nvidia/inc/kernel -I$OPEN_GPU_DIR/src/nvidia/generated -I$OPEN_GPU_DIR/src/nvidia/interface -I$OPEN_GPU_DIR/src/common/sdk/nvidia/inc -I$OPEN_GPU_DIR/src/common/inc -I$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/common/inc -I$OPEN_GPU_DIR/src/common/shared/msgq/inc -I$OPEN_GPU_DIR/kernel-open/common/inc -I$OPEN_GPU_DIR/src/nvidia/inc -I$OPEN_GPU_DIR/src/nvidia/inc/libraries -I$SCRIPT_DIR/shim -nostdlib -fno-builtin"
CFLAGS="$CFLAGS ${NVX_WIN98_EXTRA_CFLAGS:-}"

OPENRM_OBJECTS=()
if [ "$WIN98_OPENRM" = "1" ]; then
    CFLAGS="$CFLAGS -DNVX_OPENRM_FULL_RM=1 -DNVX_OPENRM_OS_WIN98=1 -DNVX_OPENRM_USE_UPSTREAM_MEMTRACK=1 -DNVX_ENABLE_EXPERIMENTAL_GSP=0 -DNVX_ENABLE_GR_CHANNEL_PROBE=0 -DNVX_ENABLE_GR_PROMOTE_PROBE=0 -DNVX_ENABLE_GR_SUBMISSION_PROBE=0 -DNVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=0"
    if [ "${NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET=1"
    fi
    if [ "${NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE=1"
    fi
    if [ "${NVX_WIN98_DIAG_SERIAL_RM_DEBUG:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SERIAL_RM_DEBUG=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_R0_CLOSEFILE:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_R0_CLOSEFILE=1"
    fi
    if [ "${NVX_WIN98_DIAG_KEEP_FW_STAGING:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_KEEP_FW_STAGING=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_R0_DLL_CLOSEFILE:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_R0_DLL_CLOSEFILE=1"
    fi
    if [ "${NVX_WIN98_DIAG_VASPACE:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_VASPACE=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_DPLIB:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_DPLIB=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_DPLIB_TIMEOUT_CALLBACK:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_DPLIB_TIMEOUT_CALLBACK=1"
    fi
    if [ "${NVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER=1"
    fi
    if [ "${NVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS=1"
    fi
    if [ "${NVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH=1"
    fi
    if [ "${NVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST=1"
    fi
    if [ "${NVX_WIN98_DIAG_SKIP_PERF_BOOST:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SKIP_PERF_BOOST=1"
    fi
    if [ "${NVX_WIN98_DIAG_DISABLE_NANO_TIMERS:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_DISABLE_NANO_TIMERS=1"
    fi
    if [ "${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER=1"
    fi
    if [ "${NVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER=1"
    fi
    if [ "${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS=1"
    fi
    if [ "${NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT=1"
    fi
    if [ "${NVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT=1"
    fi
    if [ "${NVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT:-0}" = "1" ]; then
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT=1"
    fi
    if [ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS:-}" ]; then
        case "${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS}" in
            0x[0-9a-fA-F]*|[0-9]*) ;;
            *) echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS}" >&2; exit 1 ;;
        esac
        CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS=${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS}"
    fi
    if [ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX:-}" ]; then
        case "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX}" in
            *[!0-9]*) echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX}" >&2; exit 1 ;;
            *) CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX=${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX}" ;;
        esac
    fi
    if [ -n "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN:-}" ]; then
        case "${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN}" in
            *[!0-9]*) echo "Invalid NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN: ${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN}" >&2; exit 1 ;;
            *) CFLAGS="$CFLAGS -DNVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN=${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN}" ;;
        esac
    fi
    for diag_index_var in NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN \
                          NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX; do
        diag_index_value="${!diag_index_var:-}"
        if [ -n "$diag_index_value" ]; then
            case "$diag_index_value" in
                *[!0-9]*) echo "Invalid $diag_index_var: $diag_index_value" >&2; exit 1 ;;
                *) CFLAGS="$CFLAGS -D$diag_index_var=$diag_index_value" ;;
            esac
        fi
    done
    OPENRM_OBJ_DIR="$OBJ_DIR/openrm-init"
    mkdir -p "$OPENRM_OBJ_DIR"
    if [ "${NVX_OPENRM_REUSE_OUTPUT:-0}" = "1" ]; then
        if [ ! -s "$OPENRM_OBJ_DIR/x86-openrm-manifest.a" ]; then
            echo "NVX_OPENRM_REUSE_OUTPUT=1 requested, but the Win98 OpenRM archive is missing." >&2
            exit 1
        fi
        echo "==> Reusing existing Win98 OpenRM 535 manifest archive."
    else
    echo "==> Building the upstream OpenRM 535 x86 manifest for Win98..."
    NVX_OPENRM_ARCHES=x86 NVX_OPENRM_WIN98=1 NVX_OPENRM_KEEP_OUTPUT=1 \
        NVX_OPENRM_DIRECT_LINK=1 \
        NVX_OPENRM_INCLUDE_OSINIT=1 NVX_OPENRM_INCLUDE_UNIX_OS=1 \
        NVX_OPENRM_INIT_SUPPORT=1 \
        NVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER="${NVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER:-0}" \
        NVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS="${NVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS:-0}" \
        NVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH="${NVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH:-0}" \
        NVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST="${NVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST:-0}" \
        NVX_WIN98_DIAG_SKIP_PERF_BOOST="${NVX_WIN98_DIAG_SKIP_PERF_BOOST:-0}" \
        NVX_WIN98_DIAG_SERIAL_RM_DEBUG="${NVX_WIN98_DIAG_SERIAL_RM_DEBUG:-0}" \
        NVX_WIN98_DIAG_VASPACE="${NVX_WIN98_DIAG_VASPACE:-0}" \
        NVX_WIN98_DIAG_DISABLE_NANO_TIMERS="${NVX_WIN98_DIAG_DISABLE_NANO_TIMERS:-0}" \
        NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER="${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER:-0}" \
        NVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER="${NVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER:-0}" \
        NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS="${NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS:-0}" \
        NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT="${NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT:-0}" \
        NVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT="${NVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT:-0}" \
        NVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT="${NVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT:-0}" \
        NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS="${NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS:-}" \
        NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX="${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX:-}" \
        NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN="${NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN:-}" \
        NVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY="${NVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY:-0}" \
        NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN="${NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN:-}" \
        NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX="${NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX:-}" \
        NVX_WIN98_DIAG_PREUNLOAD_CONTINUE="${NVX_WIN98_DIAG_PREUNLOAD_CONTINUE:-0}" \
        NVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB="${NVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB:-0}" \
        NVX_WIN98_DIAG_FIFO_SKIP_PRESCHEDULE_DISABLE="${NVX_WIN98_DIAG_FIFO_SKIP_PRESCHEDULE_DISABLE:-0}" \
        NVX_WIN98_DIAG_FIFO_SKIP_PREALLOC_USERD_FREE="${NVX_WIN98_DIAG_FIFO_SKIP_PREALLOC_USERD_FREE:-0}" \
        NVX_WIN98_DIAG_FIFO_SKIP_BAR1_SNOOP_STOP="${NVX_WIN98_DIAG_FIFO_SKIP_BAR1_SNOOP_STOP:-0}" \
        NVX_WIN98_DIAG_FIFO_SKIP_SLI_BOOKKEEPING="${NVX_WIN98_DIAG_FIFO_SKIP_SLI_BOOKKEEPING:-0}" \
        NVX_WIN98_DIAG_FIFO_SKIP_DUMMY_PAGE_FREE="${NVX_WIN98_DIAG_FIFO_SKIP_DUMMY_PAGE_FREE:-0}" \
        NVX_OPENRM_OUTPUT_DIR="$OPENRM_OBJ_DIR" \
        NVX_OPENRM_RELINK="${NVX_OPENRM_RELINK:-0}" \
        "$ROOT_DIR/src_driver/tools/compile_openrm_manifest.sh"
    fi
    # Keep upstream functions in their individual sections until the final
    # VxD link. The diagnostic relocatable closure coalesces reachable code
    # into one section and retains Linux OS entry points and compatibility
    # helpers that Win98 must never call. Linking the per-source archive lets
    # the VxD's --gc-sections discard those unused entry points and avoids
    # duplicate definitions already provided by the shared driver adapters.
    OPENRM_OBJECTS=("$OPENRM_OBJ_DIR/x86-openrm-manifest.a")
else
    CFLAGS="$CFLAGS -DNVX_ENABLE_EXPERIMENTAL_GSP=$NVX_ENABLE_EXPERIMENTAL_GSP -DNVX_ENABLE_GR_CHANNEL_PROBE=$NVX_ENABLE_GR_CHANNEL_PROBE -DNVX_ENABLE_GR_PROMOTE_PROBE=$NVX_ENABLE_GR_PROMOTE_PROBE -DNVX_ENABLE_GR_SUBMISSION_PROBE=$NVX_ENABLE_GR_SUBMISSION_PROBE -DNVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=$NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE"
fi

echo "==> 1. Assembling VxD entry and VMM wrappers..."
nasm -f win32 "$SCRIPT_DIR/vxd_entry.asm" -o "$OBJ_DIR/vxd_entry.o"
VMM_WRAPPER_DEFS=()
if [ "${NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET:-0}" = "1" ]; then
    VMM_WRAPPER_DEFS=(-D NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET=1)
fi
if [ "${NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE:-0}" = "1" ]; then
    VMM_WRAPPER_DEFS+=(-D NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE=1)
fi
nasm -f win32 "${VMM_WRAPPER_DEFS[@]}" "$SCRIPT_DIR/shim/vmm_wrappers.asm" -o "$OBJ_DIR/vmm_wrappers.o"

echo "==> Generating OpenRM policy adapters from the pinned submodule..."
python3 "$ROOT_DIR/src_driver/tools/import_openrm_policy.py" \
    "$OPEN_GPU_DIR" "$ROOT_DIR/src_driver/nvx_openrm_policy_generated.c"

echo "==> 2. Compiling VideoPort VxD shim..."
$CC $CFLAGS -c "$SCRIPT_DIR/shim/videoprt_shim.c" -o "$OBJ_DIR/videoprt_shim.o"

echo "==> 3. Compiling core driver modules..."
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_fw.c" -o "$OBJ_DIR/nvx_fw.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_rpc.c" -o "$OBJ_DIR/nvx_rpc.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_seq.c" -o "$OBJ_DIR/nvx_seq.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_mmu.c" -o "$OBJ_DIR/nvx_mmu.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_vbios.c" -o "$OBJ_DIR/nvx_vbios.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_gr_context.c" -o "$OBJ_DIR/nvx_gr_context.o"
$CC $CFLAGS -c "$SCRIPT_DIR/shim/nvx_mdl_win98.c" -o "$OBJ_DIR/nvx_mdl_win98.o"
if [ "$WIN98_OPENRM" != "1" ]; then
    $CC $CFLAGS -c "$SCRIPT_DIR/shim/nvx_nvkms_win98.c" -o "$OBJ_DIR/nvx_nvkms_win98.o"
fi
if [ "$WIN98_OPENRM" != "1" ]; then
    $CC $CFLAGS -c "$SCRIPT_DIR/shim/nvx_openrm_disabled_win98.c" -o "$OBJ_DIR/nvx_openrm_disabled_win98.o"
fi
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_shim.c" -o "$OBJ_DIR/nvx_openrm_shim.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_policy.c" -o "$OBJ_DIR/nvx_openrm_policy.o"
if [ "$WIN98_OPENRM" != "1" ]; then
    $CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_policy_generated.c" -o "$OBJ_DIR/nvx_openrm_policy_generated.o"
fi
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_containers.c" -o "$OBJ_DIR/nvx_openrm_containers.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_port.c" -o "$OBJ_DIR/nvx_openrm_port.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_openrm_rmapi.c" -o "$OBJ_DIR/nvx_openrm_rmapi.o"
$CC $CFLAGS -c "$CONTAINER_DIR/eheap/eheap_old.c" -o "$OBJ_DIR/eheap_old.o"
$CC $CFLAGS -c "$CONTAINER_DIR/btree/btree.c" -o "$OBJ_DIR/btree.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvx_gsp.c" -o "$OBJ_DIR/nvx_gsp.o"
$CC $CFLAGS -c "$ROOT_DIR/src_driver/nvxmp.c" -o "$OBJ_DIR/nvxmp.o"
$CC $CFLAGS -c "$OPEN_GPU_DIR/src/common/shared/msgq/msgq.c" -o "$OBJ_DIR/msgq.o"

if [ "$WIN98_OPENRM" = "1" ]; then
    echo "==> Compiling upstream DisplayPort adapter and Win98 timer bridge..."
    DPLIB_PATCHED_DIR="$OBJ_DIR/dplib-patched"
    DPLIB_PATCHED_TIMER="$DPLIB_PATCHED_DIR/src/common/displayport/src/dp_timer.cpp"
    mkdir -p "$(dirname "$DPLIB_PATCHED_TIMER")"
    cp "$OPEN_GPU_DIR/src/common/displayport/src/dp_timer.cpp" \
       "$DPLIB_PATCHED_TIMER"
    patch --silent -p1 -d "$DPLIB_PATCHED_DIR" \
        < "$ROOT_DIR/patches/openrm/0090-win98-trace-dplib-expired-targets.patch"
    DPLIB_INCLUDES=(
        -I"$ROOT_DIR/src_driver" -I"$ROOT_DIR/src_driver/include"
        -I"$SCRIPT_DIR/shim"
        -I"$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/common/inc"
        -I"$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/common/inc/gsp"
        -I"$OPEN_GPU_DIR/src/common/shared/msgq/inc"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/hw"
        -I"$OPEN_GPU_DIR/src/common/shared/inc"
        -I"$OPEN_GPU_DIR/src/common/inc"
        -I"$OPEN_GPU_DIR/src/common/inc/displayport"
        -I"$OPEN_GPU_DIR/src/common/softfloat/nvidia"
        -I"$OPEN_GPU_DIR/src/common/softfloat/source/include"
        -I"$OPEN_GPU_DIR/src/common/unix/common/utils/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/common/inc"
        -I"$OPEN_GPU_DIR/src/common/modeset"
        -I"$OPEN_GPU_DIR/src/common/modeset/timing"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/os-interface/include"
        -I"$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/unix/include"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc/dptestutil"
    )
    DPLIB_CXXFLAGS=(-m32 -O2 -ffunction-sections -fdata-sections
        -ffreestanding -fno-builtin -fno-stack-protector -fno-rtti
        -fno-exceptions -fno-operator-names -fcheck-new
        -DNDEBUG -D_LANGUAGE_C -DNV_CPU_INTRINSICS_KERNEL
        -DNVX_OPENRM_FULL_RM=1 -DNVX_OPENRM_OS_WIN98=1)
    DPLIB_OBJECTS=()
    for source in "$ROOT_DIR/src_driver/nvx_dplib.cpp" \
                  "$ROOT_DIR/src_driver/nvx_dplib_host.cpp" \
                  "$SCRIPT_DIR/shim/nvx_dplib_host_win98.cpp"; do
        compile_source="$source"
        if [ "$source" = "$OPEN_GPU_DIR/src/common/displayport/src/dp_timer.cpp" ]; then
            compile_source="$DPLIB_PATCHED_TIMER"
        fi
        object="$OBJ_DIR/dplib-$(basename "${source%.cpp}").o"
        "$CXX" "${DPLIB_CXXFLAGS[@]}" "${DPLIB_INCLUDES[@]}" \
            -c "$compile_source" -o "$object"
        DPLIB_OBJECTS+=("$object")
    done
    $CC $CFLAGS -c "$SCRIPT_DIR/shim/nvx_dplib_timer_win98.c" \
        -o "$OBJ_DIR/nvx_dplib_timer_win98.o"
    DPLIB_OBJECTS+=("$OBJ_DIR/nvx_dplib_timer_win98.o")

    # Compile upstream NVKMS for Win98 OpenRM
    echo "==> Compiling upstream NVKMS for Win98..."
    NVKMS_OUT_DIR="$OBJ_DIR/nvkms"
    mkdir -p "$NVKMS_OUT_DIR/x86"
    rm -f "$NVKMS_OUT_DIR/x86/"[0-9]*.o "$NVKMS_OUT_DIR/x86/nvkms-core.o"

    # Patch NVKMS sources for XP/Win98 diagnostics (reuse XP patches)
    PATCHED_NVKMS_DIR="$NVKMS_OUT_DIR/nvkms-patched"
    rm -rf "$PATCHED_NVKMS_DIR"
    mkdir -p "$PATCHED_NVKMS_DIR"
    cp -a "$OPEN_GPU_DIR/src/nvidia-modeset/src" "$PATCHED_NVKMS_DIR/src"
    for patch in "$ROOT_DIR/patches/nvkms/"*.patch; do
        [ -f "$patch" ] && patch -p1 -d "$PATCHED_NVKMS_DIR" < "$patch" >/dev/null
    done

    NVKMS_INCLUDES=(
        -I"$ROOT_DIR/src_driver" -I"$ROOT_DIR/src_driver/include"
        -I"$SCRIPT_DIR/shim"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/hw"
        -I"$OPEN_GPU_DIR/src/common/shared/inc"
        -I"$OPEN_GPU_DIR/src/common/inc"
        -I"$OPEN_GPU_DIR/src/common/softfloat/nvidia"
        -I"$OPEN_GPU_DIR/src/common/softfloat/source/include"
        -I"$OPEN_GPU_DIR/src/common/softfloat/source/8086-SSE"
        -I"$OPEN_GPU_DIR/src/common/unix/common/utils/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/common/inc"
        -I"$OPEN_GPU_DIR/src/common/modeset"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/os-interface/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/kapi/interface"
        -I"$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/unix/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/interface"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/kapi/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/generated"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc/dptestutil"
        -I"$OPEN_GPU_DIR/src/common/inc/displayport"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-3d/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-push/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-3d/include"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-push/include"
        -I"$OPEN_GPU_DIR/src/common/unix/xzminidec/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-headsurface"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/src/shaders"
    )

    NVKMS_CFLAGS=(-m32 -O2 -ffunction-sections -fdata-sections
        -ffreestanding -fno-builtin -fno-stack-protector
        -DNDEBUG -D_LANGUAGE_C -D__NO_CTYPE
        -DNV_CPU_INTRINSICS_KERNEL -DNVKMS_INCLUDE_HEADSURFACE=1
        -DNVT_USE_NVKMS -DSOFTFLOAT_ROUND_ODD
        -DSOFTFLOAT_FAST_DIV32TO16 -DSOFTFLOAT_FAST_DIV64TO32
        -DNVHDMIPKT_RM_CALLS_INTERNAL=0 -DNV_PUSH_IN_KERNEL
        -DNV_XZ_CUSTOM_MEM_HOOKS -DNV_XZ_USE_NVTYPES -DXZ_DEC_SINGLE
        -DNV_VERSION_STRING='"535.113.01"'
        -D__NV_UNIX_VERSION_H__
        "${NVKMS_INCLUDES[@]}"
        -include "$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/cpuopsys.h")

    mapfile -t NVKMS_C_SOURCES < <(sed -nE 's/^SRCS[[:space:]]*\+=[[:space:]]*([^[:space:]]+\.c)[[:space:]]*$/\1/p' "$OPEN_GPU_DIR/src/nvidia-modeset/srcs.mk")
    mapfile -t NVKMS_CXX_SOURCES < <(sed -nE 's/^SRCS_CXX[[:space:]]*\+=[[:space:]]*([^[:space:]]+\.cpp)[[:space:]]*$/\1/p' "$OPEN_GPU_DIR/src/nvidia-modeset/srcs.mk")

    n=0
    for src in "${NVKMS_C_SOURCES[@]}"; do
        obj="$NVKMS_OUT_DIR/x86/$n.o"
        source="$OPEN_GPU_DIR/src/nvidia-modeset/$src"
        if [[ "$src" == src/nvkms-evo.c || "$src" == src/nvkms-rm.c ||
              "$src" == src/nvkms-modeset.c || "$src" == src/nvkms-modepool.c ||
              "$src" == src/nvkms-hdmi.c || "$src" == src/nvkms-hw-flip.c ||
              "$src" == src/nvkms-dma.c || "$src" == src/nvkms-evo3.c ]]; then
            source="$PATCHED_NVKMS_DIR/$src"
        fi
        $CC "${NVKMS_CFLAGS[@]}" -c "$source" -o "$obj"
        n=$((n + 1))
    done
    for src in "${NVKMS_CXX_SOURCES[@]}"; do
        obj="$NVKMS_OUT_DIR/x86/$n.o"
        $CXX "${NVKMS_CFLAGS[@]}" -fno-rtti -fno-exceptions -fno-operator-names -fcheck-new \
            -c "$OPEN_GPU_DIR/src/nvidia-modeset/$src" -o "$obj"
        n=$((n + 1))
    done

    # Link NVKMS into a single relocatable object
    NVKMS_OBJECTS=()
    for ((i = 0; i < n; ++i)); do NVKMS_OBJECTS+=("$NVKMS_OUT_DIR/x86/$i.o"); done
    $LD -r --gc-sections -u _nvKmsModuleLoad -u _nvKmsModuleUnload -u _nvKmsIoctl \
        "${NVKMS_OBJECTS[@]}" -o "$NVKMS_OUT_DIR/x86/nvkms-core.o"

    echo "==> Compiling Win98 NVKMS OS interface..."
    NVKMS_OS_INCLUDES=(
        -I"$ROOT_DIR/src_driver" -I"$ROOT_DIR/src_driver/include"
        -I"$SCRIPT_DIR/shim"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc"
        -I"$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/hw"
        -I"$OPEN_GPU_DIR/src/common/shared/inc"
        -I"$OPEN_GPU_DIR/src/common/inc"
        -I"$OPEN_GPU_DIR/src/common/softfloat/nvidia"
        -I"$OPEN_GPU_DIR/src/common/softfloat/source/include"
        -I"$OPEN_GPU_DIR/src/common/softfloat/source/8086-SSE"
        -I"$OPEN_GPU_DIR/src/common/unix/common/utils/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/common/inc"
        -I"$OPEN_GPU_DIR/src/common/modeset"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/os-interface/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/kapi/interface"
        -I"$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/unix/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/interface"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/kapi/include"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/generated"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc"
        -I"$OPEN_GPU_DIR/src/common/displayport/inc/dptestutil"
        -I"$OPEN_GPU_DIR/src/common/inc/displayport"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-3d/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-push/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-3d/include"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-push/include"
        -I"$OPEN_GPU_DIR/src/common/unix/xzminidec/interface"
        -I"$OPEN_GPU_DIR/src/common/unix/nvidia-headsurface"
        -I"$OPEN_GPU_DIR/src/nvidia-modeset/src/shaders"
    )
    NVKMS_XP_FLAGS="-DNVX_OPENRM_OS_WIN98=1 -DNVX_OPENRM_FULL_RM=1 -DNVRM"
    NVKMS_XP_INCLUDES=(
        "${NVKMS_OS_INCLUDES[@]}"
        -I"$OPEN_GPU_DIR/src/nvidia/inc/os"
        -I"$OPEN_GPU_DIR/src/common/shared/msgq/inc"
        -I"$OPEN_GPU_DIR/src/common/inc/swref"
        -I"$OPEN_GPU_DIR/src/common/inc/swref/published"
    )
    # Shared XP adapter sources, built as-is (no Win98 copy of NVKMS OS code).
    $CC $CFLAGS $NVKMS_XP_FLAGS "${NVKMS_XP_INCLUDES[@]}" -c "$ROOT_DIR/src_driver/nvx_nvkms_os.c" -o "$OBJ_DIR/nvx_nvkms_os.o"
    $CC $CFLAGS $NVKMS_XP_FLAGS "${NVKMS_XP_INCLUDES[@]}" -c "$ROOT_DIR/src_driver/nvx_nvkms_rm.c" -o "$OBJ_DIR/nvx_nvkms_rm.o"
    # NT kernel API compatibility shim over the Win98 import table.
    $CC $CFLAGS -c "$SCRIPT_DIR/shim/nt_kernel_win98.c" -o "$OBJ_DIR/nt_kernel_win98.o"

    # Upstream NVKMS embeds compressed head-surface shaders as binary blobs; mirror
    # the XP manifest build (src_driver/tools/compile_openrm_manifest.sh).
    NVKMS_SHADER_OBJECTS=()
    for shader in maxwell pascal volta turing ampere hopper; do
        xz -ce -C none < "$OPEN_GPU_DIR/src/nvidia-modeset/src/shaders/g_${shader}_shaders" \
            > "$NVKMS_OUT_DIR/x86/${shader}_shaders.xz"
        (cd "$NVKMS_OUT_DIR/x86" && $OBJCOPY -I binary -O pe-i386 -B i386 \
            "${shader}_shaders.xz" "${shader}-shaders.o")
        $OBJCOPY \
            --redefine-sym "_binary_${shader}_shaders_xz_start=__binary_${shader}_shaders_xz_start" \
            --redefine-sym "_binary_${shader}_shaders_xz_end=__binary_${shader}_shaders_xz_end" \
            "$NVKMS_OUT_DIR/x86/${shader}-shaders.o"
        NVKMS_SHADER_OBJECTS+=("$NVKMS_OUT_DIR/x86/${shader}-shaders.o")
    done

fi

cat << 'EOF' > "$OBJ_DIR/vxd0.ld"
SECTIONS
{
    . = 0x00000000;
    .all : {
        KEEP(*(.text.entry))
        . = ALIGN(64);
        *videoprt_shim.o(.text*)
        . = ALIGN(64);
        *nvxmp.o(.text*)
        . = ALIGN(64);
        *nvx_openrm_shim.o(.text*)
        *nvx_openrm_policy.o(.text*)
        *nvx_openrm_policy_generated.o(.text*)
        *nvx_openrm_containers.o(.text*)
        *nvx_openrm_port.o(.text*)
        *nvx_openrm_rmapi.o(.text*)
        . = ALIGN(64);
        *nvx_gsp.o(.text*)
        *nvx_gr_context.o(.text*)
        *nvx_mdl_win98.o(.text*)
        *nvx_nvkms_win98.o(.text*)
        *nvx_openrm_disabled_win98.o(.text*)
        . = ALIGN(64);
        *nvx_fw.o(.text*)
        . = ALIGN(64);
        *nvx_rpc.o(.text*)
        . = ALIGN(64);
        *msgq.o(.text*)
        *eheap_old.o(.text*)
        *btree.o(.text*)
        . = ALIGN(64);
        *nvkms/x86/nvkms-core.o(.text*)
        . = ALIGN(64);
        *(.text*)
        . = ALIGN(4096);
        *(.rdata*)
        *(.rodata*)
        . = ALIGN(4096);
        *(.data*)
        . = ALIGN(4096);
        *(.bss*)
        *(COMMON)
    }
    /DISCARD/ : {
        *(.eh_frame*)
        *(.reloc*)
        *(.comment*)
        *(.note*)
    }
}
EOF

cat << 'EOF' > "$OBJ_DIR/vxd1.ld"
SECTIONS
{
    . = 0x00010000;
    .all : {
        KEEP(*(.text.entry))
        . = ALIGN(64);
        *videoprt_shim.o(.text*)
        . = ALIGN(64);
        *nvxmp.o(.text*)
        . = ALIGN(64);
        *nvx_openrm_shim.o(.text*)
        *nvx_openrm_policy.o(.text*)
        *nvx_openrm_policy_generated.o(.text*)
        *nvx_openrm_containers.o(.text*)
        *nvx_openrm_port.o(.text*)
        *nvx_openrm_rmapi.o(.text*)
        . = ALIGN(64);
        *nvx_gsp.o(.text*)
        *nvx_gr_context.o(.text*)
        *nvx_mdl_win98.o(.text*)
        . = ALIGN(64);
        *nvx_fw.o(.text*)
        . = ALIGN(64);
        *nvx_rpc.o(.text*)
        . = ALIGN(64);
        *msgq.o(.text*)
        *eheap_old.o(.text*)
        *btree.o(.text*)
        . = ALIGN(64);
        *nvkms/x86/nvkms-core.o(.text*)
        . = ALIGN(64);
        *(.text*)
        . = ALIGN(4096);
        *(.rdata*)
        *(.rodata*)
        . = ALIGN(4096);
        *(.data*)
        . = ALIGN(4096);
        *(.bss*)
        *(COMMON)
    }
    /DISCARD/ : {
        *(.eh_frame*)
        *(.reloc*)
        *(.comment*)
        *(.note*)
    }
}
EOF

OBJECTS=("$OBJ_DIR/vxd_entry.o" "$OBJ_DIR/vmm_wrappers.o" \
    "$OBJ_DIR/videoprt_shim.o" "$OBJ_DIR/nvx_mdl_win98.o" "$LIBGCC")
if [ "$WIN98_OPENRM" = "1" ]; then
    echo "==> 4. Building OpenRM 535 PE module (nvxrm.dll)..."
    $CC $CFLAGS -c "$SCRIPT_DIR/shim/win98_rm_imports.c" -o "$OBJ_DIR/win98_rm_imports.o"
    $LD -m i386pe -shared --gc-sections -e _NvxRmDllEntry@8 \
        -Map="$OBJ_DIR/nvxrm.map" \
        "$OBJ_DIR/win98_rm_imports.o" \
        "$OBJ_DIR/nvxmp.o" "$OBJ_DIR/nvx_gsp.o" \
        "$OBJ_DIR/nvx_gr_context.o" \
        "$OBJ_DIR/nvx_nvkms_os.o" "$OBJ_DIR/nvx_nvkms_rm.o" \
        "$OBJ_DIR/nt_kernel_win98.o" \
        "$OBJ_DIR/nvx_fw.o" "$OBJ_DIR/nvx_rpc.o" "$OBJ_DIR/nvx_seq.o" \
        "$OBJ_DIR/nvx_mmu.o" "$OBJ_DIR/nvx_vbios.o" \
        "$OBJ_DIR/nvx_openrm_shim.o" "$OBJ_DIR/nvx_openrm_policy.o" \
        "$OBJ_DIR/nvx_openrm_containers.o" "$OBJ_DIR/nvx_openrm_port.o" \
        "$OBJ_DIR/nvx_openrm_rmapi.o" \
        "${DPLIB_OBJECTS[@]}" \
        "$OBJ_DIR/eheap_old.o" "$OBJ_DIR/btree.o" "$OBJ_DIR/msgq.o" \
        "${OPENRM_OBJECTS[@]}" \
        "$OBJ_DIR/nvkms/x86/nvkms-core.o" \
        "${NVKMS_SHADER_OBJECTS[@]}" \
        "$LIBGCC" \
        -o "$ROOT_DIR/dist_win98/nvxrm.dll"
else
    OBJECTS+=("$OBJ_DIR/nvxmp.o" "$OBJ_DIR/nvx_gsp.o" \
        "$OBJ_DIR/nvx_gr_context.o" "$OBJ_DIR/nvx_nvkms_win98.o" \
        "$OBJ_DIR/nvx_fw.o" "$OBJ_DIR/nvx_rpc.o" "$OBJ_DIR/nvx_seq.o" \
        "$OBJ_DIR/nvx_mmu.o" "$OBJ_DIR/nvx_vbios.o" \
        "$OBJ_DIR/nvx_openrm_shim.o" "$OBJ_DIR/nvx_openrm_policy.o" \
        "$OBJ_DIR/nvx_openrm_containers.o" "$OBJ_DIR/nvx_openrm_port.o" \
        "$OBJ_DIR/nvx_openrm_rmapi.o" \
        "$OBJ_DIR/eheap_old.o" "$OBJ_DIR/btree.o" "$OBJ_DIR/msgq.o" \
        "$OBJ_DIR/nvx_openrm_policy_generated.o" \
        "$OBJ_DIR/nvx_openrm_disabled_win98.o")
fi

echo "==> 5. Linking base 0 and base 0x10000 images..."
$LD -m i386pe --gc-sections --image-base 0x00000000 -T "$OBJ_DIR/vxd0.ld" "${OBJECTS[@]}" -o "$OBJ_DIR/a0.pe"
$LD -m i386pe --gc-sections --image-base 0x00010000 -T "$OBJ_DIR/vxd1.ld" "${OBJECTS[@]}" -o "$OBJ_DIR/a1.pe"

$OBJCOPY -O binary "$OBJ_DIR/a0.pe" "$OBJ_DIR/a0.bin"
$OBJCOPY -O binary "$OBJ_DIR/a1.pe" "$OBJ_DIR/a1.bin"

echo "==> 6. Generating final 32-bit LE VxD (nvx.vxd)..."
python3 "$SCRIPT_DIR/tools/mkvxd32.py" NVX "$OBJ_DIR/a0.bin" "$OBJ_DIR/a1.bin" "$ROOT_DIR/dist_win98/nvx.vxd"

echo "==> 7. Preparing optional secondary utility and assembling slog.com..."
if [ "$WIN98_SINGLE_MONITOR" != "1" ]; then
    $CC -O2 -s -mwindows -o "$ROOT_DIR/dist_win98/attach_sec.exe" "$SCRIPT_DIR/attach_sec.c" -luser32
else
    echo "==> Single-monitor target: skipping attach_sec.exe"
fi
nasm -f bin "$SCRIPT_DIR/serial_log.asm" -o "$SCRIPT_DIR/slog.com"

ls -lh "$ROOT_DIR/dist_win98/nvx.vxd" "$SCRIPT_DIR/slog.com"
if [ "$WIN98_SINGLE_MONITOR" != "1" ]; then
    ls -lh "$ROOT_DIR/dist_win98/attach_sec.exe"
fi
echo "==> VxD build complete!"
