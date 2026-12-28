#!/usr/bin/env bash
# Build the WineD3D runtime (ddraw/d3d8/d3d9 -> wined3d -> OpenGL ICD) from
# the single Wine fork in submodules/wine (sanjayseshan/wine, nvx/1.7.55).
#
# usage: build/build_wine.sh --os xp|nt4|win98 --arch x86|x64
#                            [--flavor upstream|wine9x] [--out DIR]
#
# Two builds come out of the same tree:
#   upstream  Wine's own configure/make build of dlls/{wined3d,d3d9,d3d8,ddraw}
#             (the fork's "#ifdef WINE9X" code is not compiled). Default for
#             XP x64; output wined3d d3d9 d3d8 ddraw libwine.
#   wine9x    nvx/wine9x/Makefile (compiled with -DWINE9X), 32-bit only.
#             Default for XP x86, Win98 and NT4; output the OS's
#             d3d9/d3d8/ddraw switchers plus wined3d wined8 wined9 winedd.
#
# Default outputs: xp/x64 vm/wined3d_xp/x64, xp/x86 vm/wined3d_xp/x86,
# win98/x86 build/cache/wine-win98-x86-out (staged by build_win98_d3d.sh), nt4/x86 vm/wined3d_nt4/x86.
# Work trees live in build/cache/wine-<os>-<arch>; the submodule is only
# read (git archive of its HEAD; NVX_WINE_SRC selects another Wine checkout).
#
# Environment: JOBS (default 8), NVX_D3D9_CAPS_DIAGNOSTICS=1 (upstream only:
# compiles the 3DMark05 D3D9 caps/probe logging to C:\3dmark_caps.log).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE_SRC="${NVX_WINE_SRC:-$ROOT/submodules/wine}"
JOBS="${JOBS:-8}"
OS=
ARCH=
FLAVOR=
OUT=

usage() {
    sed -n '2,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --os) OS="${2:-}"; shift 2 ;;
        --arch) ARCH="${2:-}"; shift 2 ;;
        --flavor) FLAVOR="${2:-}"; shift 2 ;;
        --out) OUT="${2:-}"; shift 2 ;;
        -h|--help) usage ;;
        *) echo "Unknown argument: $1" >&2; usage ;;
    esac
done

case "$OS/$ARCH" in
    xp/x64) FLAVOR="${FLAVOR:-upstream}"; DEFAULT_OUT="$ROOT/vm/wined3d_xp/x64" ;;
    xp/x86) FLAVOR="${FLAVOR:-wine9x}"; DEFAULT_OUT="$ROOT/vm/wined3d_xp/x86" ;;
    win98/x86) FLAVOR="${FLAVOR:-wine9x}"; DEFAULT_OUT="$ROOT/build/cache/wine-win98-x86-out" ;;
    nt4/x86) FLAVOR="${FLAVOR:-wine9x}"; DEFAULT_OUT="$ROOT/vm/wined3d_nt4/x86" ;;
    *) echo "Unsupported --os/--arch combination: '$OS/$ARCH'" >&2; usage ;;
esac
case "$FLAVOR" in
    upstream) ;;
    wine9x) [[ "$ARCH" == x86 ]] || { echo "wine9x builds are x86 only" >&2; exit 1; } ;;
    *) echo "--flavor must be upstream or wine9x" >&2; exit 1 ;;
esac
[[ "$FLAVOR" == upstream && "$OS" != xp ]] && {
    echo "The upstream flavor is only used for XP" >&2; exit 1; }
OUT="${OUT:-$DEFAULT_OUT}"
WORK="$ROOT/build/cache/wine-$OS-$ARCH"
[[ "$FLAVOR" == upstream && "$ARCH" == x86 ]] && WORK="$ROOT/build/cache/wine-$OS-$ARCH-upstream"

if [[ "$(git -C "$WINE_SRC" rev-parse --show-toplevel 2>/dev/null)" != "$(cd "$WINE_SRC" 2>/dev/null && pwd -P)" ]] ||
   ! WINE_REV="$(git -C "$WINE_SRC" rev-parse --verify HEAD 2>/dev/null)" ||
   ! git -C "$WINE_SRC" cat-file -e HEAD:nvx/wine9x/stage.sh 2>/dev/null; then
    echo "Missing NVX Wine fork at $WINE_SRC; run: git submodule update --init submodules/wine" >&2
    exit 1
fi

for tool in git tar make; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

check_pe() {
    local want="$1"; shift
    local f
    for f in "$@"; do
        [[ -s "$f" ]] || { echo "Missing output: $f" >&2; exit 1; }
        file "$f" | grep -q "$want" || { echo "Unexpected PE type: $f" >&2; exit 1; }
    done
}

write_manifest() {
    {
        printf 'Wine fork: %s\n' "$(git -C "$WINE_SRC" config --get remote.origin.url 2>/dev/null || echo "$WINE_SRC")"
        printf 'Wine revision: %s\n' "$WINE_REV"
        printf 'Target: os=%s arch=%s flavor=%s\n' "$OS" "$ARCH" "$FLAVOR"
        (cd "$OUT" && sha256sum "$@")
    } > "$OUT/wine-build-manifest.txt"
}

build_upstream() {
    local target=i686-w64-mingw32 options=() flags dll
    for tool in "$target-gcc" x86_64-w64-mingw32-gcc gcc flex bison; do
        command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
    done
    flags="-O3 -fomit-frame-pointer -fcommon -DUSE_WIN32_OPENGL -D_WIN32_WINNT=0x0502 -DWINVER=0x0502"
    if [[ "$ARCH" == x64 ]]; then
        target=x86_64-w64-mingw32
        options=(--enable-win64)
        flags="$flags -march=x86-64"
    else
        flags="$flags -march=pentium4 -msse2 -mfpmath=sse"
    fi
    [[ "${NVX_D3D9_CAPS_DIAGNOSTICS:-0}" == 1 ]] && flags="$flags -DNVX_D3D9_CAPS_DIAGNOSTICS"

    # Recreate the source copy every time so a failed build cannot leave
    # edits behind; configure/object trees are reused incrementally.
    rm -rf "$WORK/source"
    mkdir -p "$WORK/source" "$WORK/host-tools" "$WORK/build"
    git -C "$WINE_SRC" archive HEAD | tar -xf - -C "$WORK/source"
    (
        cd "$WORK/host-tools"
        ../source/configure --enable-win64 --without-x --without-freetype
        make -j"$JOBS" tools/winebuild tools/widl tools/wrc tools/winegcc tools/makedep tools
    )
    (
        cd "$WORK/build"
        # Wine 1.7 predates GCC's -fno-common default.
        ../source/configure --host="$target" "${options[@]}" \
            --with-wine-tools="$WORK/host-tools" --without-x --without-freetype \
            CFLAGS="$flags"
        make -j"$JOBS" dlls/wined3d dlls/d3d9 dlls/d3d8 dlls/ddraw
    )
    mkdir -p "$OUT"
    for dll in wined3d d3d9 d3d8 ddraw; do
        cp "$WORK/build/dlls/$dll/$dll.dll" "$OUT/$dll.dll"
    done
    cp "$WORK/build/libs/wine/libwine.dll" "$OUT/libwine.dll"
    if [[ "$ARCH" == x64 ]]; then
        check_pe 'PE32+ executable.*x86-64' "$OUT"/{wined3d,d3d9,d3d8,ddraw,libwine}.dll
    else
        check_pe 'PE32 executable.*Intel 80386' "$OUT"/{wined3d,d3d9,d3d8,ddraw,libwine}.dll
    fi
    write_manifest wined3d.dll d3d9.dll d3d8.dll ddraw.dll libwine.dll
}

build_wine9x() {
    local suffix pair source target dll
    case "$OS" in
        xp) suffix=xp ;;
        win98) suffix=98 ;;
        nt4) suffix= ;;
    esac
    for tool in nasm i686-w64-mingw32-gcc i686-w64-mingw32-objdump; do
        command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
    done
    rm -rf "$WORK/tree" "$WORK/source"
    mkdir -p "$WORK/tree"
    git -C "$WINE_SRC" archive HEAD nvx/wine9x dlls/wined3d dlls/d3d8 dlls/d3d9 dlls/ddraw |
        tar -xf - -C "$WORK/tree"
    "$WORK/tree/nvx/wine9x/stage.sh" "$WORK/source"
    rm -rf "$WORK/tree"
    make -B -j"$JOBS" -C "$WORK/source/pthread9x"
    # GIT=false: do not derive WINE9X_BUILD from whatever repository the
    # build directory sits in.
    make -B -j"$JOBS" -C "$WORK/source" GIT=false all

    mkdir -p "$OUT"
    local pairs=(wined3d.dll:wined3d.dll wined8.dll:wined8.dll wined9.dll:wined9.dll winedd.dll:winedd.dll)
    # NT4 loads winedd.dll app-locally as ddraw.dll (its opengl32 does not
    # import ddraw), so it needs no switcher DLLs.
    [[ -n "$suffix" ]] && pairs=("d3d9_$suffix.dll:d3d9.dll" "d3d8_$suffix.dll:d3d8.dll" "ddraw_$suffix.dll:ddraw.dll" "${pairs[@]}")
    local outs=()
    for pair in "${pairs[@]}"; do
        source="${pair%%:*}"
        target="${pair#*:}"
        [[ -s "$WORK/source/$source" ]] || { echo "wine9x did not produce $source" >&2; exit 1; }
        cp "$WORK/source/$source" "$OUT/$target"
        outs+=("$target")
    done
    (cd "$OUT" && check_pe 'PE32 executable.*Intel 80386' "${outs[@]}")
    if [[ -n "$suffix" ]]; then
        i686-w64-mingw32-objdump -p "$OUT/d3d9.dll" | grep -F Direct3DCreate9 >/dev/null || {
            echo "wine9x $OS D3D9 switcher is missing Direct3DCreate9" >&2
            exit 1
        }
    fi
    if [[ "$OS" == nt4 ]]; then
        for dll in "${outs[@]}"; do
            if i686-w64-mingw32-objdump -d "$OUT/$dll" | grep '%xmm' >/dev/null; then
                echo "Error: $OUT/$dll contains SSE code (NT4 does not enable SSE)" >&2
                exit 1
            fi
        done
    fi
    write_manifest "${outs[@]}"
}

echo "==> Wine $FLAVOR build for $OS $ARCH from $WINE_SRC ($WINE_REV)"
"build_$FLAVOR"
echo "==> Staged Wine $OS $ARCH runtime at $OUT"
(cd "$OUT" && sha256sum *.dll)
