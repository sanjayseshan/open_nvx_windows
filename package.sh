#!/usr/bin/env bash
# Build and assemble release ZIPs for XP x64, native XP x86, and Win98 SE.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VERSION="$(sed -n 's/^#define NVX_VERSION_STRING "\(.*\)"/\1/p' "$ROOT/build/nvx_version.h")"
TARGETS="${NVX_PACKAGE_TARGETS:-all}"
case "$TARGETS" in all|xp) ;; *) echo "NVX_PACKAGE_TARGETS must be all or xp" >&2; exit 1 ;; esac
OUT="${NVX_RELEASE_DIR:-$ROOT/release_packages}"
DATE="${NVX_PACKAGE_DATE:-$(date +%m/%d/%Y)}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-package.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Remove stale VNC setup from legacy staging folders; release contents are
# assembled from explicit allowlists below.
rm -rf "$ROOT/dist_full/vnc" "$ROOT/dist32/vnc" "$ROOT/dist_win98/vnc"

for tool in make zip unzip python3; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

# Verify/extract the matching Turing payload from the pinned 535.113.01
# package before staging any release ZIPs.
"$ROOT/tools/extract_nvidia535_firmware.sh"

need() {
    [[ -s "$1" ]] || { echo "Missing build output: $1" >&2; exit 1; }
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
s, n = p.read_text(), 0
s, n = re.subn(r'(?mi)^DriverVer\s*=.*$', f'DriverVer   = {sys.argv[2]}, {sys.argv[3]}', s)
if n != 1:
    raise SystemExit(f"expected one DriverVer in {p}, found {n}")
p.write_text(s)
PY
}
make_zip() {
    local name="$1" dir="$2" zipfile
    zipfile="$OUT/$name-v$VERSION.zip"
    rm -f "$zipfile"
    (cd "$dir" && zip -X -qr "$zipfile" .)
    unzip -tqq "$zipfile"
    if unzip -Z1 "$zipfile" | grep -Eiq '(^|/)(vnc|tightvnc)(/|[^/]*)|setup_vnc'; then
        echo "VNC content found in $zipfile" >&2
        exit 1
    fi
    echo "Created $zipfile"
}

echo '==> Building XP miniports and display DDIs'
make -C "$ROOT/src_driver" clean
make -C "$ROOT/src_driver" -j"${JOBS:-4}" full full32
python3 "$ROOT/tools/generate_xp_inf_ids.py"
make -C "$ROOT/src_disp" clean
make -C "$ROOT/src_disp" -j"${JOBS:-4}" NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 all

echo '==> Building XP Mesa ICDs (x64 and x86)'
NVX_MESA_ARCH=x64 "$ROOT/build/build_mesa_xp64.sh"
NVX_MESA_ARCH=x86 "$ROOT/build/build_mesa_xp64.sh"

echo '==> Building XP WineD3D runtimes and Gallium Nine'
NVX_WINE_ARCHES=x64 "$ROOT/build/build_wined3d_xp.sh"
"$ROOT/build/build_wine9x_xp.sh"
"$ROOT/build/build_d3d9_nine.sh"

if [[ "$TARGETS" == all ]]; then
echo '==> Building Win98 SE driver and Nine runtime'
(
    set -a
    # shellcheck disable=SC1091
    source "$ROOT/src_win98/owenv.sh"
    set +a
    "$ROOT/src_win98/build.sh"
)
"$ROOT/build/build_win98_nine.sh"
fi

# Refresh the legacy staging directories from this build so the allowlisted
# packages below cannot accidentally include stale files or the VNC bundle.
cp "$ROOT/src_driver/nvxmp.sys" "$ROOT/dist_full/nvxmp.sys"
cp "$ROOT/src_driver/nvxmp32.sys" "$ROOT/dist32/nvxmp.sys"
cp "$ROOT/src_disp/nvxdisp.dll" "$ROOT/dist_full/nvxdisp.dll"
cp "$ROOT/src_disp/nvxdisp32.dll" "$ROOT/dist32/nvxdisp.dll"
cp "$ROOT/dist_full/nvxogl32.dll" "$ROOT/dist32/nvxogl32.dll"
for arch in x64 x86; do
    stage="$ROOT/vm/wined3d_xp/$arch"
    target="$ROOT/dist_full"
    [[ "$arch" == x64 ]] || target="$ROOT/dist_full/x86"
    mkdir -p "$target"
    dlls=(d3d9 d3d8 ddraw wined3d)
    if [[ "$arch" == x64 ]]; then
        dlls+=(libwine)
    else
        dlls+=(wined8 wined9 winedd)
    fi
    for dll in "${dlls[@]}"; do
        cp "$stage/$dll.dll" "$target/$dll.dll"
        if [[ "$arch" == x86 ]]; then
            cp "$stage/$dll.dll" "$ROOT/dist32/$dll.dll"
        fi
    done
done
# The Wine9x x86 XP switcher selects Mesa Nine per application; keep the
# underlying Nine frontend beside it and retain standalone WineD3D for x64.
cp "$ROOT/dist_full/x86/mesa99.dll" "$ROOT/dist32/mesa99.dll"
cp "$ROOT/dist_full/gsp_ga10x.bin" "$ROOT/dist32/gsp_ga10x.bin"
cp "$ROOT/dist_full/gsp_tu10x.bin" "$ROOT/dist32/gsp_tu10x.bin"

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

X64="$WORK/xp-x64"
mkdir -p "$X64"
for f in install.bat nvx.inf nvxmp.sys nvxdisp.dll nvxmesa.dll nvxogl32.dll nvxogl64.dll gsp_ga10x.bin gsp_tu10x.bin d3d9.dll d3d8.dll ddraw.dll wined3d.dll libwine.dll; do
    copy "$ROOT/dist_full/$f" "$X64/$f"
done
mkdir -p "$X64/x86"
for f in d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
    copy "$ROOT/dist_full/x86/$f" "$X64/x86/$f"
done
copy "$ROOT/dist_full/x86/mesa99.dll" "$X64/x86/mesa99.dll"
for f in ucrtbase.dll test_gpu_accel.exe test_gpu_accel32.exe wglgears.exe wglgears32.exe test_3dmark_launch_diag.exe run_gallium_nine_test.bat; do
    optional "$ROOT/dist_full/$f" "$X64/$f"
done
for f in ucrtbase.dll test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe; do
    optional "$ROOT/dist_full/$f" "$X64/x86/$f"
done
set_inf_version "$X64/nvx.inf"
cat > "$X64/README.txt" <<EOF
NVX Windows XP x64 package v$VERSION (OpenRM 535; Turing/Ampere/Ada code paths)

Visible OpenRM display and 3DMark05 rendering have been confirmed on an RTX
3070. Other Turing, Ampere, and Ada devices remain unvalidated.

Extract all files, run INSTALL.BAT as Administrator, then use Device Manager
and Have Disk with C:\\nvx_driver\\nvx.inf if prompted. Reboot after install.
The x86 subfolder contains the WoW64 Direct3D runtime. This package contains
no VNC server or VNC setup files. 32-bit D3D9 defaults globally to Gallium Nine.
EOF
make_zip 'NVX-WindowsXP-x64' "$X64"

X86="$WORK/xp-x86"
mkdir -p "$X86"
for f in install.bat nvx.inf nvxmp.sys nvxdisp.dll nvxogl32.dll gsp_ga10x.bin gsp_tu10x.bin d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll mesa99.dll; do
    copy "$ROOT/dist32/$f" "$X86/$f"
done
for f in test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe ucrtbase.dll; do
    optional "$ROOT/dist32/$f" "$X86/$f"
done
set_inf_version "$X86/nvx.inf"
cat > "$X86/README.txt" <<EOF
NVX native Windows XP x86 package v$VERSION (OpenRM 535; Turing/Ampere/Ada code paths)

Runtime coverage across GPU families remains unvalidated. The confirmed XP
hardware results include visible 3DMark05 on RTX 3070 with both XP targets.

For 32-bit Windows XP only (not WoW64): extract all files and run INSTALL.BAT
as Administrator. If needed, use Device Manager > Have Disk and select
C:\\nvx_driver_x86\\nvx.inf, then reboot. D3D9 defaults globally to Gallium Nine.
This package contains no VNC setup.
EOF
make_zip 'NVX-WindowsXP-x86' "$X86"

if [[ "$TARGETS" == all ]]; then
W98="$WORK/win98se"
mkdir -p "$W98"
for f in nvx.inf nvx.drv nvx.vxd GSPGA10X.BIN GSPTU10X.BIN install.bat README.txt; do
    copy "$ROOT/dist_win98/$f" "$W98/$f"
done
for f in d3d9.dll mesa99.dll wined3d.dll wined9.dll README.txt build-manifest.txt; do
    optional "$ROOT/dist_win98/nine/$f" "$W98/nine/$f"
done
set_inf_version "$W98/nvx.inf"
cat > "$W98/README.txt" <<EOF
NVX Windows 98 SE experimental package v$VERSION

Experimental single-monitor driver with Turing/Ampere/Ada device matches. Runtime
testing has been performed on an RTX 3070; other listed devices are unvalidated. Extract
to a DOS-accessible folder, boot to Command Prompt Only, run INSTALL.BAT,
then start Windows and select NVX.INF in Device Manager. The 3D path is WIP,
slow, and not validated with a complete 3DMark run. NINE\ contains optional
experimental D3D9 files. No VNC files.
EOF
make_zip 'NVX-Windows98SE-experimental' "$W98"

fi
echo 'Requested release ZIPs passed archive integrity and VNC-content checks.'
