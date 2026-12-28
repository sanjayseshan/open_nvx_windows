#!/usr/bin/env bash
# Build and assemble release packages for all supported OS/arch targets:
#   xp-x64, xp-x86, 9x, nt4, nt31, vista-x64, vista-x86 (and optional universal installer).
# Pass target names or --targets=... to prune which packages are built.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VERSION="$(sed -n 's/^#define NVX_VERSION_STRING "\(.*\)"/\1/p' "$ROOT/build/nvx_version.h")"
OUT="${NVX_RELEASE_DIR:-$ROOT/release_packages}"
DATE="${NVX_PACKAGE_DATE:-$(date +%m/%d/%Y)}"
SKIP_BUILD=0
WANT_INSTALLER=0

usage() {
    cat <<'EOF'
Usage: ./package.sh [options] [target ...]

Targets (default: all, or NVX_PACKAGE_TARGETS=all|xp):
  all                 Build all OS/arch release ZIPs
  xp | 2k             Build both xp-x64 and xp-x86
  xp-x64 | 2k-x64     Build Windows 2000/XP/2003 x64 (XDDM + WoW64) ZIP
  xp-x86 | 2k-x86     Build Windows 2000/XP/2003 x86 (XDDM) ZIP
  9x | win98          Build Windows 98 SE (experimental) ZIP
  nt4                 Build Windows NT 4.0 x86 (experimental) ZIP
  nt31                Build Windows NT 3.1 VBE and experimental NVX ZIP
  vista | wddm        Build both vista-x64 and vista-x86
  vista-x64 | wddm-x64 Build Windows Vista+ x64 (WDDM experimental) ZIP
  vista-x86 | wddm-x86 Build Windows Vista+ x86 (WDDM experimental) ZIP
  installer           Also build NVX-Setup-Universal-v<VERSION>.exe

Options:
  -t, --targets LIST  Comma-separated list of targets
  --with-installer    Also build the universal NSIS .exe installer
  --skip-build        Package from already-built dist_*/ directories
  -h, --help          Show this help
EOF
}

RAW_TARGETS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --skip-build) SKIP_BUILD=1; shift ;;
        --with-installer) WANT_INSTALLER=1; shift ;;
        -t|--targets)
            [[ $# -ge 2 ]] || { echo "Missing argument for $1" >&2; exit 1; }
            IFS=',' read -r -a _parts <<< "$2"
            RAW_TARGETS+=("${_parts[@]}")
            shift 2
            ;;
        --targets=*)
            IFS=',' read -r -a _parts <<< "${1#*=}"
            RAW_TARGETS+=("${_parts[@]}")
            shift
            ;;
        -*)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
        *)
            RAW_TARGETS+=("$1")
            shift
            ;;
    esac
done

if [[ ${#RAW_TARGETS[@]} -eq 0 ]]; then
    ENV_TARGETS="${NVX_PACKAGE_TARGETS:-all}"
    case "$ENV_TARGETS" in
        all|xp) RAW_TARGETS=("$ENV_TARGETS") ;;
        *)
            IFS=',' read -r -a RAW_TARGETS <<< "$ENV_TARGETS"
            ;;
    esac
fi

WANT_XP_X64=0
WANT_XP_X86=0
WANT_9X=0
WANT_NT4=0
WANT_NT31=0
WANT_VISTA_X64=0
WANT_VISTA_X86=0

for t in "${RAW_TARGETS[@]}"; do
    case "$t" in
        all)
            WANT_XP_X64=1; WANT_XP_X86=1; WANT_9X=1; WANT_NT4=1; WANT_NT31=${NVX_INCLUDE_NT31:-0}  # NT 3.1 skipped unless NVX_INCLUDE_NT31=1
            WANT_VISTA_X64=1; WANT_VISTA_X86=1
            ;;
        xp|2k|2k/xp|xddm)
            WANT_XP_X64=1; WANT_XP_X86=1
            ;;
        xp-x64|2k-x64|xddm-x64)
            WANT_XP_X64=1
            ;;
        xp-x86|2k-x86|xddm-x86)
            WANT_XP_X86=1
            ;;
        9x|win98|win98se)
            WANT_9X=1
            ;;
        nt4)
            WANT_NT4=1
            ;;
        nt31)
            WANT_NT31=1
            ;;
        vista|wddm)
            WANT_VISTA_X64=1; WANT_VISTA_X86=1
            ;;
        vista-x64|wddm-x64)
            WANT_VISTA_X64=1
            ;;
        vista-x86|wddm-x86)
            WANT_VISTA_X86=1
            ;;
        installer)
            WANT_INSTALLER=1
            ;;
        *)
            echo "Unknown target: $t" >&2
            usage >&2
            exit 1
            ;;
    esac
done

# If installer alone was requested, ensure all its underlying payloads are built.
if [[ $WANT_INSTALLER -eq 1 && $WANT_XP_X64 -eq 0 && $WANT_XP_X86 -eq 0 && \
      $WANT_9X -eq 0 && $WANT_NT4 -eq 0 && $WANT_NT31 -eq 0 && $WANT_VISTA_X64 -eq 0 && $WANT_VISTA_X86 -eq 0 ]]; then
    WANT_XP_X64=1; WANT_XP_X86=1; WANT_9X=1; WANT_NT4=1
    WANT_VISTA_X64=1; WANT_VISTA_X86=1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-package.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Remove stale VNC setup from legacy staging folders; release contents are
# assembled from explicit allowlists below.
rm -rf "$ROOT/dist_full/vnc" "$ROOT/dist32/vnc" "$ROOT/dist_win98/vnc"

for tool in make zip unzip python3; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

if [[ $SKIP_BUILD -eq 0 ]] && \
   [[ $WANT_XP_X64 -eq 1 || $WANT_XP_X86 -eq 1 || $WANT_9X -eq 1 || $WANT_NT4 -eq 1 ]]; then
    # Verify/extract the GSP-RM payloads that match the OpenRM submodule.
    "$ROOT/tools/extract_nvidia_firmware.sh"
fi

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
    # Keep every script/readme banner in step with build/nvx_version.h.
    find "$dir" -maxdepth 2 -type f \( -iname '*.bat' -o -iname '*.txt' -o -iname '*.md' \) -print0 |
        xargs -0 -r sed -i -E "s/(535\.113\.01\.5[0-9]{2}|620\.85\.02\.6[0-9]{2})/$VERSION/g"
    (cd "$dir" && zip -X -qr "$zipfile" .)
    unzip -tqq "$zipfile"
    if unzip -Z1 "$zipfile" | grep -Ei '(^|/)(vnc|tightvnc)(/|[^/]*)|setup_vnc' >/dev/null; then
        echo "VNC content found in $zipfile" >&2
        exit 1
    fi
    echo "Created $zipfile"
}

if [[ $SKIP_BUILD -eq 0 ]]; then
    # 1. XDDM / NT4 shared miniport & display DDI
    DRV_TARGETS=()
    DISP_TARGETS=()
    [[ $WANT_XP_X64 -eq 1 ]] && DRV_TARGETS+=(full) && DISP_TARGETS+=(nvxdisp.dll)
    [[ $WANT_XP_X86 -eq 1 || $WANT_NT4 -eq 1 ]] && DRV_TARGETS+=(full32) && DISP_TARGETS+=(nvxdisp32.dll nvxdisp_nt4.dll)

    if [[ ${#DRV_TARGETS[@]} -gt 0 ]]; then
        echo "==> Building miniport (${DRV_TARGETS[*]}) and display DDI (${DISP_TARGETS[*]})"
        make -C "$ROOT/src_driver" clean
        make -C "$ROOT/src_driver" -j"${JOBS:-4}" "${DRV_TARGETS[@]}"
        python3 "$ROOT/tools/generate_xp_inf_ids.py"
        make -C "$ROOT/src_disp" clean
        make -C "$ROOT/src_disp" -j"${JOBS:-4}" NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1 "${DISP_TARGETS[@]}"
    fi

    # 2. XP Mesa ICDs & WineD3D / Nine
    if [[ $WANT_XP_X64 -eq 1 ]]; then
        echo '==> Building XP Mesa ICDs (x64 and x86)'
        "$ROOT/build/build_mesa.sh" --arch x64 --os xp
        "$ROOT/build/build_mesa.sh" --arch x86 --os xp
        echo '==> Building NVK (Zink back end) x64 and x86'
        "$ROOT/build/build_nvk_win.sh" x64
        "$ROOT/build/build_nvk_win.sh" x86
        echo '==> Building XP WineD3D runtimes'
        "$ROOT/build/build_wine.sh" --os xp --arch x64
        "$ROOT/build/build_wine.sh" --os xp --arch x86
    elif [[ $WANT_XP_X86 -eq 1 ]]; then
        echo '==> Building XP Mesa ICD (x86)'
        "$ROOT/build/build_mesa.sh" --arch x86 --os xp
        echo '==> Building NVK (Zink back end) x86'
        "$ROOT/build/build_nvk_win.sh" x86
        echo '==> Building XP x86 WineD3D (wine9x) runtime'
        "$ROOT/build/build_wine.sh" --os xp --arch x86
    elif [[ $WANT_9X -eq 1 ]]; then
        echo '==> Building 32-bit Mesa ICD for Win98 SE'
        "$ROOT/build/build_mesa.sh" --arch x86 --os xp
    fi

    # 3. NT4 shim & staging
    if [[ $WANT_NT4 -eq 1 ]]; then
        echo '==> Building Windows NT 4.0 miniport, OpenGL ICD, NVK and WineD3D'
        make -C "$ROOT/src_nt4" clean
        make -C "$ROOT/src_driver" openrm-nt4-driver \
            OPENRM_NT4_OUT="$ROOT/src_nt4/build/openrm"
        "$ROOT/build/build_mesa.sh" --arch x86 --os nt4
        # NT4 has no user-mode SSE: the i586 (x87) NVK build, like Win98.
        "$ROOT/build/build_nvk_win.sh" x86-9x
        mkdir -p "$ROOT/dist_nt4_3d"
        install -m 0644 "$ROOT/build/cache/nvx_nvk9x.dll" "$ROOT/dist_nt4_3d/nvx_nvk.dll"
        "$ROOT/build/build_wine.sh" --os nt4 --arch x86
        for dll in wined3d wined8 wined9 winedd; do
            install -m 0644 "$ROOT/vm/wined3d_nt4/x86/$dll.dll" "$ROOT/dist_nt4_3d/$dll.dll"
        done
        make -C "$ROOT/src_nt4" dist
    fi

    if [[ $WANT_NT31 -eq 1 ]]; then
        echo '==> Building Windows NT 3.1 VBE and experimental NVX miniport packages'
        make -C "$ROOT/src_nt31" clean all dist-nvx
    fi

    # 4. Win98 SE OpenRM driver and 3D stack (Mesa ICD, Nine, legacy DDraw/D3D)
    if [[ $WANT_9X -eq 1 ]]; then
        echo '==> Building Win98 SE OpenRM driver and 3D stack'
        # The Win98 package needs the Win98 DIOC-transport Mesa ICD (Win9x-safe
        # imports), not the XP x86 ICD in dist_full. It is built into dist_win98
        # and staged through a temp copy because src_win98/build.sh reinstalls it.
        "$ROOT/build/build_mesa.sh" --arch x86 --os win98
        WIN98_ICD="$(mktemp "${TMPDIR:-/tmp}/nvxogl32-win98.XXXXXX")"
        cp "$ROOT/dist_win98/nvxogl32.dll" "$WIN98_ICD"
        (
            set -a
            # shellcheck disable=SC1091
            source "$ROOT/src_win98/owenv.sh"
            export NVX_WIN98_MESA_ICD="$WIN98_ICD"
            set +a
            "$ROOT/src_win98/build.sh"
        )
        "$ROOT/build/build_nvk_win.sh" x86-9x
        install -m 0644 "$ROOT/build/cache/nvx_nvk9x.dll" "$ROOT/dist_win98/nvx_nvk.dll"
        "$ROOT/build/build_win98_d3d.sh"
    fi

    # 5. Vista+ WDDM (x64 and x86)
    if [[ $WANT_VISTA_X64 -eq 1 || $WANT_VISTA_X86 -eq 1 ]]; then
        echo '==> Building Windows Vista+ WDDM drivers (x64 and x86)'
        make -C "$ROOT/src_wddm" clean
        # Builds never overlap: hosted64/hosted32 re-enter the OpenRM manifest
        # compiler, which corrupts its objects when run concurrently.
        make -C "$ROOT/src_wddm" -j"${JOBS:-4}" build/nvx_umd64.dll build/nvx_umd32.dll
        make -C "$ROOT/src_wddm" hosted64
        make -C "$ROOT/src_wddm" dist32-hosted
        mkdir -p "$ROOT/dist_wddm"
        cp -f "$ROOT/src_wddm/nvx_wddm.inf" "$ROOT/dist_wddm/"
        cp -f "$ROOT/build/cache/openrm-wddm-hosted/nvx-wddm-hosted64.sys" "$ROOT/dist_wddm/nvx_wddm64.sys"
        cp -f "$ROOT/src_wddm/build/nvx_umd64.dll" "$ROOT/src_wddm/build/nvx_umd32.dll" "$ROOT/dist_wddm/"
        if [[ -f "$ROOT/src_wddm/nvx_test.cer" ]]; then cp -f "$ROOT/src_wddm/nvx_test.cer" "$ROOT/dist_wddm/"; fi
        # The UMD renders with WineD3D on the NVX OpenGL ICD (Zink+NVK): stage
        # the ICDs, NVK and the private Wine d3d9 (nvx_d3d9w.dll) from the XP builds.
        make -C "$ROOT/src_wddm" stage3d64 stage3d32
    fi
fi

# Refresh staging directories from this build so allowlisted packages stay in sync.
if [[ $WANT_XP_X64 -eq 1 ]]; then
    cp "$ROOT/src_driver/nvxmp.sys" "$ROOT/dist_full/nvxmp.sys"
    cp "$ROOT/src_disp/nvxdisp.dll" "$ROOT/dist_full/nvxdisp.dll"
    stage="$ROOT/vm/wined3d_xp/x64"
    for dll in d3d9 d3d8 ddraw wined3d libwine; do
        cp "$stage/$dll.dll" "$ROOT/dist_full/$dll.dll"
    done
    cp "$ROOT/build/cache/nvx_nvk64.dll" "$ROOT/dist_full/nvx_nvk.dll"
fi
if [[ $WANT_XP_X64 -eq 1 || $WANT_XP_X86 -eq 1 ]]; then
    stage="$ROOT/vm/wined3d_xp/x86"
    mkdir -p "$ROOT/dist_full/x86"
    for dll in d3d9 d3d8 ddraw wined3d wined8 wined9 winedd; do
        cp "$stage/$dll.dll" "$ROOT/dist_full/x86/$dll.dll"
        cp "$stage/$dll.dll" "$ROOT/dist32/$dll.dll"
    done
    cp "$ROOT/build/cache/nvx_nvk32.dll" "$ROOT/dist_full/x86/nvx_nvk.dll"
    cp "$ROOT/build/cache/nvx_nvk32.dll" "$ROOT/dist32/nvx_nvk.dll"
fi
if [[ $WANT_XP_X86 -eq 1 ]]; then
    cp "$ROOT/src_driver/nvxmp32.sys" "$ROOT/dist32/nvxmp.sys"
    cp "$ROOT/src_disp/nvxdisp32.dll" "$ROOT/dist32/nvxdisp.dll"
    cp "$ROOT/dist_full/nvxogl32.dll" "$ROOT/dist32/nvxogl32.dll"
    cp "$ROOT/dist_full/gsp_ga10x.bin" "$ROOT/dist32/gsp_ga10x.bin"
    cp "$ROOT/dist_full/gsp_tu10x.bin" "$ROOT/dist32/gsp_tu10x.bin"
fi

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

if [[ $WANT_XP_X64 -eq 1 ]]; then
    X64="$WORK/xp-x64"
    mkdir -p "$X64/x86"
    for f in install.bat nvx.inf nvxmp.sys nvxdisp.dll nvxmesa.dll nvxogl32.dll nvxogl64.dll nvx_nvk.dll gsp_ga10x.bin gsp_tu10x.bin d3d9.dll d3d8.dll ddraw.dll wined3d.dll libwine.dll; do
        copy "$ROOT/dist_full/$f" "$X64/$f"
    done
    for f in d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll nvx_nvk.dll; do
        copy "$ROOT/dist_full/x86/$f" "$X64/x86/$f"
    done
    for f in ucrtbase.dll test_gpu_accel.exe test_gpu_accel32.exe wglgears.exe wglgears32.exe test_3dmark_launch_diag.exe; do
        optional "$ROOT/dist_full/$f" "$X64/$f"
    done
    for f in ucrtbase.dll test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe; do
        optional "$ROOT/dist_full/$f" "$X64/x86/$f"
    done
    set_inf_version "$X64/nvx.inf"
    cat > "$X64/README.txt" <<EOF
NVX Windows XP x64 package v$VERSION (OpenRM 620; Turing/Ampere/Ada code paths)

Visible OpenRM display and 3DMark05 rendering have been confirmed on an RTX
3070. Other Turing, Ampere, and Ada devices remain unvalidated.

Extract all files, run INSTALL.BAT as Administrator, then use Device Manager
and Have Disk with C:\\nvx_driver\\nvx.inf if prompted. Reboot after install.
The x86 subfolder contains the WoW64 Direct3D runtime. This package contains
no VNC server or VNC setup files. OpenGL runs on Zink+NVK (nvc0 fallback);
Direct3D 6-9 runs on WineD3D (D9Switcher global=wine).
EOF
    make_zip 'NVX-WindowsXP-x64' "$X64"
fi

if [[ $WANT_XP_X86 -eq 1 ]]; then
    X86="$WORK/xp-x86"
    mkdir -p "$X86"
    for f in install.bat nvx.inf nvxmp.sys nvxdisp.dll nvxogl32.dll nvx_nvk.dll gsp_ga10x.bin gsp_tu10x.bin d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
        copy "$ROOT/dist32/$f" "$X86/$f"
    done
    for f in test_gpu_accel32.exe wglgears32.exe test_3dmark_launch_diag.exe ucrtbase.dll; do
        optional "$ROOT/dist32/$f" "$X86/$f"
    done
    set_inf_version "$X86/nvx.inf"
    cat > "$X86/README.txt" <<EOF
NVX native Windows XP x86 package v$VERSION (OpenRM 620; Turing/Ampere/Ada code paths)

Runtime coverage across GPU families remains unvalidated. The confirmed XP
hardware results include visible 3DMark05 on RTX 3070 with both XP targets.

For 32-bit Windows XP only (not WoW64): extract all files and run INSTALL.BAT
as Administrator. If needed, use Device Manager > Have Disk and select
C:\\nvx_driver_x86\\nvx.inf, then reboot. OpenGL runs on Zink+NVK (nvc0 fallback);
Direct3D 6-9 runs on WineD3D (D9Switcher global=wine).
This package contains no VNC setup.
EOF
    make_zip 'NVX-WindowsXP-x86' "$X86"
fi

if [[ $WANT_9X -eq 1 ]]; then
    W98="$WORK/win98se"
    mkdir -p "$W98"
    for f in nvx.inf nvx.drv nvx.vxd nvxrm.dll GSPGA10X.BIN UCGA10X.BIN install.bat README.txt; do
        copy "$ROOT/dist_win98/$f" "$W98/$f"
    done
    for f in nvxogl32.dll nvx_nvk.dll d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
        copy "$ROOT/dist_win98/$f" "$W98/$f"
    done
    set_inf_version "$W98/nvx.inf"
    cat > "$W98/README.txt" <<EOF
NVX Windows 98 SE experimental package v$VERSION

Experimental single-monitor driver with Turing/Ampere/Ada device matches. Extract
to a DOS-accessible folder, boot to Command Prompt Only, run INSTALL.BAT,
then start Windows and select NVX.INF in Device Manager. OpenGL runs on
Zink+NVK (nvc0 fallback); DirectDraw/Direct3D 6-9 run on WineD3D (wine9x
switchers, D9Switcher global=wine). No VNC files.
EOF
    make_zip 'NVX-Windows98SE-experimental' "$W98"
fi

if [[ $WANT_NT4 -eq 1 ]]; then
    NT4="$WORK/nt4-x86"
    mkdir -p "$NT4"
    # nvxmp.sys reads the GSP firmware from System32 (NT 4.0 image limit).
    for f in nvx_nt4.inf install.bat nvx_nt4_driver.reg nvxmp.sys nvxdisp.dll GSP_GA10X.BIN GSP_TU10X.BIN UC_GA10X.BIN UC_TU10X.BIN; do
        copy "$ROOT/dist_nt4/$f" "$NT4/$f"
    done
    mkdir -p "$NT4/3d"
    for f in nvxogl32.dll nvx_nvk.dll wined3d.dll wined8.dll wined9.dll winedd.dll nvx_nt4_3d.reg; do
        copy "$ROOT/dist_nt4/3d/$f" "$NT4/3d/$f"
    done
    set_inf_version "$NT4/nvx_nt4.inf"
    sed 's/$/\r/' > "$NT4/README.txt" <<EOF
NVX Windows NT 4.0 x86 experimental package v$VERSION

Requires Windows NT 4.0 (Service Pack 6a recommended) on a Turing or Ampere
GPU. Experimental: tested on one RTX 3070 only.

Install: log on as an administrator, run install.bat from this directory and
restart. It copies nvxmp.sys and nvxdisp.dll, registers the miniport with a
1024x768x32 default mode, and installs the OpenGL ICD (nvxogl32.dll, Zink on
NVK with nvc0 fallback) and the WineD3D Direct3D 6-9 runtime from 3d\
(wined9.dll as d3d9.dll, wined8.dll as d3d8.dll, winedd.dll as ddraw.dll).

nvx_nt4.inf is for Display Properties - Settings - Display Type - Change -
Have Disk. That path has not been tested; install.bat is the tested method.

Other display miniports remain installed. If another adapter claims the
display, disable its driver in Control Panel - Devices.

NT 4.0 does not enable SSE for applications; install.bat sets
GALLIUM_OVERRIDE_CPU_CAPS=nosse system-wide for the Mesa runtime.
EOF
    make_zip 'NVX-WindowsNT4-x86-experimental' "$NT4"
fi

if [[ $WANT_VISTA_X64 -eq 1 ]]; then
    V64="$WORK/vista-x64"
    mkdir -p "$V64"
    for f in nvx_wddm.inf nvx_wddm64.sys nvx_umd64.dll nvx_umd32.dll; do
        copy "$ROOT/dist_wddm/$f" "$V64/$f"
    done
    for f in nvxogl64.dll nvxogl32.dll nvx_nvk.dll nvx_nvk32.dll nvx_d3d9w.dll nvx_d3d9w32.dll wined3d.dll wined3d32.dll libwine.dll; do
        copy "$ROOT/dist_wddm/$f" "$V64/$f"
    done
    optional "$ROOT/src_wddm/nvx_test.cer" "$V64/nvx_test.cer"
    set_inf_version "$V64/nvx_wddm.inf"
    cat > "$V64/README.txt" <<EOF
NVX Windows Vista+ x64 (WDDM experimental) package v$VERSION

Experimental WDDM 1.0 driver (64-bit KMD/UMD + WoW64 UMD). Direct3D 9 (and
DWM/Aero) runs on WineD3D over the NVX OpenGL ICD (Zink on NVK, nvc0 fallback),
which the INF registers as the adapter's OpenGL driver. Requires Test Signing
enabled on Vista and newer (bcdedit /set testsigning on) and optional
nvx_test.cer imported into Trusted Root / Trusted Publishers. No VNC files.
EOF
    make_zip 'NVX-WindowsVista-x64-experimental' "$V64"
fi

if [[ $WANT_VISTA_X86 -eq 1 ]]; then
    V86="$WORK/vista-x86"
    mkdir -p "$V86"
    for f in nvx_wddm.inf nvx_wddm32.sys nvx_umd32.dll; do
        copy "$ROOT/dist_wddm32/$f" "$V86/$f"
    done
    for f in nvxogl32.dll nvx_nvk32.dll nvx_d3d9w32.dll wined3d32.dll; do
        copy "$ROOT/dist_wddm32/$f" "$V86/$f"
    done
    optional "$ROOT/dist_wddm32/nvx_test.cer" "$V86/nvx_test.cer"
    set_inf_version "$V86/nvx_wddm.inf"
    cat > "$V86/README.txt" <<EOF
NVX Windows Vista+ x86 (WDDM experimental) package v$VERSION

Experimental 32-bit WDDM 1.0 driver. Requires Test Signing enabled on Vista
and newer (bcdedit /set testsigning on) and optional nvx_test.cer imported
into Trusted Root / Trusted Publishers. No VNC files.
EOF
    make_zip 'NVX-WindowsVista-x86-experimental' "$V86"
fi

if [[ $WANT_NT31 -eq 1 ]]; then
    make_zip 'NVX-WindowsNT31-x86-VBE-and-NVX-experimental' "$ROOT/dist_nt31"
fi

if [[ $WANT_INSTALLER -eq 1 ]]; then
    echo '==> Building universal Windows .exe installer'
    NVX_INSTALLER_OUT="$OUT" "$ROOT/install/build_installer.sh"
fi

echo 'Requested release packages passed archive integrity and VNC-content checks.'
