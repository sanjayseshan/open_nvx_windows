#!/usr/bin/env bash
# Build one self-contained Universal Windows NSIS (.exe) installer bundling
# Win9x (dist_win98/), NT4 (dist_nt4/), XDDM x86/x64 (dist32/, dist_full/),
# and WDDM x86/x64 (dist_wddm/).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

VERSION="$(sed -n 's/^#define NVX_VERSION_STRING "\(.*\)"/\1/p' "$ROOT/build/nvx_version.h")"
VI_VERSION="$(sed -n 's/^#define NVX_VERSION_TUPLE \(.*\)/\1/p' "$ROOT/build/nvx_version.h" | tr ',' '.')"
OUT="${NVX_INSTALLER_OUT:-$ROOT/release_packages}"
DATE="${NVX_PACKAGE_DATE:-$(date +%m/%d/%Y)}"

for tool in makensis python3 x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-universal-installer.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

need() {
    [[ -s "$1" ]] || { echo "Missing staged build file: $1" >&2; exit 1; }
}
copy() {
    need "$1"
    mkdir -p "$(dirname "$2")"
    cp "$1" "$2"
}
optional() {
    if [[ -s "$1" ]]; then mkdir -p "$(dirname "$2")"; cp "$1" "$2"; fi
}
set_inf_version() {
    python3 - "$1" "$DATE" "$VERSION" <<'PY'
from pathlib import Path
import re, sys
p = Path(sys.argv[1])
s, n = re.subn(r'(?mi)^DriverVer\s*=.*$', f'DriverVer   = {sys.argv[2]}, {sys.argv[3]}', p.read_text())
if n != 1:
    raise SystemExit(f"expected one DriverVer in {p}, found {n}")
p.write_text(s)
PY
}

PNP_X86="$WORK/nvx_pnp_x86.exe"
PNP_X64="$WORK/nvx_pnp_x64.exe"

echo "==> Compiling native PnP helpers (x86 and x64)"
i686-w64-mingw32-gcc -Wall -Wextra -Werror -O2 -s \
    "$HERE/nvx_pnp.c" -o "$PNP_X86" -ladvapi32
x86_64-w64-mingw32-gcc -Wall -Wextra -Werror -O2 -s \
    "$HERE/nvx_pnp.c" -o "$PNP_X64" -ladvapi32

STAGE="$WORK/stage"
mkdir -p "$STAGE/win9x" "$STAGE/nt4" "$STAGE/xddm_x86" "$STAGE/xddm_x64/x86" "$STAGE/wddm"

echo "==> Staging Win9x payload (dist_win98/)"
for f in nvx.inf nvx.drv nvx.vxd nvxrm.dll GSPGA10X.BIN UCGA10X.BIN; do
    copy "$ROOT/dist_win98/$f" "$STAGE/win9x/$f"
done
optional "$ROOT/dist_win98/nvxogl32.dll" "$STAGE/win9x/nvxogl32.dll"
optional "$ROOT/dist_win98/README.txt" "$STAGE/win9x/README.txt"
# Zink's NVK driver and the WineD3D Direct3D 6-9 stack (build/build_win98_d3d.sh).
for f in nvx_nvk.dll d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined9.dll wined8.dll winedd.dll d3d-build-manifest.txt; do
    optional "$ROOT/dist_win98/$f" "$STAGE/win9x/d3d/$f"
done
set_inf_version "$STAGE/win9x/nvx.inf"

echo "==> Staging NT4 payload (dist_nt4/)"
for f in nvx_nt4.inf nvxmp.sys nvxdisp.dll; do
    copy "$ROOT/dist_nt4/$f" "$STAGE/nt4/$f"
done
copy "$ROOT/dist32/gsp_ga10x.bin" "$STAGE/nt4/gsp_ga10x.bin"
copy "$ROOT/dist32/gsp_tu10x.bin" "$STAGE/nt4/gsp_tu10x.bin"
set_inf_version "$STAGE/nt4/nvx_nt4.inf"

echo "==> Staging XDDM x86 payload (dist32/)"
for f in nvx.inf nvxmp.sys nvxdisp.dll nvxogl32.dll nvx_nvk.dll gsp_ga10x.bin gsp_tu10x.bin \
         d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
    copy "$ROOT/dist32/$f" "$STAGE/xddm_x86/$f"
done
for f in test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe ucrtbase.dll; do
    optional "$ROOT/dist32/$f" "$STAGE/xddm_x86/$f"
done
set_inf_version "$STAGE/xddm_x86/nvx.inf"

echo "==> Staging XDDM x64 + WoW64 payload (dist_full/)"
for f in nvx.inf nvxmp.sys nvxdisp.dll nvxmesa.dll nvxogl32.dll nvxogl64.dll nvx_nvk.dll \
         gsp_ga10x.bin gsp_tu10x.bin d3d9.dll d3d8.dll ddraw.dll wined3d.dll libwine.dll; do
    copy "$ROOT/dist_full/$f" "$STAGE/xddm_x64/$f"
done
for f in nvx_nvk.dll d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
    copy "$ROOT/dist_full/x86/$f" "$STAGE/xddm_x64/x86/$f"
done
for f in ucrtbase.dll test_gpu_accel.exe wglgears.exe test_3dmark_launch_diag.exe; do
    optional "$ROOT/dist_full/$f" "$STAGE/xddm_x64/$f"
done
for f in ucrtbase.dll test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe; do
    optional "$ROOT/dist_full/x86/$f" "$STAGE/xddm_x64/x86/$f"
done
set_inf_version "$STAGE/xddm_x64/nvx.inf"

echo "==> Staging WDDM x86/x64 payload (dist_wddm/)"
for f in nvx_wddm.inf nvx_wddm64.sys nvx_umd32.dll nvx_umd64.dll; do
    copy "$ROOT/dist_wddm/$f" "$STAGE/wddm/$f"
done
# package.sh stages the x86 kernel driver separately.
copy "$ROOT/dist_wddm32/nvx_wddm32.sys" "$STAGE/wddm/nvx_wddm32.sys"
# WineD3D-on-Zink 3D runtime that nvx_wddm.inf copies next to the UMDs.
for f in nvxogl64.dll nvxogl32.dll nvx_nvk.dll nvx_nvk32.dll nvx_d3d9w.dll nvx_d3d9w32.dll wined3d.dll wined3d32.dll libwine.dll; do
    optional "$ROOT/dist_wddm/$f" "$STAGE/wddm/$f"
done
optional "$ROOT/src_wddm/nvx_test.cer" "$STAGE/wddm/nvx_test.cer"
set_inf_version "$STAGE/wddm/nvx_wddm.inf"

if [[ "${NVX_STRIP_DEBUG:-0}" == "1" ]]; then
    echo "==> Stripping debug sections from staged PE binaries"
    while IFS= read -r -d '' f; do
        case "$(file -b "$f")" in
            PE32+*) x86_64-w64-mingw32-strip --strip-debug "$f" 2>/dev/null || true ;;
            PE32*)  i686-w64-mingw32-strip --strip-debug "$f" 2>/dev/null || true ;;
        esac
    done < <(find "$STAGE" -type f \( -iname '*.dll' -o -iname '*.sys' -o -iname '*.exe' \) -print0)
fi

OUT_EXE="$OUT/NVX-Setup-Universal-v$VERSION.exe"
echo "==> Building $OUT_EXE (solid LZMA)"
makensis -V2 \
    -DVERSION="$VERSION" \
    -DVI_VERSION="$VI_VERSION" \
    -DSTAGE_DIR="$STAGE" \
    -DPNP_HELPER_X86="$PNP_X86" \
    -DPNP_HELPER_X64="$PNP_X64" \
    -DOUT_FILE="$OUT_EXE" \
    "$HERE/nvx_installer.nsi"

ls -lh "$OUT_EXE"
echo "Universal installer build complete."
