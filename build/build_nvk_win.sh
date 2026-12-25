#!/usr/bin/env bash
# Cross-build the NVK Vulkan driver (NAK shader compiler in Rust + NVK + the NVX
# nvkmd backend) for legacy Windows with mingw-w64 and the rust9x GNU std.
#
#   build/build_nvk_win.sh [x64|x86|x86-9x]      (default x64)
#     x64     x86_64-rust9x-windows-gnu  XP x64 / Vista+ x64 (and Win7 WDDM)
#     x86     i686-rust9x-windows-gnu    XP x86 / WoW64 / Vista+ x86 (SSE2)
#     x86-9x  i586-rust9x-windows-gnu    NT4 / Win9x (no SSE; mesa_win98.ini C side)
#
# Prerequisites (see docs/NVK_ZINK_PORT.md, tools/nvk_probe.sh):
#   - build/build_rust9x_gnu_std.sh has been run (rust9x GNU std in the sysroot)
#   - ~/.local/mesa-clc/bin/{mesa_clc,vtn_bindgen2} (native tools from the host probe)
#   - bindgen/cbindgen (cargo), LLVM 15 + libclang, SPIRV-Tools >= 2024.1
# The Mesa submodule is never modified: it is exported to build/cache/nvk-win-<arch>/
# and patched by build/nvk_win_patches.py (+ the repo's XP patch series).
# Output: build/cache/nvk-win-<arch>/build/src/nouveau/vulkan/libvulkan_nouveau.dll
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x64}"
EXTRA_MESON=""
# Optional: also build Gallium drivers (e.g. GALLIUM_DRIVERS=zink[,nouveau]) and their
# static libs; the output dir gets a suffix so it does not clobber the NVK-only build.
GALLIUM_DRIVERS="${GALLIUM_DRIVERS:-}"
TARGETS="src/nouveau/vulkan/libvulkan_nouveau.dll"
OUT_SUFFIX=""
if [ -n "$GALLIUM_DRIVERS" ]; then
    OUT_SUFFIX="-gallium"; TARGETS="$TARGETS src/gallium/drivers/zink/libzink.a"
fi
OUT="$ROOT/build/cache/nvk-win-$ARCH${OUT_SUFFIX}"
R9X="${R9X:-$(echo "$HOME"/.local/rust9x/rust9x-*-linux-gnu)}"
case "$ARCH" in
  x64)    RT=x86_64-rust9x-windows-gnu; BASE="$ROOT/build/mesa_xp64.ini";   TRIPLE=x86_64-w64-mingw32; WINVER=0x0502;;
  x86)    RT=i686-rust9x-windows-gnu;   BASE="$ROOT/build/mesa_xp32.ini";   TRIPLE=i686-w64-mingw32;   WINVER=0x0502;;
  x86-9x) RT=i586-rust9x-windows-gnu;   BASE="$ROOT/build/mesa_win98.ini"; TRIPLE=i686-w64-mingw32;   WINVER=0x0400
          # NT4 has no user-mode SSE (CR4.OSFXSR never set) and Win9x CPUs may lack it:
          # keep Mesa's C code on x87, like the repo's NT4/Win98 Mesa builds.
          EXTRA_MESON="-Dsse2=false"; export NVX_LEGACY_COMPAT=1;;
  *) echo "usage: $0 [x64|x86|x86-9x]" >&2; exit 2;;
esac
export RUSTUP_HOME="${RUSTUP_HOME:-$HOME/.local/rustup}" CARGO_HOME="${CARGO_HOME:-$HOME/.local/cargo}"
export PATH="$ROOT/build/nvk-tools:$HOME/.local/mesa-clc/bin:$CARGO_HOME/bin:$HOME/.local/spirv/bin:$PATH"
export PKG_CONFIG_PATH="$HOME/.local/spirv/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LIBCLANG_PATH=/usr/lib/llvm-15/lib
# bindgen must parse the C headers as the Windows target, with the layout GCC
# uses for bitfields (Mesa asserts struct layouts that MS bitfields break).
export BINDGEN_EXTRA_CLANG_ARGS="-resource-dir /usr/lib/llvm-15/lib/clang/15.0.6 --target=$TRIPLE -isystem /usr/$TRIPLE/include -D_WIN32_WINNT=$WINVER -mno-ms-bitfields"
for t in mesa_clc vtn_bindgen2 bindgen; do
    command -v "$t" >/dev/null || { echo "missing host tool: $t (see header comment)" >&2; exit 1; }
done
[ -e "$R9X/lib/rustlib/$RT/lib/libstd-"* ] 2>/dev/null || ls "$R9X/lib/rustlib/$RT/lib"/libstd-*.rlib >/dev/null 2>&1 \
    || { echo "rust9x std for $RT missing: run build/build_rust9x_gnu_std.sh" >&2; exit 1; }

KEY="arch=$ARCH gallium=$GALLIUM_DRIVERS extra=$EXTRA_MESON mesa=$(git -C "$ROOT/submodules/x64/mesa" rev-parse HEAD) patches=$(cat "$ROOT/build/nvk_win_patches.py" "$ROOT/build/nvx_zink_patch.py" "$ROOT/build/mesa25_patch_series.txt" $(cat "$ROOT/build/mesa25_patch_series.txt" | sed "s#^#$ROOT/#") "$ROOT"/patches/mesa9x/nvk/nvkmd_nvx*.[ch] "$ROOT/patches/mesa9x/nvk/nvx_legacy_compat.c" "$ROOT/patches/mesa9x/project/nvx_win32_xp_tick.c" "$ROOT/build/build_nvk_win.sh" | sha256sum | cut -d' ' -f1)"
if [ ! -f "$OUT/.stamp" ] || [ "$(cat "$OUT/.stamp")" != "$KEY" ]; then
    echo "==> exporting + patching Mesa for NVK/$ARCH in $OUT"
    rm -rf "$OUT"; mkdir -p "$OUT/src"
    git -C "$ROOT/submodules/x64/mesa" archive HEAD | tar -x -C "$OUT/src"
    git -C "$OUT/src" init -q
    while IFS= read -r rel; do
        [ -n "$rel" ] || continue
        git -C "$OUT/src" apply "$ROOT/$rel"
    done < "$ROOT/build/mesa25_patch_series.txt"
    python3 "$ROOT/build/nvk_win_patches.py" "$OUT/src" "$ROOT"
    python3 - "$BASE" "$OUT/cross.ini" "$RT" "$R9X" "$ROOT" "$ROOT/build/nvk-tools/rustc-r9x" <<'PY'
import os, sys
from pathlib import Path
base, dst, rt, r9x, root, wrap = sys.argv[1:]
inc = f"{root}/patches/mesa9x/project/xp_include"
proj = f"{root}/patches/mesa9x/project"; drv = f"{root}/src_driver"
out = []
for line in Path(base).read_text().splitlines():
    if (line.startswith('c_link_args = [') or line.startswith('cpp_link_args = [')) and 'x86_64' not in rt:
        # 32-bit mingw decorates stdcall exports (name@N); loaders look up plain names.
        line = line[:-1] + ", '-Wl,--kill-at']"
    if line.startswith('c_args = [') or line.startswith('cpp_args = ['):
        line = line[:-1] + f", '-I{inc}', '-mno-ms-bitfields', '-DNVX_STATIC_NVK', '-I{proj}', '-I{drv}', '-I{drv}/include']"
    out.append(line)
    if line.startswith('windres'):
        out.append(f"rust = ['{wrap}', '{r9x}/bin/rustc', '--target', '{rt}', '-Cpanic=abort', '-Zunicows=no']")
Path(dst).write_text("\n".join(out) + "\n")
PY
    # The build machine uses rust9x's own rustc too: proc-macros must be built by
    # the same compiler version that loads them.
    printf "[binaries]\nrust = ['%s/bin/rustc']\n" "$R9X" > "$OUT/native.ini"
    (cd "$OUT/src" && meson setup "$OUT/build" --cross-file "$OUT/cross.ini" --native-file "$OUT/native.ini" \
        --buildtype=release -Dplatforms=windows -Dvulkan-drivers=nouveau -Dgallium-drivers=$GALLIUM_DRIVERS -Dllvm=disabled \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Ddefault_library=static \
        -Dmesa-clc=system -Dprecomp-compiler=system -Dmin-windows-version=5 -Dvideo-codecs= -Dtools= $EXTRA_MESON)
    echo "$KEY" > "$OUT/.stamp"
fi
ninja -C "$OUT/build" -j"${JOBS:-$(nproc)}" $TARGETS
echo "built: $OUT/build/src/nouveau/vulkan/libvulkan_nouveau.dll"
