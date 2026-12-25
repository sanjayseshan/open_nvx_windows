#!/usr/bin/env bash
# Build the x64 Gallium Nine + nouveau (nvc0) static libraries that src_wddm's
# nvx_umd64.dll links against (NINE64_SRC / NINE64_BUILD in src_wddm/Makefile).
# The Mesa submodule is exported to NINE64_SRC and the XP x64 Mesa patch
# series (build/mesa25_patch_series.txt, the same one build_mesa_xp64.sh
# applies) plus the nvx fake-libdrm winsys are applied there; the submodule
# itself is never modified. Rendering goes to the GPU through nouveau/nvc0
# over the NVX escape transport; softpipe is not linked.
#
# Output lives in the repository's gitignored build/cache/ (not /tmp) so it
# survives reboots and `make -C src_wddm clean`. The script is a no-op when
# the stamp matches the Mesa submodule commit and this script's contents;
# src_wddm/Makefile calls it before linking nvx_umd64.dll.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# NVX_NINE_ARCH=x86 builds the 32-bit (WoW64) libraries for nvx_umd32.dll
# (NINE32_SRC / NINE32_BUILD); the default x64 build is unchanged.
NVX_NINE_ARCH="${NVX_NINE_ARCH:-x64}"
if [ "$NVX_NINE_ARCH" = x86 ]; then
    SRC="${NINE32_SRC:-$ROOT/build/cache/mesa32-nine-src}"
    B="${NINE32_BUILD:-$ROOT/build/cache/mesa32-nine-build}"
    BASE_INI="$ROOT/build/mesa_xp32.ini"
else
    SRC="${NINE64_SRC:-$ROOT/build/cache/mesa64-nine-src}"
    B="${NINE64_BUILD:-$ROOT/build/cache/mesa64-nine-build}"
    BASE_INI="$ROOT/build/mesa_xp64.ini"
fi
# NVX_NINE_ZINK=1 also builds Zink (libzink.a), patched to load the NVK ICD DLL
# nvx_nvk.dll at run time (build/nvx_zink_patch.py). Use a separate NINE64_BUILD
# for it; the default nvc0-only build is unchanged.
NVX_NINE_ZINK="${NVX_NINE_ZINK:-0}"
GALLIUM_LIST="nouveau,softpipe"; ZINK_TARGETS=""
if [ "$NVX_NINE_ZINK" = 1 ]; then
    GALLIUM_LIST="nouveau,softpipe,zink"; ZINK_TARGETS="src/gallium/drivers/zink/libzink.a src/vulkan/util/libvulkan_util.a src/vulkan/runtime/libvulkan_lite_instance.a src/vulkan/runtime/libvulkan_lite_runtime.a"
fi
STAMP="$B/.nvx-nine64-ready"
MESON="${MESON:-$(command -v meson || true)}"
[ -n "$MESON" ] || { echo "meson not found in PATH (set MESON=...)" >&2; exit 1; }

KEY="$([ "$NVX_NINE_ARCH" = x86 ] && echo "arch=x86 ")$([ "$NVX_NINE_ZINK" = 1 ] && echo "zink=1 ")mesa=$(git -C "$ROOT/submodules/x64/mesa" rev-parse HEAD) script=$(sha256sum "$0" | cut -d' ' -f1) meson=$("$MESON" --version) patches=$(cd "$ROOT" && cat build/mesa25_patch_series.txt build/nvx_zink_patch.py patches/mesa9x/project/nvx_xf86drm.c $(cat build/mesa25_patch_series.txt) | sha256sum | cut -d' ' -f1)"
if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$KEY" ]; then
    exit 0
fi
echo "==> Building x64 Gallium Nine libraries for the WDDM UMD in $B"

rm -rf "$SRC" "$B"
mkdir -p "$SRC"
git -C "$ROOT/submodules/x64/mesa" archive HEAD | tar -x -C "$SRC"
# A throwaway repository makes `git apply` treat paths relative to $SRC
# (the export lives inside this repository's ignored build/cache/).
git -C "$SRC" init -q
while IFS= read -r rel; do
    [ -n "$rel" ] || continue
    git -C "$SRC" apply "$ROOT/$rel"
done < "$ROOT/build/mesa25_patch_series.txt"
cp "$ROOT/patches/mesa9x/project/nvx_xf86drm.c" "$SRC/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c"
CROSS="$B.cross.ini"
python3 - "$BASE_INI" "$CROSS" "$ROOT/patches/mesa9x/project/xp_include" "$NVX_NINE_ZINK" <<'EOF2'
import sys
from pathlib import Path
src, dst, inc, zink = sys.argv[1:]
out = []
for line in Path(src).read_text().splitlines():
    if line.startswith('c_args = [') or line.startswith('cpp_args = ['):
        line = line[:-1] + f", '-I{inc}'" + (""", '-DNVX_NVK_DLL="nvx_nvk.dll"'""" if zink == '1' else "") + "]"
    out.append(line)
Path(dst).write_text("\n".join(out) + "\n")
EOF2

[ "$NVX_NINE_ZINK" = 1 ] && python3 "$ROOT/build/nvx_zink_patch.py" "$SRC"
python3 - "$SRC" <<'EOF'
from pathlib import Path
import sys
root = Path(sys.argv[1])
def patch(rel, old, new):
    p = root / rel
    t = p.read_text()
    if old not in t:
        raise SystemExit(f"patch anchor not found in {rel}: {old[:60]!r}")
    p.write_text(t.replace(old, new, 1))

# Nine on Windows: no DRI requirement, no d3dadapter9 loader target.
patch('meson.build',
      "  if not with_gallium_swrast\n    error('The nine state tracker requires gallium softpipe/llvmpipe.')\n  elif not [",
      "  if not with_gallium_swrast\n    error('The nine state tracker requires gallium softpipe/llvmpipe.')\n  elif host_machine.system() != 'windows' and not [")
patch('src/gallium/meson.build',
      "  subdir('frontends/nine')\n  subdir('targets/d3dadapter9')",
      "  subdir('frontends/nine')\n  if host_machine.system() != 'windows'\n    subdir('targets/d3dadapter9')\n  endif")
# IID_IUnknown is hidden by WIN32_LEAN_AND_MEAN.
patch('src/gallium/frontends/nine/guid.h',
      '#include "d3d9types.h"\n',
      '#include "d3d9types.h"\n#ifdef _WIN32\n#ifndef COBJMACROS\n#define COBJMACROS\n#endif\n#include <unknwn.h>\n#endif\n')
# Linux-only headers in the memory helper.
for inc in ('#include <linux/memfd.h>\n', '#include <sys/mman.h>\n', '#include <ulimit.h>\n'):
    patch('src/gallium/frontends/nine/nine_memory_helper.c', inc, '#ifdef __linux__\n' + inc + '#endif\n')
# winsys handle is a HANDLE on Windows.
patch('src/gallium/frontends/nine/swapchain9.c',
      'dmaBufFd = whandle.handle;',
      'dmaBufFd = (int)(intptr_t)whandle.handle;')
# nouveau (nvx XP shims) only exports WINSYS_HANDLE_TYPE_SHARED (the BO handle);
# the no-op ID3DPresent ignores the value, it only needs resource_get_handle to succeed.
patch('src/gallium/frontends/nine/swapchain9.c',
      'whandle.type = WINSYS_HANDLE_TYPE_FD;',
      'whandle.type = WINSYS_HANDLE_TYPE_SHARED;')
EOF

# Same configuration as the XP x64 ICD (build_mesa_xp64.sh): XP-compatible
# Win32 shims run unchanged on Vista/7. softpipe stays in the driver list only
# because Mesa's Nine option requires a swrast driver at configure time.
"$MESON" setup "$B" "$SRC" --cross-file "$CROSS" --buildtype=release \
    -Dplatforms=windows -Dgallium-drivers=$GALLIUM_LIST -Dvulkan-drivers= -Dllvm=disabled \
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgallium-nine=true \
    -Ddefault_library=static -Dmesa-clc=auto -Dmin-windows-version=5

ninja -C "$B" -j"${JOBS:-8}" \
    src/gallium/frontends/nine/libnine_st.a src/gallium/drivers/nouveau/libnouveau.a \
    src/nouveau/codegen/libnouveau_codegen.a src/nouveau/headers/libnvidia_headers_c.a \
    src/gallium/winsys/nouveau/drm/libnouveauwinsys.a \
    src/gallium/auxiliary/libgallium.a src/gallium/auxiliary/libgalliumvl_stub.a \
    src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a \
    src/util/libmesa_util_sse41.a src/util/libxmlconfig.a src/util/blake3/libblake3.a \
    src/c11/impl/libmesa_util_c11.a subprojects/zlib-1.3.1/libz.a $ZINK_TARGETS
echo "$KEY" > "$STAMP"
echo "Nine x64 libraries ready in $B"
