#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build_dir=$(mktemp -d /tmp/nvx-openrm-port-test.XXXXXX)
trap 'rm -rf "$build_dir"' EXIT
cp -r openrm_xp "$build_dir/"
cp tests/host_videoport.h "$build_dir/miniport.h"
cp tests/openrm_port_test.c nvx_openrm_port.c nvx_openrm_memory.c nvx_mdl.h "$build_dir/"
${HOSTCC:-cc} -std=gnu11 -DNVX_OPENRM_HOSTED=1 -Wall -Wextra -Werror \
    -I"$build_dir/openrm_xp" \
    -I"$build_dir" \
    -I../submodules/open-gpu-kernel-modules/src/nvidia/inc/kernel \
    -I../submodules/open-gpu-kernel-modules/src/nvidia/arch/nvalloc/unix/include \
    -I../submodules/open-gpu-kernel-modules/src/nvidia/inc \
    -I../submodules/open-gpu-kernel-modules/src/nvidia/inc/libraries \
    -I../submodules/open-gpu-kernel-modules/src/nvidia/src/libraries \
    -I../submodules/open-gpu-kernel-modules/src/common/sdk/nvidia/inc \
    -I../submodules/open-gpu-kernel-modules/src/common/inc \
    -DPORT_MEM_TRACK_PRINT_LEVEL=0 \
    -o "$build_dir/test" "$build_dir/openrm_port_test.c" \
    "$build_dir/nvx_openrm_port.c" \
    "$build_dir/nvx_openrm_memory.c" \
    ../submodules/open-gpu-kernel-modules/src/nvidia/src/libraries/nvport/memory/memory_tracking.c \
    ../submodules/open-gpu-kernel-modules/src/nvidia/src/libraries/nvport/string/string_generic.c
"$build_dir/test"
echo "OpenRM VideoPort tests passed: allocation, ownership, pools, bounds and spinlock lifecycle."
