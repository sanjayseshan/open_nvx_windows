#!/usr/bin/env bash
# Build the x64 Gallium Nine + softpipe static libraries that src_wddm's
# nvx_umd64.dll links against (NINE64_SRC / NINE64_BUILD in src_wddm/Makefile).
# The Mesa submodule is exported to NINE64_SRC and patched there; the
# submodule itself is never modified.
#
# Output lives in the repository's gitignored build/cache/ (not /tmp) so it
# survives reboots and `make -C src_wddm clean`. The script is a no-op when
# the stamp matches the Mesa submodule commit and this script's contents;
# src_wddm/Makefile calls it before linking nvx_umd64.dll.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${NINE64_SRC:-$ROOT/build/cache/mesa64-nine-src}"
B="${NINE64_BUILD:-$ROOT/build/cache/mesa64-nine-build}"
STAMP="$B/.nvx-nine64-ready"
MESON="${MESON:-$(command -v meson || true)}"
[ -n "$MESON" ] || { echo "meson not found in PATH (set MESON=...)" >&2; exit 1; }

KEY="mesa=$(git -C "$ROOT/submodules/x64/mesa" rev-parse HEAD) script=$(sha256sum "$0" | cut -d' ' -f1) meson=$("$MESON" --version)"
if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$KEY" ]; then
    exit 0
fi
echo "==> Building x64 Gallium Nine libraries for the WDDM UMD in $B"

rm -rf "$SRC" "$B"
mkdir -p "$SRC"
git -C "$ROOT/submodules/x64/mesa" archive HEAD | tar -x -C "$SRC"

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
EOF

"$MESON" setup "$B" "$SRC" --cross-file "$ROOT/build/mesa_win64.ini" --buildtype=release \
    -Dplatforms=windows -Dgallium-drivers=softpipe -Dvulkan-drivers= -Dllvm=disabled \
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgallium-nine=true \
    -Ddefault_library=static -Dmesa-clc=auto -Dmin-windows-version=7

ninja -C "$B" -j"${JOBS:-8}" \
    src/gallium/frontends/nine/libnine_st.a src/gallium/drivers/softpipe/libsoftpipe.a \
    src/gallium/auxiliary/libgallium.a src/gallium/auxiliary/libgalliumvl_stub.a \
    src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a \
    src/util/libmesa_util_sse41.a src/util/libxmlconfig.a src/util/blake3/libblake3.a \
    src/c11/impl/libmesa_util_c11.a subprojects/zlib-1.3.1/libz.a
echo "$KEY" > "$STAMP"
echo "Nine x64 libraries ready in $B"
