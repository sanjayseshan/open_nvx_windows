#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESON="${MESON:-/tmp/nvx-meson-venv/bin/meson}"
if [ ! -x "$MESON" ] && command -v meson >/dev/null 2>&1; then
    MESON="$(command -v meson)"
fi
NINJA="${NINJA:-ninja}"
NVX_MESA_ARCH="${NVX_MESA_ARCH:-x64}"
NVX_MESA_TRANSPORT="${NVX_MESA_TRANSPORT:-xp}"
NVX_MESA_PROFILE="${NVX_MESA_PROFILE:-0}"
# NVX_MESA_NT4=1: x86 XP-transport ICD linked with src_nt4/nvx_nt4_user_compat.o
# for NT 4.0 (isolated build dir; output to $NVX_MESA_NT4_OUT, never dist_full).
NVX_MESA_NT4="${NVX_MESA_NT4:-0}"
NVX_MESA_NT4_OUT="${NVX_MESA_NT4_OUT:-$ROOT/dist_nt4_3d}"
# NVX_MESA_ZINK=1: also build Gallium Zink (renderer chosen at run time with NVX_RENDERER=zink|auto, nvc0 stays
# the fallback). Zink loads the NVK ICD DLL nvx_nvk.dll. Isolated build dir; the DLL goes to build/cache/zink_icd/,
# never to dist_full.
NVX_MESA_ZINK="${NVX_MESA_ZINK:-0}"
ZINK_VARIANT="$NVX_MESA_ARCH"
[[ "${NVX_MESA_TRANSPORT:-xp}" == win98 ]] && ZINK_VARIANT=win98
[[ "${NVX_MESA_NT4:-0}" == 1 ]] && ZINK_VARIANT=nt4
NT4_COMPAT_OBJ=""
NT4_MESON_ARGS=()
if [[ "$NVX_MESA_PROFILE" != 0 && "$NVX_MESA_PROFILE" != 1 ]]; then
    echo "NVX_MESA_PROFILE must be 0 or 1" >&2
    exit 1
fi
case "$NVX_MESA_ARCH" in
    x64)
        MESA_ARCH_SUFFIX=64
        MESA_CROSS_FILE="$ROOT/build/mesa_xp64.ini"
        MESA_DLL_NAME=nvxogl64
        MESA_TARGET=x86_64-pc-windows-gnu
        MESA_OBJDUMP=x86_64-w64-mingw32-objdump
        ;;
    x86)
        MESA_ARCH_SUFFIX=32
        if [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
            MESA_CROSS_FILE="$ROOT/build/mesa_win98.ini"
        else
            MESA_CROSS_FILE="$ROOT/build/mesa_xp32.ini"
        fi
        MESA_DLL_NAME=nvxogl32
        MESA_TARGET=i686-pc-windows-gnu
        MESA_OBJDUMP=i686-w64-mingw32-objdump
        ;;
    *) echo "NVX_MESA_ARCH must be x64 or x86" >&2; exit 1 ;;
esac
if [[ "$NVX_MESA_TRANSPORT" != xp && "$NVX_MESA_TRANSPORT" != win98 ]]; then
    echo "NVX_MESA_TRANSPORT must be xp or win98" >&2
    exit 1
fi
if [[ "$NVX_MESA_TRANSPORT" == win98 && "$NVX_MESA_ARCH" != x86 ]]; then
    echo "The Win98 DIOC transport is x86-only" >&2
    exit 1
fi
if [[ "$NVX_MESA_NT4" == 1 ]]; then
    [[ "$NVX_MESA_ARCH" == x86 && "$NVX_MESA_TRANSPORT" == xp ]] || { echo "NVX_MESA_NT4 needs x86 + xp transport" >&2; exit 1; }
    NT4_COMPAT_OBJ="${TMPDIR:-/tmp}/nvx-nt4-user-compat.o"
    i686-w64-mingw32-gcc -O2 -c "$ROOT/src_nt4/nvx_nt4_user_compat.c" -o "$NT4_COMPAT_OBJ"
    BUILD_DIR="${NVX_MESA_BUILD_DIR:-$([[ "$NVX_MESA_ZINK" == 1 ]] && echo "$ROOT/build/cache/nvx-mesa-nt4-zink-build" || echo "${TMPDIR:-/tmp}/nvx-mesa-nt4-build")}"
    # NT4 never enables SSE (CR4.OSFXSR): any SSE instruction raises #UD.
    NT4_MESON_ARGS=(-Dsse2=false)
elif [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
    BUILD_DIR="${NVX_MESA_BUILD_DIR:-$([[ "$NVX_MESA_ZINK" == 1 ]] && echo "$ROOT/build/cache/nvx-mesa-win98-zink-build" || echo "${TMPDIR:-/tmp}/nvx-mesa-win98-dioc-build")}"
elif [[ "$NVX_MESA_ZINK" == 1 ]]; then
    BUILD_DIR="${NVX_MESA_BUILD_DIR:-$ROOT/build/cache/nvx-mesa-xp${MESA_ARCH_SUFFIX}-zink-build}"
else
    BUILD_DIR="${NVX_MESA_BUILD_DIR:-${TMPDIR:-/tmp}/nvx-mesa-xp${MESA_ARCH_SUFFIX}-build}"
fi
WIN98_PTHREAD_DIR=""
if [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
    PTHREAD_SOURCE="$ROOT/submodules/mesa9x/winpthreads"
    PTHREAD_REV="$(git -C "$PTHREAD_SOURCE" rev-parse HEAD)"
    WIN98_PTHREAD_PATCH="$ROOT/patches/mesa9x/project/win98/0002-winpthreads-win9x-cpu-count.patch"
    WIN98_CRT_PATCH="$ROOT/patches/mesa9x/project/win98/0004-winpthreads-win98-crt-compat.patch"
    WIN98_PTHREAD_PATCH_HASH="$(sha256sum "$WIN98_PTHREAD_PATCH" "$WIN98_CRT_PATCH" | sha256sum | cut -c1-12)"
    WIN98_PTHREAD_DIR="${NVX_WIN98_PTHREAD_DIR:-${TMPDIR:-/tmp}/nvx-win98-pthread-$PTHREAD_REV-$WIN98_PTHREAD_PATCH_HASH}"
    if [[ ! -s "$WIN98_PTHREAD_DIR/winpthreads/libpthread.a" ||
          ! -s "$WIN98_PTHREAD_DIR/winpthreads/crtfix.o" ]]; then
        mkdir -p "$WIN98_PTHREAD_DIR/winpthreads"
        git -C "$PTHREAD_SOURCE" archive HEAD |
            tar -x -C "$WIN98_PTHREAD_DIR/winpthreads"
        patch -d "$WIN98_PTHREAD_DIR/winpthreads" -p1 \
            < "$WIN98_PTHREAD_PATCH"
        patch -d "$WIN98_PTHREAD_DIR/winpthreads" -p1 \
            < "$WIN98_CRT_PATCH"
        cp "$ROOT/submodules/mesa9x/config.mk" \
           "$ROOT/submodules/mesa9x/pthread.mk" "$WIN98_PTHREAD_DIR/"
        make -C "$WIN98_PTHREAD_DIR/winpthreads"
    fi
fi
XP_CROSS_FILE="${BUILD_DIR}.ini"
DLL="$BUILD_DIR/src/gallium/targets/wgl/${MESA_DLL_NAME}.dll"
MESA_WGL_DLL="$BUILD_DIR/src/gallium/targets/libgl-gdi/opengl32.dll"
# Mesa's version option 5 disables its Vista-era futex path. The cross file
# carries the actual target API floor (XP for release, Win98 for DIOC smoke).
# Final Win98 imports are checked against the known Win9x-incompatible APIs.
MESA_MIN_WINDOWS_VERSION=5
if [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
    # Mesa's upstream option only allows Win7+; the NVX Win9x compatibility
    # patch lowers that gate to 4. The Win98 transport build uses the same
    # guarded XP/Win9x shims, but remains isolated from the XP package.
    MESA_MIN_WINDOWS_VERSION=4
fi
# Include Nouveau in the normal XP ICD package so WGL exercises the native
# Gallium screen factory. Softpipe remains available as a deliberate fallback
# while the NVX channel/submission boundary is being brought up.
MESA_GALLIUM_DRIVERS="${NVX_MESA_GALLIUM_DRIVERS:-nouveau,softpipe}"
if [[ "$NVX_MESA_ZINK" == 1 && ",$MESA_GALLIUM_DRIVERS," != *,zink,* ]]; then
    MESA_GALLIUM_DRIVERS="$MESA_GALLIUM_DRIVERS,zink"
fi
MESA_VULKAN_DRIVERS="${NVX_MESA_VULKAN_DRIVERS:-}"
MESA_CLC="${NVX_MESA_CLC:-auto}"
MESON_VERSION_FILE="$BUILD_DIR/.nvx-meson-version"
MESON_VERSION="$($MESON --version)"
MESA_CROSS_HASH_FILE="$BUILD_DIR/.nvx-cross-file-hash"
MESA_SOURCE_PATH_FILE="$BUILD_DIR/.nvx-source-path"
MESA_SOURCE_PATH="$(realpath "$ROOT/submodules/x64/mesa")"

mkdir -p "$BUILD_DIR"
python3 - "$MESA_CROSS_FILE" "$XP_CROSS_FILE" \
    "$ROOT/patches/mesa9x/project/xp_include" "${NVX_RUSTC:-}" \
    "${NVX_RUST_TARGET:-$MESA_TARGET}" "$NVX_MESA_TRANSPORT" \
    "$WIN98_PTHREAD_DIR" "$NVX_MESA_PROFILE" "$NVX_MESA_ZINK" <<'PY'
from pathlib import Path
import sys

source, destination, include_dir, rustc, rust_target, transport, pthread_dir, profile, zink = sys.argv[1:]
text = Path(source).read_text()
for option in ("c_args", "cpp_args"):
    prefix = f"{option} = ["
    lines = text.splitlines()
    for index, line in enumerate(lines):
        if line.startswith(prefix):
            extra = f", '-I{include_dir}'"
            if transport == "win98":
                extra += ", '-DNVX_WIN98_DIOC=1', '-DWIN9X=1', '-D_WIN32_WINDOWS=0x0410', '-D_CRTIMP=', '-I" + pthread_dir + "/winpthreads/include'"
            if transport == "xp" and profile == "1":
                extra += ", '-DNVX_ENABLE_PERF_PROFILE=1'"
            if zink == "1":
                extra += ", '-DNVX_ENABLE_ZINK=1', '-DNVX_NVK_DLL=\"nvx_nvk.dll\"'"
            lines[index] = line[:-1] + extra + "]"
            break
    else:
        raise SystemExit(f"missing {option} in Mesa cross file")
    text = "\n".join(lines) + "\n"
Path(destination).write_text(text)
if transport == "win98":
    text = Path(destination).read_text()
    # Match Mesa9x's MinGW Win32 threading model. The POSIX driver silently
    # appends libwinpthread, conflicting with pthread9x's allocator shims.
    text = text.replace("i686-w64-mingw32-gcc-posix", "i686-w64-mingw32-gcc-win32")
    text = text.replace("i686-w64-mingw32-g++-posix", "i686-w64-mingw32-g++")
    Path(destination).write_text(text)
    text = Path(destination).read_text()
    for option in ("c_link_args", "cpp_link_args"):
        prefix = f"{option} = ["
        lines = text.splitlines()
        for index, line in enumerate(lines):
            if line.startswith(prefix):
                lines[index] = line[:-1] + f", '-L{pthread_dir}/winpthreads']"
                break
        else:
            raise SystemExit(f"missing {option} in Mesa cross file")
        text = "\n".join(lines) + "\n"
    Path(destination).write_text(text)
if rustc:
    text = Path(destination).read_text()
    text = text.replace('[binaries]\n',
                        '[binaries]\nrust = ' +
                        repr([rustc, '--target', rust_target]) + '\n', 1)
    Path(destination).write_text(text)
PY
MESA_CROSS_HASH="$(sha256sum "$XP_CROSS_FILE" | awk '{print $1}')"

restore_mesa_sources() {
    # apply_mesa_xp_patches.sh requires a clean submodule before it starts.
    # Restore to that exact baseline instead of reversing every patch: reverse
    # checks can match untouched source and insert/remove overlapping lines.
    rm -f "$ROOT/submodules/x64/mesa/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c"
    git -C "$ROOT/submodules/x64/mesa" restore --worktree -- .
    python3 - "$ROOT/submodules/x64/mesa/src/c11/impl/nvx_win32_xp.h" <<'PY'
from pathlib import Path
import sys
Path(sys.argv[1]).unlink(missing_ok=True)
PY
}
trap restore_mesa_sources EXIT
"$ROOT/build/apply_mesa_xp_patches.sh"
if [[ "$NVX_MESA_ZINK" == 1 ]]; then
    python3 "$ROOT/build/nvx_zink_patch.py" "$ROOT/submodules/x64/mesa"
fi
if [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
    WIN98_MESA_PATCH="$ROOT/patches/mesa9x/project/win98/0001-win98-mesa-api-compat.patch"
    WIN98_VERSION_PATCH="$ROOT/patches/mesa9x/project/win98/0003-mesa-win98-version-floor.patch"
    WIN98_TLS_PATCH="$ROOT/patches/mesa9x/project/win98/0005-wgl-tls-critical-section-init.patch"
    git -C "$ROOT/submodules/x64/mesa" apply --check "$WIN98_VERSION_PATCH"
    git -C "$ROOT/submodules/x64/mesa" apply "$WIN98_VERSION_PATCH"
    git -C "$ROOT/submodules/x64/mesa" apply --check "$WIN98_MESA_PATCH"
    git -C "$ROOT/submodules/x64/mesa" apply "$WIN98_MESA_PATCH"
    git -C "$ROOT/submodules/x64/mesa" apply --check "$WIN98_TLS_PATCH"
    git -C "$ROOT/submodules/x64/mesa" apply "$WIN98_TLS_PATCH"
    if [[ "$NVX_MESA_ZINK" == 1 ]]; then
        # Nine's Win9x present (added by the win98 patch above) only knew the
        # nouveau GPU present; Zink fell through to a per-frame CPU readback
        # (fresh 3 MB staging BO + map + StretchDIBits). Route it to the Zink
        # zero-copy present that nvx_zink_patch.py inserted into wgl.c.
        python3 - "$ROOT/submodules/x64/mesa/src/gallium/targets/wgl/wgl.c" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1]); t = p.read_text()
old = '   if (use_nouveau && !pSrcRect && !pDstRect && nvx_wgl_present_gpu(screen, ctx, res, dc))\n      return TRUE;\n'
new = ('   if (use_nouveau && !pSrcRect && !pDstRect) {\n'
       '      if (!memcmp(screen->get_name(screen), "zink", 4)) {\n'
       '         if (nvx_zink_present_gpu(screen, ctx, res, dc))\n'
       '            return TRUE;\n'
       '      } else if (nvx_wgl_present_gpu(screen, ctx, res, dc)) {\n'
       '         return TRUE;\n'
       '      }\n'
       '   }\n')
if old not in t:
    raise SystemExit("win98 MesaPresent zink anchor not found")
p.write_text(t.replace(old, new, 1))
PY
    fi
    if [[ "$NVX_MESA_ZINK" == 1 ]]; then
        # u_upload_alloc can return no buffer when the guest is out of
        # lockable pages; zink_buffer_map dereferenced the NULL staging_res
        # (3DMark03 Win98 crash). Fail the map instead.
        python3 - "$ROOT/submodules/x64/mesa/src/gallium/drivers/zink/zink_resource.c" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1]); t = p.read_text()
old = ('                        (struct pipe_resource **)&trans->staging_res, (void **)&ptr);\n'
       '            trans->offset = offset;\n')
new = ('                        (struct pipe_resource **)&trans->staging_res, (void **)&ptr);\n'
       '            if (!trans->staging_res || !ptr)\n'
       '               goto fail;\n'
       '            trans->offset = offset;\n')
if "if (!trans->staging_res || !ptr)" not in t:
    if old not in t:
        raise SystemExit("zink buffer_map upload anchor not found")
    p.write_text(t.replace(old, new, 1))
PY
    fi
    # Match Mesa9x's Win98 link: crtfix.o must be an explicit object on the
    # ICD DLL link, not a global cross-file link arg (which contaminates
    # Meson's compiler feature probes).
    python3 - "$ROOT/submodules/x64/mesa/src/gallium/targets/wgl/meson.build" \
        "$WIN98_PTHREAD_DIR/winpthreads/crtfix.o" \
        "$WIN98_PTHREAD_DIR/winpthreads" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
text = p.read_text()
anchor = "gallium_wgl_link_args = []"
if text.count(anchor) != 1:
    raise SystemExit("could not uniquely find WGL link-args anchor")
text = text.replace(anchor,
                    "gallium_wgl_link_args = [" + repr(sys.argv[2]) + ", " +
                    repr("-L" + sys.argv[3]) + ", '-lpthread', " +
                    "'-Wl,--exclude-libs=pthread', " +
                    "'-Wl,--allow-multiple-definition']")
p.write_text(text)
PY
fi
if [[ "$NVX_MESA_NT4" == 1 ]]; then
    python3 - "$ROOT/submodules/x64/mesa/src/gallium/targets/wgl/meson.build" \
        "$NT4_COMPAT_OBJ" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
text = p.read_text()
anchor = "gallium_wgl_link_args = []"
if text.count(anchor) != 1:
    raise SystemExit("could not uniquely find WGL link-args anchor")
p.write_text(text.replace(anchor, "gallium_wgl_link_args = [" + repr(sys.argv[2]) + "]"))
PY
fi
if [[ -e "$ROOT/submodules/x64/mesa/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c" ]]; then
    echo "Refusing to overwrite existing Nouveau source: nvx_xf86drm.c" >&2
    exit 1
fi
cp "$ROOT/patches/mesa9x/project/nvx_xf86drm.c" \
   "$ROOT/submodules/x64/mesa/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c"
if [[ -f "$BUILD_DIR/meson-private/coredata.dat" &&
      -f "$MESON_VERSION_FILE" &&
      "$(cat "$MESON_VERSION_FILE")" == "$MESON_VERSION" &&
      -f "$MESA_CROSS_HASH_FILE" &&
      "$(cat "$MESA_CROSS_HASH_FILE")" == "$MESA_CROSS_HASH" &&
      -f "$MESA_SOURCE_PATH_FILE" &&
      "$(cat "$MESA_SOURCE_PATH_FILE")" == "$MESA_SOURCE_PATH" ]]; then
    "$MESON" setup --reconfigure "$BUILD_DIR" "$ROOT/submodules/x64/mesa" \
        --cross-file "$XP_CROSS_FILE" \
        --buildtype=release -Dstrip=true -Dplatforms=windows \
        -Dgallium-drivers="$MESA_GALLIUM_DRIVERS" -Dvulkan-drivers="$MESA_VULKAN_DRIVERS" -Dllvm=disabled \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true \
        -Dmesa-clc="$MESA_CLC" \
        -Dgallium-wgl-dll-name="$MESA_DLL_NAME" -Ddefault_library=static \
        -Dmin-windows-version="$MESA_MIN_WINDOWS_VERSION" \
        "${NT4_MESON_ARGS[@]}"
elif [[ -f "$BUILD_DIR/meson-private/coredata.dat" ]]; then
    # Meson can retain stale cross-file flags and option metadata on
    # reconfigure. Wipe when the Meson executable or generated cross file
    # changes so architecture/transport flags and XP options are refreshed.
    "$MESON" setup --wipe "$BUILD_DIR" "$ROOT/submodules/x64/mesa" \
        --cross-file "$XP_CROSS_FILE" \
        --buildtype=release -Dstrip=true -Dplatforms=windows \
        -Dgallium-drivers="$MESA_GALLIUM_DRIVERS" -Dvulkan-drivers="$MESA_VULKAN_DRIVERS" -Dllvm=disabled \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true \
        -Dmesa-clc="$MESA_CLC" \
        -Dgallium-wgl-dll-name="$MESA_DLL_NAME" -Ddefault_library=static \
        -Dmin-windows-version="$MESA_MIN_WINDOWS_VERSION" \
        "${NT4_MESON_ARGS[@]}"
else
    "$MESON" setup "$BUILD_DIR" "$ROOT/submodules/x64/mesa" \
        --cross-file "$XP_CROSS_FILE" \
        --buildtype=release -Dstrip=true -Dplatforms=windows \
        -Dgallium-drivers="$MESA_GALLIUM_DRIVERS" -Dvulkan-drivers="$MESA_VULKAN_DRIVERS" -Dllvm=disabled \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true \
        -Dmesa-clc="$MESA_CLC" \
        -Dgallium-wgl-dll-name="$MESA_DLL_NAME" -Ddefault_library=static \
        -Dmin-windows-version="$MESA_MIN_WINDOWS_VERSION" \
        "${NT4_MESON_ARGS[@]}"
fi
printf '%s\n' "$MESON_VERSION" > "$MESON_VERSION_FILE"
printf '%s\n' "$MESA_CROSS_HASH" > "$MESA_CROSS_HASH_FILE"
printf '%s\n' "$MESA_SOURCE_PATH" > "$MESA_SOURCE_PATH_FILE"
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

if [[ "$NVX_MESA_ZINK" == 1 ]]; then
    mkdir -p "$ROOT/build/cache/zink_icd/$ZINK_VARIANT"
    install -m 0644 "$DLL" "$ROOT/build/cache/zink_icd/$ZINK_VARIANT/${MESA_DLL_NAME}.dll"
    echo "Built Zink-enabled $NVX_MESA_ARCH Mesa WGL ICD: $ROOT/build/cache/zink_icd/$ZINK_VARIANT/${MESA_DLL_NAME}.dll"
elif [[ "$NVX_MESA_TRANSPORT" == win98 ]]; then
    # Win98 DIOC transport build. The import audit below rejects any API the
    # Win9x kernel32/msvcrt lack. The artifact goes to dist_win98 only; it must
    # never replace the XP ICD in dist_full.
    unsupported=$("$MESA_OBJDUMP" -p "$DLL" | \
        grep -E 'GetConsoleWindow|GetModuleHandleExW|GetProcessAffinityMask|GetProcessTimes|GetThreadTimes|GlobalMemoryStatusEx|IsDebuggerPresent|SetThreadAffinityMask|GetRandomRgn|SwitchToThread|_aligned_(malloc|realloc|free)' || true)
    if [[ -n "$unsupported" ]]; then
        echo "Win98 smoke ICD still imports APIs unavailable on Win9x:" >&2
        printf '%s\n' "$unsupported" >&2
        exit 1
    fi
    mkdir -p "$ROOT/dist_win98"
    install -m 0644 "$DLL" "$ROOT/dist_win98/${MESA_DLL_NAME}.dll"
    echo "Built Win98-DIOC x86 Mesa WGL ICD: $ROOT/dist_win98/${MESA_DLL_NAME}.dll"
elif [[ "$NVX_MESA_NT4" == 1 ]]; then
    mkdir -p "$NVX_MESA_NT4_OUT"
    install -m 0644 "$DLL" "$NVX_MESA_NT4_OUT/${MESA_DLL_NAME}.dll"
    echo "Built NT4 x86 Mesa WGL ICD: $NVX_MESA_NT4_OUT/${MESA_DLL_NAME}.dll"
else
    install -m 0644 "$DLL" "$ROOT/dist_full/${MESA_DLL_NAME}.dll"
    if [[ "$NVX_MESA_ARCH" == x64 ]]; then
        install -m 0644 "$MESA_WGL_DLL" "$ROOT/dist_full/nvxmesa.dll"
    fi
    echo "Built XP $NVX_MESA_ARCH Mesa WGL ICD ($MESA_GALLIUM_DRIVERS): $ROOT/dist_full/${MESA_DLL_NAME}.dll"
    if [[ "$NVX_MESA_ARCH" == x64 ]]; then
        echo "Built direct Mesa WGL diagnostic frontend: $ROOT/dist_full/nvxmesa.dll"
    fi
fi
echo "Imported DLLs:"
printf '%s\n' "$imports"

# Record only packaged XP builds. The Win98-DIOC ICD goes to dist_win98 and
# must not alter XP release manifests.
if [[ "$NVX_MESA_TRANSPORT" == xp && "$NVX_MESA_NT4" != 1 && "$NVX_MESA_ZINK" != 1 ]]; then
    mkdir -p "$ROOT/vm/build_manifests"
    {
        git -C "$ROOT/submodules/x64/mesa" rev-parse HEAD
        while IFS= read -r relative_patch; do
            [ -n "$relative_patch" ] || continue
            sha256sum "$ROOT/$relative_patch"
        done < "$ROOT/build/mesa25_patch_series.txt"
        sha256sum "$ROOT/dist_full/${MESA_DLL_NAME}.dll"
    } > "$ROOT/vm/build_manifests/mesa-build-manifest-${NVX_MESA_ARCH}.txt"
fi
