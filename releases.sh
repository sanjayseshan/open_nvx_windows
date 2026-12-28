#!/usr/bin/env bash
# Assemble GitHub release artifacts in release_packages/github/:
#   1. Debug-free universal Windows installer: NVX-Setup-Universal-v<VERSION>.exe
#   2. Debug ZIPs for each OS/arch: NVX-*-debug-v<VERSION>.zip
#   3. 3D test suites ZIP for each OS/arch: NVX-3D-Test-Suites-v<VERSION>.zip
#   4. SHA256SUMS.txt
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VERSION="$(sed -n 's/^#define NVX_VERSION_STRING "\(.*\)"/\1/p' "$ROOT/build/nvx_version.h")"
OUT="${NVX_GITHUB_RELEASE_DIR:-$ROOT/release_packages/github}"
SKIP_BUILD=0
DO_INSTALLER=1
DO_DEBUG_ZIPS=1
DO_TESTS_ZIP=1

usage() {
    cat <<'EOF'
Usage: ./releases.sh [options]

Options:
  --only-installer    Build only the debug-free universal .exe installer
  --only-debug-zips   Build only the per-OS/arch debug ZIPs
  --only-tests        Build only the 3D test suites ZIP
  --skip-build        Reuse existing dist_*/ and vm/test_outputs/ binaries
  -o, --out DIR       Output directory (default: release_packages/github)
  -h, --help          Show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --skip-build) SKIP_BUILD=1; shift ;;
        --only-installer) DO_INSTALLER=1; DO_DEBUG_ZIPS=0; DO_TESTS_ZIP=0; shift ;;
        --only-debug-zips) DO_INSTALLER=0; DO_DEBUG_ZIPS=1; DO_TESTS_ZIP=0; shift ;;
        --only-tests) DO_INSTALLER=0; DO_DEBUG_ZIPS=0; DO_TESTS_ZIP=1; shift ;;
        -o|--out)
            [[ $# -ge 2 ]] || { echo "Missing argument for $1" >&2; exit 1; }
            OUT="$2"; shift 2 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
    esac
done

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-releases.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

optional() {
    if [[ -s "$1" ]]; then mkdir -p "$(dirname "$2")"; cp "$1" "$2"; fi
}


# Windows 2000 (5.0) and XP x86 (5.1) refuse images whose subsystem version is
# above their own with "not a valid Win32 application". MinGW defaults to 5.2, so
# stamp 32-bit test programs to 5.0 (runs on both) and fail the build if any is
# still too new. The programs only import APIs present on Windows 2000.
stamp_xp_subsystem() {
    python3 - "$@" <<'PY'
import struct, sys
bad = []
for path in sys.argv[1:]:
    with open(path, 'r+b') as f:
        d = bytearray(f.read())
        if d[:2] != b'MZ':
            continue
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        if d[pe:pe+4] != b'PE\0\0' or struct.unpack_from('<H', d, pe+24)[0] != 0x10b:
            continue  # not a 32-bit PE
        off = pe + 24 + 48  # MajorSubsystemVersion
        major, minor = struct.unpack_from('<HH', d, off)
        if (major, minor) > (5, 0):
            struct.pack_into('<HH', d, off, 5, 0)
            f.seek(0); f.write(d)
            print("stamped %s: %d.%d -> 5.0" % (path, major, minor))
        major, minor = struct.unpack_from('<HH', d, off)
        if (major, minor) > (5, 0):
            bad.append(path)
if bad:
    sys.exit("subsystem version above 5.0 in: " + ", ".join(bad))
PY
}

build_3d_tests_zip() {
    local stage="$WORK/3d-tests"
    local zipfile="$OUT/NVX-3D-Test-Suites-v$VERSION.zip"
    mkdir -p "$stage/xp-x64" "$stage/xp-x86" "$stage/win98" "$stage/nt4-x86" "$stage/vista-x64" "$stage/vista-x86"

    if [[ $SKIP_BUILD -eq 0 ]]; then
        if [[ -x "$ROOT/build/build_win98_graphics_tests.sh" ]]; then
            "$ROOT/build/build_win98_graphics_tests.sh" || true
        fi
        if [[ -x "$ROOT/build/build_nt4_graphics_tests.sh" ]]; then
            "$ROOT/build/build_nt4_graphics_tests.sh" || true
        fi
    fi

    # x64 targets (XP x64, Vista+ x64)
    for d in xp-x64 vista-x64; do
        optional "$ROOT/vm/test_outputs/test_gpu_accel.exe" "$stage/$d/test_gpu_accel.exe"
        optional "$ROOT/vm/test_outputs/3d_tests/wglgears.exe" "$stage/$d/wglgears.exe"
        optional "$ROOT/vm/test_outputs/3d_tests/glxgears.x64.exe" "$stage/$d/glxgears.x64.exe"
        optional "$ROOT/vm/test_outputs/test_d3d9_create_device.exe" "$stage/$d/test_d3d9_create_device.exe"
        optional "$ROOT/vm/test_outputs/test_3dmark_launch_diag.exe" "$stage/$d/test_3dmark_launch_diag.exe"
        optional "$ROOT/vm/test_outputs/ucrtbase.dll" "$stage/$d/ucrtbase.dll"
        # WoW64 32-bit tests
        optional "$ROOT/vm/test_outputs/test_gpu_accel32.exe" "$stage/$d/x86/test_gpu_accel32.exe"
        optional "$ROOT/vm/test_outputs/3d_tests/wglgears32.exe" "$stage/$d/x86/wglgears32.exe"
        optional "$ROOT/vm/test_outputs/test_d3d9_min32.exe" "$stage/$d/x86/test_d3d9_min32.exe"
        optional "$ROOT/vm/test_outputs/ucrtbase32.dll" "$stage/$d/x86/ucrtbase.dll"
    done

    # x86 NT/2K/XP/Vista32 targets
    for d in xp-x86 vista-x86; do
        optional "$ROOT/vm/test_outputs/test_gpu_accel32.exe" "$stage/$d/test_gpu_accel32.exe"
        optional "$ROOT/vm/test_outputs/3d_tests/wglgears32.exe" "$stage/$d/wglgears32.exe"
        optional "$ROOT/vm/test_outputs/test_d3d9_min32.exe" "$stage/$d/test_d3d9_min32.exe"
        optional "$ROOT/vm/test_outputs/test_3dmark_launch_diag32.exe" "$stage/$d/test_3dmark_launch_diag32.exe"
        optional "$ROOT/vm/test_outputs/ucrtbase32.dll" "$stage/$d/ucrtbase.dll"
    done

    # Every 32-bit .exe in the XP/Vista x86 folders and the WoW64 x86 folders.
    stamp_xp_subsystem "$stage"/xp-x86/*.exe "$stage"/vista-x86/*.exe \
        "$stage"/xp-x64/x86/*.exe "$stage"/vista-x64/x86/*.exe

    # Windows NT 4.0 x86 3D tests (built with nvx_nt4_user_compat)
    for f in antigravity.exe wglgears.exe runner.exe legacy_ddraw.exe d3d9_scene.exe ddraw.dll wined3d.dll; do
        optional "$ROOT/vm/test_outputs/nt4/$f" "$stage/nt4-x86/$f"
    done

    # Win98 SE 3D tests
    for f in wglgears.exe d3d9_scene.exe legacy_ddraw.exe antigravity.exe runner.exe; do
        optional "$ROOT/vm/test_outputs/win98/$f" "$stage/win98/$f"
    done

    cat > "$stage/README.txt" <<EOF
NVX 3D Test Suites v$VERSION

Subfolders by target OS / architecture:
  xp-x64/    - Windows XP/2003 x64 (+ x86/ for WoW64 32-bit tests)
  xp-x86/    - Windows 2000/XP x86
  win98/     - Windows 98 SE (OpenGL wglgears, WineD3D D3D9, DDraw/D3D3)
  nt4-x86/   - Windows NT 4.0 x86
  vista-x64/ - Windows Vista+ x64 (+ x86/ for WoW64 32-bit tests)
  vista-x86/ - Windows Vista+ x86

Use only the folder that matches your Windows version and architecture. Programs from
another folder can fail with "is not a valid Win32 application".

These are console programs: run them from a Command Prompt (for example
"test_gpu_accel32.exe > out.txt 2>&1"), not by double-clicking.

Direct3D 9 tests (test_d3d9_min32.exe) use the NVX WineD3D d3d9.dll (with
wined3d.dll and wined9.dll) from the driver package. On Windows XP, Windows File
Protection restores the original System32\d3d9.dll, so copy those DLLs next to
the test program instead.
Step-by-step install and test instructions: docs/XP_X86_MANUAL_INSTALL.md in the
source repository.
EOF

    rm -f "$zipfile"
    (cd "$stage" && zip -X -qr "$zipfile" .)
    unzip -tqq "$zipfile"
    if unzip -Z1 "$zipfile" | grep -Ei '(^|/)(vnc|tightvnc)(/|[^/]*)|setup_vnc' >/dev/null; then
        echo "VNC content found in $zipfile" >&2
        exit 1
    fi
    echo "Created $zipfile"
}

if [[ $DO_INSTALLER -eq 1 ]]; then
    echo "==> Building debug-free universal installer"
    if [[ $SKIP_BUILD -eq 0 ]]; then
        NVX_TRACE_HOTPATH=0 \
        NVX_TRACE_ALLOCATIONS=0 \
        NVX_TRACE_FUNCTIONS=0 \
        EXPERIMENTAL_GSP=0 \
        UNSAFE_GSP_PROBE=0 \
        NVX_ENABLE_GR_CHANNEL_PROBE=0 \
        NVX_ENABLE_GR_PROMOTE_PROBE=0 \
        NVX_ENABLE_GR_SUBMISSION_PROBE=0 \
        NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=0 \
        NVX_WIN98_DIAG_SERIAL_RM_DEBUG=0 \
        NVX_WIN98_LOGFILE=0 \
        NVX_RELEASE_DIR="$WORK/rel-nodebug" \
        "$ROOT/package.sh" all
    fi
    NVX_STRIP_DEBUG=1 NVX_INSTALLER_OUT="$OUT" "$ROOT/install/build_installer.sh"
fi

if [[ $DO_TESTS_ZIP -eq 1 ]]; then
    echo "==> Building 3D test suites ZIP"
    build_3d_tests_zip
fi

if [[ $DO_DEBUG_ZIPS -eq 1 ]]; then
    echo "==> Building debug ZIPs for each OS/arch"
    DBG_STAGE="$WORK/dbg-zips"
    mkdir -p "$DBG_STAGE"
    if [[ $SKIP_BUILD -eq 1 ]]; then
        NVX_RELEASE_DIR="$DBG_STAGE" "$ROOT/package.sh" --skip-build all
    else
        NVX_TRACE_HOTPATH=1 \
        NVX_TRACE_ALLOCATIONS=1 \
        NVX_WIN98_DIAG_SERIAL_RM_DEBUG=1 \
        NVX_WIN98_LOGFILE=1 \
        NVX_RELEASE_DIR="$DBG_STAGE" \
        "$ROOT/package.sh" all
    fi
    for z in "$DBG_STAGE"/*.zip; do
        base="$(basename "$z" "-v$VERSION.zip")"
        mv -f "$z" "$OUT/${base}-debug-v$VERSION.zip"
        echo "Staged $OUT/${base}-debug-v$VERSION.zip"
    done
fi

echo "==> Writing SHA256SUMS.txt"
(cd "$OUT" && rm -f SHA256SUMS.txt && sha256sum ./*.exe ./*.zip > SHA256SUMS.txt)
ls -lh "$OUT"
echo "GitHub release artifacts ready in $OUT"
