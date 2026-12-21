#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DRIVER_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT_DIR="$(cd "$DRIVER_DIR/.." && pwd)"
OPEN_GPU_DIR="$ROOT_DIR/submodules/open-gpu-kernel-modules"
MODESET_DIR="$OPEN_GPU_DIR/src/nvidia-modeset"
OUT_DIR="${NVX_NVKMS_OUTPUT_DIR:-/tmp/nvx-nvkms-xp}"
PATCHED_MODESET_DIR="$OUT_DIR/nvkms-patched"

mkdir -p "$OUT_DIR/x64" "$OUT_DIR/x86"
rm -f "$OUT_DIR/x64/"[0-9]*.o "$OUT_DIR/x64/nvkms-core.o" \
      "$OUT_DIR/x86/"[0-9]*.o "$OUT_DIR/x86/nvkms-core.o"

# Keep local XP diagnostics out of the OpenRM/NVKMS submodule. Compile the
# project patch from a temporary source overlay instead.
rm -rf "$PATCHED_MODESET_DIR"
mkdir -p "$PATCHED_MODESET_DIR"
cp -a "$MODESET_DIR/src" "$PATCHED_MODESET_DIR/src"
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0001-xp-trace-evo-core-allocation.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0002-xp-trace-modeset-validation-exits.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0003-xp-trace-flip-validation.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0004-xp-trace-modeset-flip-update.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0005-xp-trace-flip-update-internals.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0006-xp-trace-modeset-mode-rejection.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0007-xp-trace-modeset-validation-stages.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0008-xp-trace-mode-validation-phase.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0009-xp-trace-modeset-phases.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0010-xp-trace-modeset-transition.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0011-xp-trace-modeset-commit.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0012-xp-trace-modeset-dp-imp.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0013-xp-trace-evo-notifier-fault.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0014-xp-trace-proposed-head-attach.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0015-xp-trace-head-reassignment.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0016-xp-trace-evo-update-kick.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0017-xp-flush-cached-evo-dma.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0018-xp-trace-core-hal-init.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0019-xp-trace-evo-flip-lock-state.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0020-xp-trace-evo-kickoff-progress.patch" \
    >/dev/null
patch -p1 -d "$PATCHED_MODESET_DIR" \
    < "$ROOT_DIR/patches/nvkms/0021-xp-disable-unix-hdmi-audio-power.patch" \
    >/dev/null

mapfile -t C_SOURCES < <(sed -nE 's/^SRCS[[:space:]]*\+=[[:space:]]*([^[:space:]]+\.c)[[:space:]]*$/\1/p' "$MODESET_DIR/srcs.mk" \
    | grep -v '^../common/shared/nvstatus/nvstatus.c$')
mapfile -t CXX_SOURCES < <(sed -nE 's/^SRCS_CXX[[:space:]]*\+=[[:space:]]*([^[:space:]]+\.cpp)[[:space:]]*$/\1/p' "$MODESET_DIR/srcs.mk")

INCLUDES=(
    "$OPEN_GPU_DIR/src/common/sdk/nvidia/inc"
    "$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/hw"
    "$OPEN_GPU_DIR/src/common/shared/inc"
    "$OPEN_GPU_DIR/src/common/inc"
    "$OPEN_GPU_DIR/src/common/softfloat/nvidia"
    "$OPEN_GPU_DIR/src/common/softfloat/source/include"
    "$OPEN_GPU_DIR/src/common/softfloat/source/8086-SSE"
    "$OPEN_GPU_DIR/src/common/unix/common/utils/interface"
    "$OPEN_GPU_DIR/src/common/unix/common/inc"
    "$OPEN_GPU_DIR/src/common/modeset"
    "$MODESET_DIR/os-interface/include"
    "$MODESET_DIR/kapi/interface"
    "$OPEN_GPU_DIR/src/nvidia/arch/nvalloc/unix/include"
    "$MODESET_DIR/interface"
    "$MODESET_DIR/include"
    "$MODESET_DIR/kapi/include"
    "$MODESET_DIR/generated"
    "$OPEN_GPU_DIR/src/common/displayport/inc"
    "$OPEN_GPU_DIR/src/common/displayport/inc/dptestutil"
    "$OPEN_GPU_DIR/src/common/inc/displayport"
    "$OPEN_GPU_DIR/src/common/unix/nvidia-3d/interface"
    "$OPEN_GPU_DIR/src/common/unix/nvidia-push/interface"
    "$OPEN_GPU_DIR/src/common/unix/nvidia-3d/include"
    "$OPEN_GPU_DIR/src/common/unix/nvidia-push/include"
    "$OPEN_GPU_DIR/src/common/unix/xzminidec/interface"
    "$OPEN_GPU_DIR/src/common/unix/nvidia-headsurface"
    "$MODESET_DIR/src/shaders"
)

COMMON_FLAGS=(
    -O2 -DNDEBUG
    -ffreestanding -fno-builtin -fno-stack-protector
    -ffunction-sections -fdata-sections
    -DNV_VERSION_STRING='"535.113.01"'
    -D__NV_UNIX_VERSION_H__
)
if [[ "${NVX_TRACE_FUNCTIONS:-0}" == 1 ]]; then
    COMMON_FLAGS+=(-DNVX_TRACE_FUNCTIONS=1 -finstrument-functions)
fi

# NVKMS includes nvUnixVersion.h solely to obtain the RM version string. XP
# uses the same upstream NVKMS sources, but is not a UNIX target, so define
# the source guard and exact version without enabling NV_LINUX/NV_BSD paths.
compile_arch() {
    local arch="$1" cc="$2" cxx="$3"
    local arch_out="$OUT_DIR/$arch"
    local -a include_flags=()
    local i src obj
    local failed=0
    for i in "${INCLUDES[@]}"; do include_flags+=("-I$i"); done

    local -a c_flags=(
        "${COMMON_FLAGS[@]}" -std=gnu11 -D_LANGUAGE_C -D__NO_CTYPE
        -DNV_CPU_INTRINSICS_KERNEL -DNVKMS_INCLUDE_HEADSURFACE=1
        -DNVT_USE_NVKMS -DSOFTFLOAT_ROUND_ODD
        -DSOFTFLOAT_FAST_DIV32TO16 -DSOFTFLOAT_FAST_DIV64TO32
        -DNVHDMIPKT_RM_CALLS_INTERNAL=0 -DNV_PUSH_IN_KERNEL
        -DNV_XZ_CUSTOM_MEM_HOOKS -DNV_XZ_USE_NVTYPES -DXZ_DEC_SINGLE
        "${include_flags[@]}"
        -include "$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/cpuopsys.h"
    )
    local -a cxx_flags=(
        "${COMMON_FLAGS[@]}" -std=gnu++11
        -DNV_CPU_INTRINSICS_KERNEL -DNVKMS_INCLUDE_HEADSURFACE=1
        -fno-rtti -fno-exceptions -fno-operator-names -fcheck-new
        "${include_flags[@]}"
        -include "$OPEN_GPU_DIR/src/common/sdk/nvidia/inc/cpuopsys.h"
    )

    if [[ "$arch" == x64 ]]; then
        c_flags+=(-mno-sse -mno-sse2 -mno-mmx -mno-3dnow)
        cxx_flags+=(-mno-sse -mno-sse2 -mno-mmx -mno-3dnow)
    fi

    local n=0 total=$((${#C_SOURCES[@]} + 1 + ${#CXX_SOURCES[@]}))
    for src in "${C_SOURCES[@]}"; do
        obj="$arch_out/$n.o"
        local source="$MODESET_DIR/$src"
        if [[ "$src" == src/nvkms-evo.c || "$src" == src/nvkms-rm.c ||
              "$src" == src/nvkms-modeset.c || "$src" == src/nvkms-modepool.c ||
              "$src" == src/nvkms-hdmi.c ||
              "$src" == src/nvkms-hw-flip.c ||
              "$src" == src/nvkms-dma.c ||
              "$src" == src/nvkms-evo3.c ]]; then
            source="$PATCHED_MODESET_DIR/$src"
        fi
        if ! "$cc" "${c_flags[@]}" -c "$source" -o "$obj" \
                >"$obj.log" 2>&1; then
            cat "$obj.log" >&2
            failed=1
        fi
        n=$((n + 1))
    done
    # WDDM: forwards NVKMS' vblank callback to the display miniport (unreferenced, so dropped by --gc-sections elsewhere).
    obj="$arch_out/$n.o"
    if ! "$cc" "${c_flags[@]}" -c "$DRIVER_DIR/nvx_nvkms_vblank.c" -o "$obj" >"$obj.log" 2>&1; then
        cat "$obj.log" >&2
        failed=1
    fi
    n=$((n + 1))
    for src in "${CXX_SOURCES[@]}"; do
        obj="$arch_out/$n.o"
        if ! "$cxx" "${cxx_flags[@]}" -c "$MODESET_DIR/$src" -o "$obj" \
                >"$obj.log" 2>&1; then
            cat "$obj.log" >&2
            failed=1
        fi
        n=$((n + 1))
    done

    if (( failed )); then
        echo "[$arch] NVKMS compile failed; see $arch_out/*.log" >&2
        return 1
    fi

    # Keep the lifecycle and kernel ioctl entry points live for a relocatable
    # probe. The partial link deliberately does not resolve platform hooks;
    # a production link still needs the XP kernel-interface implementation.
    local -a objects=()
    for ((i = 0; i < total; ++i)); do objects+=("$arch_out/$i.o"); done
    local linker
    if [[ "$arch" == x64 ]]; then linker=x86_64-w64-mingw32-ld; else linker=i686-w64-mingw32-ld; fi
    local prefix=""
    [[ "$arch" == x86 ]] && prefix="_"
    "$linker" -r --gc-sections -u "${prefix}nvKmsModuleLoad" \
        -u "${prefix}nvKmsModuleUnload" -u "${prefix}nvKmsIoctl" \
        "${objects[@]}" -o "$arch_out/nvkms-core.o"
    printf '[%s] upstream NVKMS C/C++ sources compiled: %s; relocatable entry probe created (OS hooks remain unresolved)\n' "$arch" "$total"
}

compile_arch x64 x86_64-w64-mingw32-gcc x86_64-w64-mingw32-g++
compile_arch x86 i686-w64-mingw32-gcc i686-w64-mingw32-g++
echo "NVKMS compile objects retained in $OUT_DIR"
