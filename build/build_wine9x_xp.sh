#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE9X="$ROOT/submodules/wine9x"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-wine9x-xp.XXXXXX")"
SRC="$WORK/source"
NVX_WINE9X_TARGET="${NVX_WINE9X_TARGET:-xp}"
case "$NVX_WINE9X_TARGET" in
    xp)
        OUT="$ROOT/vm/wined3d_xp/x86"
        SWITCHER_SUFFIX=xp
        ;;
    win98)
        OUT="$ROOT/dist_win98/nine"
        SWITCHER_SUFFIX=98
        ;;
    *) echo "NVX_WINE9X_TARGET must be xp or win98" >&2; exit 1 ;;
esac
PATCH="$ROOT/patches/wine9x/0001-pthread9x-fastfail-compat.patch"
trap 'rm -rf "$WORK"' EXIT

for tool in git tar make patch nasm i686-w64-mingw32-gcc i686-w64-mingw32-objdump; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

mkdir -p "$SRC/pthread9x" "$SRC/nocrt"
git -C "$WINE9X" archive HEAD | tar -x -C "$SRC"
git -C "$WINE9X/pthread9x" archive HEAD | tar -x -C "$SRC/pthread9x"
git -C "$WINE9X/nocrt" archive HEAD | tar -x -C "$SRC/nocrt"
cp "$WINE9X/config.mk" "$SRC/config.mk"

if patch -d "$SRC" --dry-run --batch -p1 < "$PATCH" >/dev/null 2>&1; then
    patch -d "$SRC" --batch -p1 < "$PATCH"
elif ! patch -d "$SRC" --dry-run --batch -R -p1 < "$PATCH" >/dev/null 2>&1; then
    echo "Wine9x pthread compatibility patch does not match the pinned source" >&2
    exit 1
fi

if [[ "$NVX_WINE9X_TARGET" == win98 ]]; then
    WIN98_PATCH="$ROOT/patches/wine9x/0002-win98-use-ansi-module-lookup.patch"
    if ! patch -d "$SRC" --dry-run --batch -p1 < "$WIN98_PATCH" >/dev/null 2>&1; then
        echo "Wine9x Win98 ANSI module-lookup patch does not match the pinned source" >&2
        exit 1
    fi
    patch -d "$SRC" --batch -p1 < "$WIN98_PATCH"
fi

make -B -j"${JOBS:-4}" -C "$SRC/pthread9x"
make -B -j"${JOBS:-4}" -C "$SRC" all

mkdir -p "$OUT"
for pair in \
    "d3d9_${SWITCHER_SUFFIX}.dll:d3d9.dll" \
    "d3d8_${SWITCHER_SUFFIX}.dll:d3d8.dll" \
    "ddraw_${SWITCHER_SUFFIX}.dll:ddraw.dll" \
    wined3d.dll:wined3d.dll \
    wined8.dll:wined8.dll \
    wined9.dll:wined9.dll \
    winedd.dll:winedd.dll; do
    source="${pair%%:*}"
    target="${pair#*:}"
    [[ -s "$SRC/$source" ]] || { echo "Wine9x did not produce $source" >&2; exit 1; }
    cp "$SRC/$source" "$OUT/$target"
done

for dll in "$OUT"/{d3d9,d3d8,ddraw,wined3d,wined8,wined9,winedd}.dll; do
    file "$dll" | grep -q 'PE32 executable.*Intel 80386' || {
        echo "Not an x86 PE DLL: $dll" >&2
        exit 1
    }
done
i686-w64-mingw32-objdump -p "$OUT/d3d9.dll" | grep -F Direct3DCreate9 >/dev/null || {
    echo "Wine9x XP D3D9 switcher is missing Direct3DCreate9" >&2
    exit 1
}

{
    printf 'Wine9x revision: %s\n' "$(git -C "$WINE9X" rev-parse HEAD)"
    printf 'Wine9x pthread9x revision: %s\n' "$(git -C "$WINE9X/pthread9x" rev-parse HEAD)"
    sha256sum "$PATCH" "$OUT"/{d3d9,d3d8,ddraw,wined3d,wined8,wined9,winedd}.dll
} > "$OUT/wine9x-build-manifest.txt"

echo "==> Staged Wine9x $NVX_WINE9X_TARGET x86 runtime at $OUT"
