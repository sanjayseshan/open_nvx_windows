#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA9X="$ROOT/submodules/mesa9x"
OUT="$ROOT/dist_full/x86/d3d9.dll"
MESA99_OUT="$ROOT/dist_full/x86/mesa99.dll"
# NVX_NINE_NT4=1: link src_nt4/nvx_nt4_user_compat.o for NT 4.0 and write to
# $NVX_NINE_NT4_OUT instead of dist_full (no manifest update).
NVX_NINE_NT4="${NVX_NINE_NT4:-0}"
NVX_NINE_WINNT="${NVX_NINE_WINNT:-}"
NVX_NINE_OUTPUT_DIR="${NVX_NINE_OUTPUT_DIR:-}"
NVX_NINE_WIN98="${NVX_NINE_WIN98:-0}"
if [[ "$NVX_NINE_NT4" == 1 ]]; then
    NT4_OUT="${NVX_NINE_NT4_OUT:-$ROOT/dist_nt4_3d}"
    OUT="$NT4_OUT/d3d9.dll"
    MESA99_OUT="$NT4_OUT/mesa99.dll"
elif [[ -n "$NVX_NINE_OUTPUT_DIR" ]]; then
    OUT="$NVX_NINE_OUTPUT_DIR/d3d9.dll"
    MESA99_OUT="$NVX_NINE_OUTPUT_DIR/mesa99.dll"
fi
if [[ -n "$NVX_NINE_WINNT" && "$NVX_NINE_WINNT" != 0x0500 &&
      "$NVX_NINE_WINNT" != 0x0501 && "$NVX_NINE_WINNT" != 0x0502 ]]; then
    echo "NVX_NINE_WINNT must be 0x0500, 0x0501, or 0x0502" >&2
    exit 1
fi
if [[ "$NVX_NINE_WIN98" == 1 && ( "$NVX_NINE_NT4" == 1 || -n "$NVX_NINE_WINNT" ) ]]; then
    echo "The Win98 Nine target cannot be combined with NT4 or an explicit NT version" >&2
    exit 1
fi
if [[ "$NVX_NINE_WINNT" == 0x0500 && "$NVX_NINE_NT4" == 1 ]]; then
    echo "The Windows 2000 Nine target cannot use the NT4 compatibility build" >&2
    exit 1
fi
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-mesa9x-nine.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

command -v i686-w64-mingw32-objdump >/dev/null || {
    echo "Missing i686-w64-mingw32-objdump" >&2
    exit 1
}

MESA_VERSION="$(tr -d '\r\n' < "$MESA9X/mesa-25.1.x/VERSION")"
if [[ "$MESA_VERSION" != "25.1.6" ]]; then
    echo "Expected mesa9x bundled Mesa 25.1.6, found $MESA_VERSION" >&2
    exit 1
fi

echo "==> Building x86 Gallium Nine from mesa9x bundled Mesa 25.1.6"
SRC="$WORK/mesa9x"
mkdir -p "$SRC/winpthreads"
mkdir -p "$SRC/fixlink"
git -C "$MESA9X" archive HEAD | tar -x -C "$SRC"
git -C "$MESA9X/winpthreads" archive HEAD | tar -x -C "$SRC/winpthreads"
git -C "$MESA9X/fixlink" archive HEAD | tar -x -C "$SRC/fixlink"
cp "$MESA9X/config.mk" "$SRC/config.mk"
git -C "$SRC" apply "$ROOT/patches/mesa9x/project/mesa9x/0001-bundled-mesa-nouveau-nine-integration.patch"
NVX_MESA9X_TREE="$SRC" "$ROOT/build/apply_mesa9x_25_patches.sh"
if [[ "$NVX_NINE_WIN98" == 1 ]]; then
    git -C "$SRC" apply "$ROOT/patches/mesa9x/project/mesa9x/0013-win98-disable-cpu-time-apis.patch"
    # The Mesa top-level build recursively invokes this Makefile for pthreads.
    printf '\nDEFS += -DNVX_WIN98=1\n' >> "$SRC/winpthreads/Makefile"
fi
for source in mesa99.c mesa99.h nine_present.c nine_window.c nine_memory_helper.c; do
    install -m 0644 "$ROOT/patches/mesa9x/project/nine/$source" \
        "$SRC/win9x/nine/$source"
done
# Mesa's Meson build enables packed enums through this feature define.
# The same definition is required for every Nine object sharing Gallium ABI.
# Force a rebuild when introducing/changing these flags: make does not track them.
NINE_ABI_FLAGS='-DHAVE_FUNC_ATTRIBUTE_PACKED=1'
if [[ "$NVX_NINE_WIN98" == 1 ]]; then
    NINE_ABI_FLAGS+=' -DNVX_WIN98=1'
fi
if [[ -n "$NVX_NINE_WINNT" ]]; then
    NINE_ABI_FLAGS+=" -D_WIN32_WINNT=${NVX_NINE_WINNT} -DWINVER=${NVX_NINE_WINNT}"
fi
ABI_STAMP="$SRC/.nvx-nine-abi-flags"
if [[ ! -f "$ABI_STAMP" ]] || [[ "$(cat "$ABI_STAMP")" != "$NINE_ABI_FLAGS" ]]; then
    find "$SRC" -type f \( -name '*.c_gen.o' -o -name '*.cpp_gen.o' -o -name '*.c_gen.obj' -o -name '*.cpp_gen.obj' \) -delete
    rm -f "$SRC/mesa99.dll"
    printf '%s\n' "$NINE_ABI_FLAGS" > "$ABI_STAMP"
fi
make -C "$SRC/winpthreads" crtfix.o
mkdir -p "$WORK/bin"
ln -s "$(command -v python3)" "$WORK/bin/python"
NINE_MK_ARGS=(-f Makefile -f "$ROOT/patches/mesa9x/nvx-nine-build.mk")
if [[ "$NVX_NINE_WIN98" == 1 ]]; then
    WIN98_MK="$WORK/win98.mk"
    printf 'override DEFS += -DNVX_WIN98=1\n' > "$WIN98_MK"
    NINE_MK_ARGS+=(-f "$WIN98_MK")
fi
if [[ -n "$NVX_NINE_WINNT" ]]; then
    WINNT_MK="$WORK/winnt.mk"
    printf 'override DEFS := $(filter-out -DWINVER=%% -D_WIN32_WINNT=%%,$(DEFS))\n' \
        > "$WINNT_MK"
    printf 'override DEFS += -D_WIN32_WINNT=%s -DWINVER=%s\n' \
        "$NVX_NINE_WINNT" "$NVX_NINE_WINNT" >> "$WINNT_MK"
    NINE_MK_ARGS+=(-f "$WINNT_MK")
fi
if [[ "$NVX_NINE_NT4" == 1 ]]; then
    NT4_OBJ="$WORK/nvx_nt4_user_compat.o"
    i686-w64-mingw32-gcc -O2 -c "$ROOT/src_nt4/nvx_nt4_user_compat.c" -o "$NT4_OBJ"
    printf 'override MESA99_LIBS := %s $(MESA99_LIBS)\n' "$NT4_OBJ" > "$WORK/nt4.mk"
    NINE_MK_ARGS+=(-f "$WORK/nt4.mk")
fi
PATH="$WORK/bin:$PATH" make -j"${JOBS:-4}" -C "$SRC" "${NINE_MK_ARGS[@]}" MESA_VER=mesa-25.1.x mesa99.dll

NINE_DLL="$SRC/mesa99.dll"
[ -f "$NINE_DLL" ] || { echo "Nine build did not produce $NINE_DLL" >&2; exit 1; }

mkdir -p "$(dirname "$OUT")"
cp "$NINE_DLL" "$OUT"
cp "$NINE_DLL" "$MESA99_OUT"

if ! file "$OUT" | grep 'PE32 executable.*Intel 80386' >/dev/null; then
    echo "Nine output is not an x86 PE DLL: $OUT" >&2
    exit 1
fi
EXPORTS="$(i686-w64-mingw32-objdump -p "$OUT")"
if [[ "$EXPORTS" != *Direct3DCreate9* ]]; then
    echo "Nine output does not export Direct3DCreate9" >&2
    exit 1
fi
if [[ "$EXPORTS" != *Direct3DCreate9Ex* ]]; then
    echo "Nine output does not export Direct3DCreate9Ex" >&2
    exit 1
fi

echo "==> Staged Gallium Nine x86 D3D9: $OUT"
[[ "$NVX_NINE_NT4" == 1 || -n "$NVX_NINE_OUTPUT_DIR" ]] && {
    sha256sum "$OUT" "$MESA99_OUT"
    exit 0
}
mkdir -p "$ROOT/vm/build_manifests"
{
    printf 'Mesa bundled version: %s\n' "$(tr -d '\r\n' < "$MESA9X/mesa-25.1.x/VERSION")"
    printf 'mesa9x revision: %s\n' "$(git -C "$MESA9X" rev-parse HEAD)"
    sha256sum "$ROOT/patches/mesa9x/project/mesa9x/0001-bundled-mesa-nouveau-nine-integration.patch"
    sha256sum "$ROOT/patches/mesa9x/0002-mesa-25.1.6-wgl-lock-compat.patch"
    sha256sum "$ROOT/patches/mesa9x/0003-nouveau-nine-pointsize-3dmark-compat.patch"
    sha256sum "$ROOT/patches/mesa9x/0005-nine-draw-range-trace.patch"
    sha256sum "$ROOT/patches/mesa9x/0006-nine-draw-range-metadata.patch"
    sha256sum "$ROOT/patches/mesa9x/0007-xp-crt-failure-termination.patch"
    sha256sum "$ROOT/patches/mesa9x/nvx-nine-build.mk"
    sha256sum "$ROOT"/patches/mesa9x/project/nine/*.c
    sha256sum "$OUT"
} > "$ROOT/vm/build_manifests/nine-build-manifest.txt"
sha256sum "$OUT"
printf '%s\n' "$EXPORTS" | grep -F 'Direct3DCreate9'
