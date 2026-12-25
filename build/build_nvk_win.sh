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
#   - native mesa_clc + vtn_bindgen2 built from the same Mesa version as the fork
#     (vtn_bindgen2 output is version-specific): $NVX_MESA_CLC_BIN, default
#     ~/.local/mesa-clc-26.3/bin (Mesa 26.3: a host build with -Dmesa-clc=enabled
#     -Dllvm=enabled, targets src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2)
#   - bindgen/cbindgen (cargo), LLVM 15 + libclang, SPIRV-Tools >= 2024.1
# Builds straight from the forked Mesa in submodules/mesa (branch nvx/26.3, all NVX
# changes are commits there); the submodule is never written to: meson builds out
# of tree in build/cache/nvk-win-<arch>/build.
# Output: build/cache/nvk-win-<arch>/build/src/nouveau/vulkan/libvulkan_nouveau.dll
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-x64}"
MESA_SRC="${NVX_MESA_SRC:-$ROOT/submodules/mesa}"
EXTRA_MESON=""
# Mesa's generators run from the source tree: no __pycache__ in the submodule.
export PYTHONDONTWRITEBYTECODE=1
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
          # nvx-legacy-compat: link the Win9x/NT4 kernel32/user32 import fallbacks.
          EXTRA_MESON="-Dsse2=false -Dnvx-legacy-compat=true";;
  *) echo "usage: $0 [x64|x86|x86-9x]" >&2; exit 2;;
esac
export RUSTUP_HOME="${RUSTUP_HOME:-$HOME/.local/rustup}" CARGO_HOME="${CARGO_HOME:-$HOME/.local/cargo}"
NVX_MESA_CLC_BIN="${NVX_MESA_CLC_BIN:-$HOME/.local/mesa-clc-26.3/bin}"
export PATH="$ROOT/build/nvk-tools:$NVX_MESA_CLC_BIN:$CARGO_HOME/bin:$HOME/.local/spirv/bin:$PATH"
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

[ -f "$MESA_SRC/src/nouveau/vulkan/nvkmd/nvx/nvkmd_nvx.c" ] \
    || { echo "Forked Mesa not found at $MESA_SRC (git submodule update --init submodules/mesa)" >&2; exit 1; }

mkdir -p "$OUT"
python3 - "$BASE" "$OUT/cross.ini" "$RT" "$R9X" "$ROOT" "$ROOT/build/nvk-tools/rustc-r9x" "$MESA_SRC" <<'PY'
import os, sys
from pathlib import Path
base, dst, rt, r9x, root, wrap, mesa = sys.argv[1:]
inc = f"{mesa}/src/nvx/xp_include"
drv = f"{root}/src_driver"
out = []
for line in Path(base).read_text().splitlines():
    if (line.startswith('c_link_args = [') or line.startswith('cpp_link_args = [')) and 'x86_64' not in rt:
        # 32-bit mingw decorates stdcall exports (name@N); loaders look up plain names.
        line = line[:-1] + ", '-Wl,--kill-at']"
    if line.startswith('c_args = [') or line.startswith('cpp_args = ['):
        # src_driver(/include): the driver ABI headers used by src/nvx/nvx_winsys.h.
        line = line[:-1] + f", '-I{inc}', '-mno-ms-bitfields', '-DNVX_STATIC_NVK', '-I{drv}', '-I{drv}/include']"
    out.append(line)
    if line.startswith('windres'):
        out.append(f"rust = ['{wrap}', '{r9x}/bin/rustc', '--target', '{rt}', '-Cpanic=abort', '-Zunicows=no']")
Path(dst).write_text("\n".join(out) + "\n")
PY
# The build machine uses rust9x's own rustc too: proc-macros must be built by
# the same compiler version that loads them.
printf "[binaries]\nrust = ['%s/bin/rustc']\n" "$R9X" > "$OUT/native.ini"
MESON_ARGS=(--cross-file "$OUT/cross.ini" --native-file "$OUT/native.ini" --wrap-mode=nodownload
    --buildtype=release -Dplatforms=windows -Dvulkan-drivers=nouveau -Dgallium-drivers=$GALLIUM_DRIVERS -Dllvm=disabled
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Ddefault_library=static
    -Dmesa-clc=system -Dprecomp-compiler=system -Dmin-windows-version=5 -Dvideo-codecs= -Dtools= $EXTRA_MESON)
# Reconfigure only when meson, the source path, cross files and options are
# unchanged; otherwise start from a fresh build dir.
KEY="$(meson --version) $(realpath "$MESA_SRC") $(cat "$OUT/cross.ini" "$OUT/native.ini" | sha256sum | cut -d' ' -f1) ${MESON_ARGS[*]}"
if [ -f "$OUT/build/meson-private/coredata.dat" ] && [ -f "$OUT/.stamp" ] && [ "$(cat "$OUT/.stamp")" = "$KEY" ]; then
    :
else
    echo "==> configuring NVK/$ARCH from $MESA_SRC in $OUT/build"
    rm -rf "$OUT/build" "$OUT/src"
    meson setup "$OUT/build" "$MESA_SRC" "${MESON_ARGS[@]}"
    echo "$KEY" > "$OUT/.stamp"
fi
ninja -C "$OUT/build" -j"${JOBS:-$(nproc)}" $TARGETS
echo "built: $OUT/build/src/nouveau/vulkan/libvulkan_nouveau.dll"
case "$ARCH" in x64) NVK_NAME=nvx_nvk64.dll ;; x86) NVK_NAME=nvx_nvk32.dll ;; x86-9x) NVK_NAME=nvx_nvk9x.dll ;; esac
if [ -z "$GALLIUM_DRIVERS" ]; then
    install -m 0644 "$OUT/build/src/nouveau/vulkan/libvulkan_nouveau.dll" "$ROOT/build/cache/$NVK_NAME"
    echo "installed: $ROOT/build/cache/$NVK_NAME (ships as nvx_nvk.dll)"
fi
