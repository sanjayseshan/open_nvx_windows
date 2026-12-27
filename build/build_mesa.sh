#!/usr/bin/env bash
# Build one NVX Mesa WGL ICD variant (nvxogl64.dll / nvxogl32.dll) from the
# forked Mesa tree in submodules/mesa (https://github.com/sanjayseshan/mesa,
# branch nvx/25.1). All NVX changes are commits in the fork; this script
# never writes to the submodule: meson builds out of tree in
# build/cache/mesa-<os>-<arch>[-zink] and pthread9x (Win98) is copied into
# that build dir before make.
#
#   build/build_mesa.sh --arch x64|x86 --os xp|win98|nt4 [--zink 0|1] [--profile 0|1]
#
#   --os xp      XP/2000 (and XP x64) ICD. x64 or x86.
#   --os win98   Windows 98 SE DIOC-transport ICD (x86 only): -DNVX_WIN98_DIOC,
#                min-windows-version=4, pthread9x + crtfix.o on the ICD link.
#   --os nt4     NT 4.0 ICD (x86 only): no SSE (-Dsse2=false), linked with
#                src_nt4/nvx_nt4_user_compat.o.
#   --zink 0|1   Gallium Zink, on by default (NVX_MESA_ZINK=0 or --zink 0 for
#                an nvc0-only ICD). The renderer defaults to NVX_RENDERER=auto:
#                Zink on NVK, nvc0 fallback. Zink loads the NVK ICD
#                nvx_nvk.dll (build/build_nvk_win.sh).
#   --profile 1  XP only: -DNVX_ENABLE_PERF_PROFILE=1.
#
# Every option also has an environment form (the arguments win):
#   NVX_MESA_ARCH, NVX_MESA_OS, NVX_MESA_ZINK, NVX_MESA_PROFILE; for older
#   callers NVX_MESA_TRANSPORT=win98 means --os win98 and NVX_MESA_NT4=1 means
#   --os nt4. NVX_MESA_BUILD_DIR overrides the build dir,
#   NVX_MESA_GALLIUM_DRIVERS (default nouveau,softpipe), NVX_MESA_VULKAN_DRIVERS,
#   NVX_MESA_CLC, NVX_RUSTC/NVX_RUST_TARGET, MESON, NINJA, JOBS.
#
# Outputs:
#   --zink 1                 build/cache/zink_icd/<x64|x86|win98|nt4>/nvxogl{64,32}.dll
#   --os xp                  dist_full/nvxogl{64,32}.dll (+ dist_full/nvxmesa.dll on x64)
#   --os win98               dist_win98/nvxogl32.dll
#   --os nt4                 $NVX_MESA_NT4_OUT/nvxogl32.dll (default dist_nt4_3d/)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA_SRC="${NVX_MESA_SRC:-$ROOT/submodules/mesa}"
MESON="${MESON:-meson}"
NINJA="${NINJA:-ninja}"
# Mesa's generators are python scripts inside the source tree: keep them from
# writing __pycache__ into the submodule.
export PYTHONDONTWRITEBYTECODE=1

ARCH="${NVX_MESA_ARCH:-x64}"
OS="${NVX_MESA_OS:-}"
if [[ -z "$OS" ]]; then
    OS=xp
    [[ "${NVX_MESA_TRANSPORT:-xp}" == win98 ]] && OS=win98
    [[ "${NVX_MESA_NT4:-0}" == 1 ]] && OS=nt4
fi
ZINK="${NVX_MESA_ZINK:-1}"
PROFILE="${NVX_MESA_PROFILE:-0}"
usage() { sed -n '2,32p' "$0" >&2; exit 2; }
while [[ $# -gt 0 ]]; do
    case "$1" in
        --arch) ARCH="$2"; shift 2 ;;
        --os) OS="$2"; shift 2 ;;
        --zink) ZINK="$2"; shift 2 ;;
        --profile) PROFILE="$2"; shift 2 ;;
        -h|--help) usage ;;
        *) echo "unknown argument: $1" >&2; usage ;;
    esac
done
NVX_MESA_NT4_OUT="${NVX_MESA_NT4_OUT:-$ROOT/dist_nt4_3d}"

[[ "$ZINK" == 0 || "$ZINK" == 1 ]] || { echo "--zink must be 0 or 1" >&2; exit 1; }
[[ "$PROFILE" == 0 || "$PROFILE" == 1 ]] || { echo "--profile must be 0 or 1" >&2; exit 1; }
case "$OS" in
    xp) ;;
    win98|nt4) [[ "$ARCH" == x86 ]] || { echo "--os $OS is x86-only" >&2; exit 1; } ;;
    *) echo "--os must be xp, win98 or nt4" >&2; exit 1 ;;
esac
case "$ARCH" in
    x64)
        MESA_CROSS_FILE="$ROOT/build/mesa_xp64.ini"
        MESA_DLL_NAME=nvxogl64
        MESA_TARGET=x86_64-pc-windows-gnu
        MESA_OBJDUMP=x86_64-w64-mingw32-objdump
        ;;
    x86)
        if [[ "$OS" == win98 ]]; then
            MESA_CROSS_FILE="$ROOT/build/mesa_win98.ini"
        else
            MESA_CROSS_FILE="$ROOT/build/mesa_xp32.ini"
        fi
        MESA_DLL_NAME=nvxogl32
        MESA_TARGET=i686-pc-windows-gnu
        MESA_OBJDUMP=i686-w64-mingw32-objdump
        ;;
    *) echo "--arch must be x64 or x86" >&2; exit 1 ;;
esac
if [[ ! -f "$MESA_SRC/src/nvx/nvx_winsys.c" ]]; then
    echo "Forked Mesa not found at $MESA_SRC (git submodule update --init submodules/mesa)" >&2
    exit 1
fi

ZINK_SUFFIX=""
if [[ "$ZINK" == 1 ]]; then ZINK_SUFFIX=-zink; fi
BUILD_DIR="${NVX_MESA_BUILD_DIR:-$ROOT/build/cache/mesa-$OS-$ARCH$ZINK_SUFFIX}"
mkdir -p "$BUILD_DIR"
BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"

# Per-variant meson options. WGL_LINK_ARGS is a list of quoted meson strings
# (values such as -Wl,--exclude-libs=pthread contain commas). Link-only extras go through the fork's
# nvx-wgl-link-args option, never the cross file (they would leak into
# Meson's compiler probes).
EXTRA_MESON=()
WGL_LINK_ARGS=""
# Mesa's version option 5 disables its Vista-era futex path. The cross file
# carries the actual target API floor (XP for release, Win98 for DIOC).
MESA_MIN_WINDOWS_VERSION=5
PTHREAD_DIR=""
if [[ "$OS" == nt4 ]]; then
    # NT4 never enables SSE (CR4.OSFXSR): any SSE instruction raises #UD.
    EXTRA_MESON+=(-Dsse2=false)
    NT4_COMPAT_OBJ="$BUILD_DIR.nvx-nt4-user-compat.o"  # outside: meson --wipe clears BUILD_DIR
    mkdir -p "$(dirname "$BUILD_DIR")"
    i686-w64-mingw32-gcc -O2 -c "$ROOT/src_nt4/nvx_nt4_user_compat.c" -o "$NT4_COMPAT_OBJ"
    WGL_LINK_ARGS="'$NT4_COMPAT_OBJ'"
elif [[ "$OS" == win98 ]]; then
    MESA_MIN_WINDOWS_VERSION=4
    # pthread9x from the fork, copied into the build dir and built there
    # (rsync keeps mtimes, so make only rebuilds what changed).
    PTHREAD_DIR="$BUILD_DIR/pthread9x"
    mkdir -p "$PTHREAD_DIR"
    rsync -a "$MESA_SRC/nvx/pthread9x/" "$PTHREAD_DIR/"
    make -C "$PTHREAD_DIR/winpthreads"
    [[ -s "$PTHREAD_DIR/winpthreads/libpthread.a" && -s "$PTHREAD_DIR/winpthreads/crtfix.o" ]] ||
        { echo "pthread9x build failed in $PTHREAD_DIR" >&2; exit 1; }
    # Match Mesa9x's Win98 link: crtfix.o is an explicit object on the ICD
    # link only.
    WGL_LINK_ARGS="'$PTHREAD_DIR/winpthreads/crtfix.o', '-L$PTHREAD_DIR/winpthreads', '-lpthread', '-Wl,--exclude-libs=pthread', '-Wl,--allow-multiple-definition'"
fi

# Include Nouveau so WGL exercises the native Gallium screen factory.
# Softpipe remains available as a deliberate fallback.
MESA_GALLIUM_DRIVERS="${NVX_MESA_GALLIUM_DRIVERS:-nouveau,softpipe}"
if [[ "$ZINK" == 1 && ",$MESA_GALLIUM_DRIVERS," != *,zink,* ]]; then
    MESA_GALLIUM_DRIVERS="$MESA_GALLIUM_DRIVERS,zink"
fi
MESA_VULKAN_DRIVERS="${NVX_MESA_VULKAN_DRIVERS:-}"
MESA_CLC="${NVX_MESA_CLC:-auto}"

XP_CROSS_FILE="$BUILD_DIR.ini"
python3 - "$MESA_CROSS_FILE" "$XP_CROSS_FILE" "$MESA_SRC/src/nvx/xp_include" \
    "$ROOT/src_driver" "${NVX_RUSTC:-}" "${NVX_RUST_TARGET:-$MESA_TARGET}" "$OS" \
    "$PTHREAD_DIR" "$PROFILE" "$ZINK" <<'PY'
from pathlib import Path
import sys

source, destination, include_dir, abi_dir, rustc, rust_target, os_name, pthread_dir, profile, zink = sys.argv[1:]
text = Path(source).read_text()

def append(text, option, extra):
    prefix = f"{option} = ["
    lines = text.splitlines()
    for index, line in enumerate(lines):
        if line.startswith(prefix):
            lines[index] = line[:-1] + extra + "]"
            return "\n".join(lines) + "\n"
    raise SystemExit(f"missing {option} in Mesa cross file")

for option in ("c_args", "cpp_args"):
    # xp_include: XP/Win9x shims (xf86drm.h, sys/ioccom.h, ...); src_driver:
    # the driver ABI headers nvx_3d_abi.h / include/nvx_openrm_rmapi_abi.h.
    extra = f", '-I{include_dir}', '-I{abi_dir}', '-I{abi_dir}/include'"
    if os_name == "win98":
        extra += ", '-DNVX_WIN98_DIOC=1', '-DWIN9X=1', '-D_WIN32_WINDOWS=0x0410', '-D_CRTIMP=', '-I" + pthread_dir + "/winpthreads/include'"
    if os_name == "xp" and profile == "1":
        extra += ", '-DNVX_ENABLE_PERF_PROFILE=1'"
    if zink == "1":
        extra += ", '-DNVX_ENABLE_ZINK=1', '-DNVX_NVK_DLL=\"nvx_nvk.dll\"'"
    text = append(text, option, extra)
if os_name == "win98":
    # Match Mesa9x's MinGW Win32 threading model. The POSIX driver silently
    # appends libwinpthread, conflicting with pthread9x's allocator shims.
    text = text.replace("i686-w64-mingw32-gcc-posix", "i686-w64-mingw32-gcc-win32")
    text = text.replace("i686-w64-mingw32-g++-posix", "i686-w64-mingw32-g++")
    for option in ("c_link_args", "cpp_link_args"):
        text = append(text, option, f", '-L{pthread_dir}/winpthreads'")
if rustc:
    text = text.replace('[binaries]\n',
                        '[binaries]\nrust = ' +
                        repr([rustc, '--target', rust_target]) + '\n', 1)
Path(destination).write_text(text)
PY

DLL="$BUILD_DIR/src/gallium/targets/wgl/${MESA_DLL_NAME}.dll"
MESA_WGL_DLL="$BUILD_DIR/src/gallium/targets/libgl-gdi/opengl32.dll"
MESON_ARGS=(
    --cross-file "$XP_CROSS_FILE"
    --buildtype=release -Dstrip=true -Dplatforms=windows
    -Dgallium-drivers="$MESA_GALLIUM_DRIVERS" -Dvulkan-drivers="$MESA_VULKAN_DRIVERS" -Dllvm=disabled
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true
    -Dmesa-clc="$MESA_CLC" --wrap-mode=nodownload
    -Dgallium-wgl-dll-name="$MESA_DLL_NAME" -Ddefault_library=static
    -Dmin-windows-version="$MESA_MIN_WINDOWS_VERSION"
    -Dnvx-wgl-link-args="[$WGL_LINK_ARGS]"
    "${EXTRA_MESON[@]}"
)
# Reconfigure in place only when meson, the generated cross file, the source
# path and the option set are unchanged; otherwise wipe (Meson can keep stale
# cross-file flags on reconfigure).
STAMP="$("$MESON" --version) $(realpath "$MESA_SRC") $(sha256sum "$XP_CROSS_FILE" | cut -d' ' -f1) ${MESON_ARGS[*]}"
if [[ -f "$BUILD_DIR/meson-private/coredata.dat" && -f "$BUILD_DIR/.nvx-stamp" &&
      "$(cat "$BUILD_DIR/.nvx-stamp")" == "$STAMP" ]]; then
    "$MESON" setup --reconfigure "$BUILD_DIR" "$MESA_SRC" "${MESON_ARGS[@]}"
elif [[ -f "$BUILD_DIR/meson-private/coredata.dat" ]]; then
    "$MESON" setup --wipe "$BUILD_DIR" "$MESA_SRC" "${MESON_ARGS[@]}"
else
    "$MESON" setup "$BUILD_DIR" "$MESA_SRC" "${MESON_ARGS[@]}"
fi
printf '%s\n' "$STAMP" > "$BUILD_DIR/.nvx-stamp"
"$NINJA" -C "$BUILD_DIR" -j"${JOBS:-4}"

if [[ ! -s "$DLL" ]]; then
    echo "Mesa WGL ICD was not produced: $DLL" >&2
    exit 1
fi
if [[ ! -s "$MESA_WGL_DLL" ]]; then
    echo "Mesa WGL frontend was not produced: $MESA_WGL_DLL" >&2
    exit 1
fi
imports=$($MESA_OBJDUMP -p "$DLL" | sed -n 's/^[[:space:]]*DLL Name: //p')
if printf '%s\n' "$imports" | grep -Eiq 'api-ms-win|winpthread|libz'; then
    echo "Mesa ICD has non-XP runtime imports:" >&2
    printf '%s\n' "$imports" >&2
    exit 1
fi
if [[ "$OS" == win98 ]]; then
    # The import audit rejects any API the Win9x kernel32/msvcrt lack.
    unsupported=$("$MESA_OBJDUMP" -p "$DLL" | \
        grep -E 'GetConsoleWindow|GetModuleHandleExW|GetProcessAffinityMask|GetProcessTimes|GetThreadTimes|GlobalMemoryStatusEx|IsDebuggerPresent|SetThreadAffinityMask|GetRandomRgn|SwitchToThread|_aligned_(malloc|realloc|free)' || true)
    if [[ -n "$unsupported" ]]; then
        echo "Win98 ICD still imports APIs unavailable on Win9x:" >&2
        printf '%s\n' "$unsupported" >&2
        exit 1
    fi
fi

if [[ "$ZINK" == 1 ]]; then
    case "$OS" in xp) VARIANT="$ARCH" ;; *) VARIANT="$OS" ;; esac
    mkdir -p "$ROOT/build/cache/zink_icd/$VARIANT"
    install -m 0644 "$DLL" "$ROOT/build/cache/zink_icd/$VARIANT/${MESA_DLL_NAME}.dll"
    echo "Built Zink-enabled $OS $ARCH Mesa WGL ICD: $ROOT/build/cache/zink_icd/$VARIANT/${MESA_DLL_NAME}.dll"
fi
if [[ "$OS" == win98 ]]; then
    # Goes to dist_win98 only; it must never replace the XP ICD in dist_full.
    mkdir -p "$ROOT/dist_win98"
    install -m 0644 "$DLL" "$ROOT/dist_win98/${MESA_DLL_NAME}.dll"
    echo "Built Win98-DIOC x86 Mesa WGL ICD: $ROOT/dist_win98/${MESA_DLL_NAME}.dll"
elif [[ "$OS" == nt4 ]]; then
    mkdir -p "$NVX_MESA_NT4_OUT"
    install -m 0644 "$DLL" "$NVX_MESA_NT4_OUT/${MESA_DLL_NAME}.dll"
    echo "Built NT4 x86 Mesa WGL ICD: $NVX_MESA_NT4_OUT/${MESA_DLL_NAME}.dll"
else
    mkdir -p "$ROOT/dist_full"
    install -m 0644 "$DLL" "$ROOT/dist_full/${MESA_DLL_NAME}.dll"
    if [[ "$ARCH" == x64 ]]; then
        install -m 0644 "$MESA_WGL_DLL" "$ROOT/dist_full/nvxmesa.dll"
        echo "Built direct Mesa WGL diagnostic frontend: $ROOT/dist_full/nvxmesa.dll"
    fi
    echo "Built XP $ARCH Mesa WGL ICD ($MESA_GALLIUM_DRIVERS): $ROOT/dist_full/${MESA_DLL_NAME}.dll"
fi
echo "Imported DLLs:"
printf '%s\n' "$imports"

# Record only packaged XP builds.
if [[ "$OS" == xp && "$ZINK" != 1 ]]; then
    mkdir -p "$ROOT/vm/build_manifests"
    {
        dirty=""
        if [[ -n "$(git -C "$MESA_SRC" status --porcelain --untracked-files=no)" ]]; then dirty=" (dirty)"; fi
        echo "mesa $(git -C "$MESA_SRC" rev-parse HEAD)$dirty"
        sha256sum "$ROOT/dist_full/${MESA_DLL_NAME}.dll"
    } > "$ROOT/vm/build_manifests/mesa-build-manifest-${ARCH}.txt"
fi
