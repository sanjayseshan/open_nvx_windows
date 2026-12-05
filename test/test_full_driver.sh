#!/usr/bin/env bash
set -euo pipefail

NVX_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NVX_ARCHIVE="$NVX_ROOT/test_logs"
NVX_STAMP="$(date +%Y%m%d-%H%M%S)"
NVX_TEST_VERSION="4.0.0.44"
NVX_PERF_MODE="${NVX_PERF_MODE:-quiet}"
case "$NVX_PERF_MODE" in
    quiet|diagnostic) ;;
    *) echo "NVX_PERF_MODE must be quiet or diagnostic" >&2; exit 1 ;;
esac
echo "==> Performance profile mode: $NVX_PERF_MODE"
NVX_CAPTURE_NVC0_BATCHES="${NVX_CAPTURE_NVC0_BATCHES:-0}"
case "$NVX_CAPTURE_NVC0_BATCHES" in
    0|1) ;;
    *) echo "NVX_CAPTURE_NVC0_BATCHES must be 0 or 1" >&2; exit 1 ;;
esac
NVX_D3D9_BACKEND="${NVX_D3D9_BACKEND:-nine}"
export NVX_D3D9_BACKEND
case "$NVX_D3D9_BACKEND" in
    wined3d|nine) ;;
    *) echo "NVX_D3D9_BACKEND must be wined3d or nine" >&2; exit 1 ;;
esac
NVX_GPU_READBACK_TRACE="${NVX_GPU_READBACK_TRACE:-0}"
case "$NVX_GPU_READBACK_TRACE" in
    0|1) ;;
    *) echo "NVX_GPU_READBACK_TRACE must be 0 or 1" >&2; exit 1 ;;
esac
export NVX_GPU_READBACK_TRACE
if [ "${NVX_NINE_ONLY:-0}" = "1" ]; then
    NVX_REQUIRE_HW_OPENGL="${NVX_REQUIRE_HW_OPENGL:-0}"
else
    NVX_REQUIRE_HW_OPENGL="${NVX_REQUIRE_HW_OPENGL:-1}"
fi
NVX_RUN_3DMARK="${NVX_RUN_3DMARK:-0}"
case "$NVX_RUN_3DMARK" in
    0) NVX_TEST_TIMEOUT="${NVX_TEST_TIMEOUT:-240}" ;;
    1) NVX_TEST_TIMEOUT="${NVX_TEST_TIMEOUT:-1200}" ;;
    *) echo "NVX_RUN_3DMARK must be 0 or 1" >&2; exit 1 ;;
esac
NVX_RUN_LOG="$NVX_ARCHIVE/v$NVX_TEST_VERSION-$NVX_STAMP.log"
if [ "$NVX_D3D9_BACKEND" = "nine" ]; then
    echo "==> Selecting Gallium Nine for x86 D3D9; WineD3D is excluded from this test path"
    "$NVX_ROOT/build_d3d9_nine.sh"
fi
if [ "${NVX_BUILD_WINED3D:-1}" = "1" ]; then
    NVX_WINE_BUILD="${NVX_WINE_BUILD:-/tmp/nvx-wined3d-xp-$NVX_TEST_VERSION-$NVX_STAMP}"
    export NVX_WINE_BUILD
    echo "==> Building pinned WineD3D for XP x64 and Wine9x for XP x86"
    NVX_WINE_ARCHES=x64 "$NVX_ROOT/test/build_wined3d_xp.sh"
    "$NVX_ROOT/test/build_wine9x_xp.sh"
fi
if [ "${NVX_DISPLAY_MODE_CYCLES:-0}" = "1" ]; then
    x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static-libgcc \
        "$NVX_ROOT/test/test_display_modes.c" -luser32 \
        -o "$NVX_ROOT/test/test_display_modes.exe"
else
    rm -f "$NVX_ROOT/test/test_display_modes.exe"
fi
NVX_TEST_FLAGS=()
NVX_MESA_TEST_FLAGS=()
if [ "${NVX_TRACE_ICD_CALLBACKS:-0}" = "1" ]; then
    NVX_TEST_FLAGS+=("-DNVX_TRACE_ICD_CALLBACKS=1")
fi
if [ "${NVX_MESA_APPLOCAL:-0}" = "1" ]; then
    NVX_TEST_FLAGS+=("-DNVX_MESA_APPLOCAL_FRONTEND=1")
fi
if [ "${NVX_GR_SUBMISSION_PROBE:-0}" = "1" ]; then
    NVX_TEST_FLAGS+=("-DNVX_REQUIRE_3D_ABI=1")
fi
if [ -n "${NVX_NVC0_P2MF_PROBE_TARGET:-}" ]; then
    case "$NVX_NVC0_P2MF_PROBE_TARGET" in
        gart|fb) ;;
        *) echo "NVX_NVC0_P2MF_PROBE_TARGET must be gart or fb." >&2; exit 1 ;;
    esac
    echo "==> Building isolated same-channel P2MF BO probe target=$NVX_NVC0_P2MF_PROBE_TARGET"
    x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -static-libgcc \
        -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 \
        -I"$NVX_ROOT/src_driver" -I"$NVX_ROOT/patches/mesa9x/project" \
        "$NVX_ROOT/test/nvx_p2mf_probe.c" \
        "$NVX_ROOT/patches/mesa9x/project/nvx_winsys.c" \
        "$NVX_ROOT/patches/mesa9x/project/nvx_winsys_win32.c" \
        "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_bo.c" \
        "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_pushbuf.c" \
        -lgdi32 -luser32 -o "$NVX_ROOT/test/nvx_p2mf_probe.exe"
else
    rm -f "$NVX_ROOT/test/nvx_p2mf_probe.exe"
fi
if [ "${NVX_MESA_GALLIUM_BRIDGE:-0}" = "1" ]; then
    NVX_MESA_TEST_FLAGS+=("-DNVX_MESA_GALLIUM_BRIDGE_PROBE=1" "-DNVX_MESA_ZF32_DIAGNOSTIC=1")
    if [ "${NVX_MESA_DISABLE_DEPTH:-0}" = "1" ]; then
        NVX_MESA_TEST_FLAGS+=("-DNVX_MESA_BRIDGE_DISABLE_DEPTH=1")
    fi
    case "${NVX_MESA_DEPTH_MODE:-}" in
        "") ;;
        2|3)
            if [ "${NVX_MESA_DISABLE_DEPTH:-0}" = "1" ]; then
                echo "Choose either NVX_MESA_DISABLE_DEPTH or NVX_MESA_DEPTH_MODE." >&2
                exit 1
            fi
            NVX_MESA_TEST_FLAGS+=("-DNVX_MESA_DEPTH_MODE_OVERRIDE=${NVX_MESA_DEPTH_MODE}")
            ;;
        *)
            echo "NVX_MESA_DEPTH_MODE must be 2 (zeta attach only) or 3 (depth test without writes)." >&2
            exit 1
            ;;
    esac
fi

mkdir -p "$NVX_ARCHIVE"
if [ -f "$NVX_ROOT/vm_serial.log" ]; then
    cp "$NVX_ROOT/vm_serial.log" "$NVX_ARCHIVE/before-v$NVX_TEST_VERSION-$NVX_STAMP.log"
fi

echo "==> Running host tests and building the RM-managed GR-channel probe v$NVX_TEST_VERSION (no ISO)"
python3 "$NVX_ROOT/test/audit_ampere_vertex_shader.py"
x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -static-libgcc "${NVX_TEST_FLAGS[@]}" "${NVX_MESA_TEST_FLAGS[@]}" \
    -DNVX_TEST_NOUVEAU_PUSHBUF=1 -I"$NVX_ROOT/patches/mesa9x/project" \
    "$NVX_ROOT/test/test_gpu_accel.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_winsys.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_winsys_win32.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_bo.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_pushbuf.c" \
    -lopengl32 -lgdi32 -luser32 \
    -o "$NVX_ROOT/test/test_gpu_accel.exe"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -static-libgcc \
    -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 \
    -DNVX_TEST_NOUVEAU_PUSHBUF=1 -I"$NVX_ROOT/patches/mesa9x/project" \
    "$NVX_ROOT/test/test_gpu_accel.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_winsys.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_winsys_win32.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_bo.c" \
    "$NVX_ROOT/patches/mesa9x/project/nvx_nouveau_pushbuf.c" \
    -lopengl32 -lgdi32 -luser32 \
    -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,2 \
    -o "$NVX_ROOT/test/test_gpu_accel32.exe"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -static-libgcc \
    -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 \
    "$NVX_ROOT/test/test_3dmark_launch_diag.c" -lpsapi \
    -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,2 \
    -o "$NVX_ROOT/test/test_3dmark_launch_diag.exe"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -static-libgcc \
    -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 \
    "$NVX_ROOT/test/run_3dmark_full.c" -luser32 \
    -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,2 \
    -o "$NVX_ROOT/test/run_3dmark_full.exe"
x86_64-w64-mingw32-gcc -x c -O2 -static-libgcc -I"$NVX_ROOT/src_driver" "$NVX_ROOT/test/3d_tests/glxgears_main.cpp" -lopengl32 -lgdi32 -luser32 -o "$NVX_ROOT/test/3d_tests/wglgears.exe"
i686-w64-mingw32-gcc -x c -O2 -static-libgcc -D_WIN32_WINNT=0x0502 -DWINVER=0x0502 -I"$NVX_ROOT/src_driver" "$NVX_ROOT/test/3d_tests/glxgears_main.cpp" -lopengl32 -lgdi32 -luser32 -Wl,--major-subsystem-version,5 -Wl,--minor-subsystem-version,2 -o "$NVX_ROOT/test/3d_tests/wglgears32.exe"
x86_64-w64-mingw32-gcc -O2 -shared -static-libgcc "$NVX_ROOT/test/ucrtbase_xp.c" "$NVX_ROOT/test/ucrtbase.def" -o "$NVX_ROOT/test/ucrtbase.dll" -lm
i686-w64-mingw32-gcc -O2 -shared -static-libgcc "$NVX_ROOT/test/ucrtbase_xp.c" "$NVX_ROOT/test/ucrtbase.def" -o "$NVX_ROOT/test/ucrtbase32.dll" -lm
cp "$NVX_ROOT/test/test_gpu_accel.exe" "$NVX_ROOT/dist_full/test_gpu_accel.exe"
cp "$NVX_ROOT/test/3d_tests/wglgears.exe" "$NVX_ROOT/dist_full/wglgears.exe"
cp "$NVX_ROOT/test/ucrtbase.dll" "$NVX_ROOT/dist_full/ucrtbase.dll"
if [ -d "$NVX_ROOT/test/wined3d_xp/x64" ]; then
    for dll in d3d9.dll d3d8.dll ddraw.dll wined3d.dll libwine.dll; do
        if [ -f "$NVX_ROOT/test/wined3d_xp/x64/$dll" ]; then
            cp -v "$NVX_ROOT/test/wined3d_xp/x64/$dll" "$NVX_ROOT/dist_full/"
        fi
    done
    # 32-bit Direct3D applications (including 3DMark05) load their WineD3D
    # stack from SysWOW64. Keep that package in step with the x86 runtime just
    # built above instead of silently reusing older dist_full/x86 DLLs.
    mkdir -p "$NVX_ROOT/dist_full/x86"
    if [ "$NVX_D3D9_BACKEND" = "nine" ]; then
        # The x86 D3D9 entrypoint is the Mesa Nine frontend staged above.
        # Keep Wine9x's XP D3D8/DirectDraw and shared runtime beside Nine.
        for dll in d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
            if [ -f "$NVX_ROOT/test/wined3d_xp/x86/$dll" ]; then
                cp -v "$NVX_ROOT/test/wined3d_xp/x86/$dll" "$NVX_ROOT/dist_full/x86/"
            fi
        done
    else
        for dll in d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined8.dll wined9.dll winedd.dll; do
            if [ -f "$NVX_ROOT/test/wined3d_xp/x86/$dll" ]; then
                cp -v "$NVX_ROOT/test/wined3d_xp/x86/$dll" "$NVX_ROOT/dist_full/x86/"
            fi
        done
    fi
elif [ -f /usr/lib/x86_64-linux-gnu/wine/x86_64-windows/d3d9.dll ]; then
    cp -v /usr/lib/x86_64-linux-gnu/wine/x86_64-windows/d3d9.dll "$NVX_ROOT/dist_full/d3d9.dll"
    if [ -f /usr/lib/x86_64-linux-gnu/wine/x86_64-windows/wined3d.dll ]; then
        python3 -c "
with open('/usr/lib/x86_64-linux-gnu/wine/x86_64-windows/wined3d.dll', 'rb') as f:
    orig = f.read()
patched = orig.replace(b'gdi32.dll\0', b'nvxgdi.dl\0')
with open('$NVX_ROOT/dist_full/wined3d.dll', 'wb') as f:
    f.write(patched)
"
    fi
fi
if [ "${NVX_GR_CHANNEL_PROBE:-0}" = "1" ]; then
    NVX_DRIVER_BUILD_TARGET=full-gr-probe
    NVX_DRIVER_BUILD_ARGS=("NVX_ENABLE_GR_CHANNEL_PROBE=1" "NVX_TRACE_HOTPATH=0")
    echo "==> Enabling the isolated Ampere GR allocation probe (no rendering submission)"
    if [ "${NVX_GR_PROMOTE_PROBE:-0}" = "1" ]; then
        NVX_DRIVER_BUILD_ARGS+=("NVX_ENABLE_GR_PROMOTE_PROBE=1")
        echo "==> Enabling isolated GR context initialization and VA-binding probe"
    fi
    if [ "${NVX_GR_SUBMISSION_PROBE:-0}" = "1" ]; then
        if [ "${NVX_GR_PROMOTE_PROBE:-0}" != "1" ]; then
            echo "GR submission probe requires NVX_GR_PROMOTE_PROBE=1." >&2
            exit 1
        fi
        NVX_DRIVER_BUILD_ARGS+=("NVX_ENABLE_GR_SUBMISSION_PROBE=1")
        echo "==> Enabling isolated GR semaphore-completion probe"
    fi
    if [ "${NVX_GR_UNPRIVILEGED_CONTEXT_PROBE:-0}" = "1" ]; then
        if [ "${NVX_GR_SUBMISSION_PROBE:-0}" != "1" ]; then
            echo "Unprivileged context probe requires the GR submission probe." >&2
            exit 1
        fi
        NVX_DRIVER_BUILD_ARGS+=("NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=1")
        echo "==> Testing unprivileged GR PTEs in this isolated diagnostic build"
    fi
else
    NVX_DRIVER_BUILD_TARGET=full
    NVX_DRIVER_BUILD_ARGS=("NVX_TRACE_HOTPATH=0" "NVX_NVC0_PERF_SAMPLE_INTERVAL=${NVX_NVC0_PERF_SAMPLE_INTERVAL:-16384}")
fi
if [ "$NVX_CAPTURE_NVC0_BATCHES" = "1" ]; then
    NVX_DRIVER_BUILD_ARGS+=("NVX_CAPTURE_NVC0_BATCHES=1")
    echo "==> Capturing bounded NVC0 batch previews for fence-fault diagnosis"
fi
if [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != root ]; then
    sudo -u "$SUDO_USER" make -C "$NVX_ROOT/src_driver" check "$NVX_DRIVER_BUILD_TARGET" "${NVX_DRIVER_BUILD_ARGS[@]}"
    sudo -u "$SUDO_USER" cp "$NVX_ROOT/src_driver/nvxmp.sys" "$NVX_ROOT/dist_full/nvxmp.sys"
else
    make -C "$NVX_ROOT/src_driver" check "$NVX_DRIVER_BUILD_TARGET" "${NVX_DRIVER_BUILD_ARGS[@]}"
    cp "$NVX_ROOT/src_driver/nvxmp.sys" "$NVX_ROOT/dist_full/nvxmp.sys"
fi
if [ "${NVX_BUILD_MESA_ICD:-0}" = "1" ]; then
    make -C "$NVX_ROOT/src_disp" clean
    # The display DDI must advertise non-generic OpenGL pixel formats to GDI;
    # otherwise XP selects PFD_GENERIC_FORMAT and stays on GDI Generic before
    # it can dispatch context creation to the ICD.
    make -C "$NVX_ROOT/src_disp" NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1
elif [ -f "$NVX_ROOT/dist_full/nvxogl64.dll" ]; then
    make -C "$NVX_ROOT/src_disp" clean
    # Mesa ICD already built; rebuild nvxdisp with OpenGL DDI enabled so that
    # both architectures export DrvDescribePixelFormat/DrvSetPixelFormat/
    # DrvSwapBuffers. The x86 build needs the same feature define or WOW64
    # apps select PFD_GENERIC_FORMAT and fall back to GDI Generic.
    make -C "$NVX_ROOT/src_disp" NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1
else
    make -C "$NVX_ROOT/src_disp"
fi
make -C "$NVX_ROOT/src_disp" check
cp "$NVX_ROOT/src_disp/nvxdisp.dll" "$NVX_ROOT/dist_full/nvxdisp.dll"
rm -f "$NVX_ROOT/dist_full/nvxdisp32.dll"

# Keep the offline package INF aligned with the version used for this test
# build.
NVX_DRIVER_DATE="$(date +%m/%d/%Y)"
sed -i -E "s|^DriverVer[[:space:]]*=.*|DriverVer   = $NVX_DRIVER_DATE, $NVX_TEST_VERSION|" \
    "$NVX_ROOT/dist_full/nvx.inf"

if [ "${NVX_BUILD_MESA_ICD:-0}" = "1" ]; then
    echo "==> Building the XP x64 Mesa WGL ICD (Nouveau with softpipe fallback)"
    "$NVX_ROOT/test/build_mesa_xp64.sh"
    echo "==> Building the XP x86 Mesa WGL ICD for WOW64 applications"
    "$NVX_ROOT/test/build_mesa_xp32.sh"
fi

if [ ! -f "$NVX_ROOT/dist_full/nvxdisp.dll" ]; then
    echo "Refusing test: dist_full/nvxdisp.dll is missing." >&2
    exit 1
fi
echo "==> Verified miniport/display package pairing"
sha256sum "$NVX_ROOT/dist_full/nvxmp.sys" "$NVX_ROOT/dist_full/nvxdisp.dll"
if [ -f "$NVX_ROOT/dist_full/nvxogl64.dll" ]; then
    echo "==> XP x64 OpenGL ICD package"
    sha256sum "$NVX_ROOT/dist_full/nvxogl64.dll"
fi
if [ -f "$NVX_ROOT/dist_full/nvxogl32.dll" ]; then
    echo "==> XP x86 OpenGL ICD package"
    sha256sum "$NVX_ROOT/dist_full/nvxogl32.dll"
fi

if [ "${NVX_RAPID_3D:-0}" = "1" ]; then
    echo "==> Guest test mode: focused 3D resource transfer, batch validation, 64x16 clear, full-size color matrix, fences, and readback cases"
fi
echo "==> Updating the offline XP guest with dist_full"
if [ -n "${NVX_NVC0_P2MF_PROBE_TARGET:-}" ]; then
    echo "==> Guest diagnostic enabled: same-channel P2MF target=$NVX_NVC0_P2MF_PROBE_TARGET"
fi
NVX_RUN_3DMARK="$NVX_RUN_3DMARK" \
NVX_GPU_READBACK_TRACE="$NVX_GPU_READBACK_TRACE" \
    "$NVX_ROOT/test/update_disk_driver_user.sh" full

if [ ! -e /dev/vfio/vfio ]; then
    echo "VFIO is not ready. See ROOTLESS_TESTING.md." >&2
    exit 1
fi

finish() {
    echo
    echo "==> Result log: $NVX_RUN_LOG"
    if [ -f "$NVX_ROOT/winxp_x64.qcow2" ] && command -v guestfish >/dev/null 2>&1; then
        for guest_log in nvx_exception.log mesa_bridge.log mesa99.log mesa99_trace.log nvx_nouveau_trace.log nvxogl_trace.txt nvxmp.log test_accel.log wglgears.log 3dmark05.log 3dmark_caps.log; do
            case "$guest_log" in
                3dmark05.log|3dmark_caps.log)
                    [ "$NVX_RUN_3DMARK" = "1" ] || continue ;;
            esac
            echo "==> Guest OpenGL trace: $guest_log"
            printf "\n[GUEST_LOG_BEGIN] %s\n" "$guest_log" >> "$NVX_RUN_LOG"
            if [ "$guest_log" = "nvxmp.log" ]; then
                guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i cat "/WINDOWS/$guest_log" \
                    >> "$NVX_RUN_LOG" 2>/dev/null || true
                continue
            fi
            guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i cat "/$guest_log" \
                >> "$NVX_RUN_LOG" 2>/dev/null || \
            guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i cat "/test_accel/$guest_log" \
                >> "$NVX_RUN_LOG" 2>/dev/null || true
        done
        if [ "$NVX_RUN_3DMARK" = "1" ] && \
           guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download \
               /3dmark05.3dr "${NVX_RUN_LOG%.log}-3dmark05.3dr" 2>/dev/null; then
            echo "==> 3DMark05 result file: ${NVX_RUN_LOG%.log}-3dmark05.3dr"
            python3 -c "
import zipfile, xml.etree.ElementTree as ET, sys
try:
    with zipfile.ZipFile('${NVX_RUN_LOG%.log}-3dmark05.3dr', 'r') as z:
        root = ET.fromstring(z.read('Result.xml').decode('utf-16'))
    print('==================================================')
    print(' 3DMark05 Benchmark Results')
    print('==================================================')
    for res in root.findall('.//Result'):
        name_el, val_el = res.find('Name'), res.find('ResultValue')
        name = name_el.find('.//Formatted').text if name_el is not None and name_el.find('.//Formatted') is not None else ''
        val = val_el.text if val_el is not None else ''
        if name:
            try:
                fval = float(val)
                if fval >= 0:
                    print(f'  {name:36s}: {fval:10.2f}')
            except ValueError:
                pass
    print('==================================================')
except Exception as e:
    print('Could not parse 3dmark05.3dr:', e)
" 2>&1 | tee -a "$NVX_RUN_LOG"
        fi
        if [ "$NVX_RUN_3DMARK" = "1" ] && \
           guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download \
               /3dmark05.log "${NVX_RUN_LOG%.log}-3dmark05.log" 2>/dev/null; then
            echo "==> 3DMark05 output: ${NVX_RUN_LOG%.log}-3dmark05.log"
        fi
        if [ "$NVX_RUN_3DMARK" = "1" ]; then
            guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download \
                /3dmark_caps.log "${NVX_RUN_LOG%.log}-d3d9-caps.log" 2>/dev/null || true
        fi
        if [ "$NVX_RUN_3DMARK" = "1" ]; then
            guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download \
                /3dmark_text.log "${NVX_RUN_LOG%.log}-3dmark_text.log" 2>/dev/null && \
            cat "${NVX_RUN_LOG%.log}-3dmark_text.log" | tee -a "$NVX_RUN_LOG" || true
            guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download \
                /3dmark_score.ppm "${NVX_RUN_LOG%.log}-3dmark_score.ppm" 2>/dev/null && \
            echo "==> 3DMark05 score capture: ${NVX_RUN_LOG%.log}-3dmark_score.ppm" || true
        fi
        # Only collect captures recorded by this run, rather than old files
        # left on the guest disk when hardware context creation fails.
        for capture in wglgears-render.ppm wglgears-present.ppm; do
            if grep -Fq "file=C:\\$capture " "$NVX_RUN_LOG"; then
                guestfish --ro -a "$NVX_ROOT/winxp_x64.qcow2" -i download "/$capture" \
                    "${NVX_RUN_LOG%.log}-$capture" 2>/dev/null || true
            fi
        done
    fi
    if [ -f "$NVX_RUN_LOG" ]; then
        echo "==> Display hardware verification"
        if grep -q '\[DISPLAY-VERIFY\]' "$NVX_RUN_LOG"; then
            grep '\[DISPLAY-VERIFY\]' "$NVX_RUN_LOG" | tail -12 || true
            echo "DISPLAY RESULT: Inspect the latest head IDs, DP lane lock and UPDATE notifier above; GPU copy success alone does not verify scanout."
        else
            echo "DISPLAY RESULT: No display verification recorded; monitor activation is unverified."
        fi
        if grep -q '\[OPENGL_FRAME_PROGRESS\]' "$NVX_RUN_LOG"; then
            echo "==> OpenGL Frame Progress:"
            grep '\[OPENGL_FRAME_PROGRESS\]' "$NVX_RUN_LOG" | tail -6 || true
        fi
        if grep -q '\[OPENGL_RESULT\]' "$NVX_RUN_LOG"; then
            grep '\[OPENGL_RESULT\]' "$NVX_RUN_LOG" | tail -1
            if grep -q '\[OPENGL_RESULT\] RENDERED' "$NVX_RUN_LOG"; then
                echo "OPENGL RESULT: rendered through a non-software OpenGL renderer; verify renderer name and GPU activity."
            elif grep -q '\[OPENGL_RESULT\] SOFTWARE' "$NVX_RUN_LOG"; then
                echo "OPENGL RESULT: software renderer only; hardware OpenGL is not operational."
            else
                echo "OPENGL RESULT: test failed or did not finish."
            fi
        else
            echo "OPENGL RESULT: no current renderer classification was recorded."
        fi
        if grep -q '\[WGLGEARS\]' "$NVX_RUN_LOG"; then
            echo "==> Wglgears 3D Benchmark:"
            grep -E '\[WGLGEARS\]|GL_RENDERER|GL_VENDOR|GL_VERSION' "$NVX_RUN_LOG" | tail -10 || true
        fi
        if grep -q '\[NVX_3D_RESULT\]' "$NVX_RUN_LOG"; then
            grep '\[NVX_3D_RESULT\]' "$NVX_RUN_LOG" | tail -1
        elif grep -q '\[NVX_3D_RAPID_RESULT\]' "$NVX_RUN_LOG"; then
            grep '\[NVX_3D_RAPID_RESULT\]' "$NVX_RUN_LOG" | tail -1
        else
            echo "NVX 3D RESULT: no user allocation/submission test result was recorded."
        fi
        grep -E "Miniport Driver|\[SEC2\]|\[GSP\]|\[RM\]|\[GR\]|\[COPY\]|\[FB\]|\[FBMAP\]|\[RESET\]" "$NVX_RUN_LOG" | tail -80 || true
        if grep -q 'NVX \[GR\]: GR submission disabled' "$NVX_RUN_LOG"; then
            echo "GR RESULT: context layout queried; no graphics submission or rendering was tested."
        elif grep -q 'NVX \[GR\]: firmware assertions observed during submission' "$NVX_RUN_LOG"; then
            echo "GR RESULT: firmware assertions occurred during the probe; graphics execution is unverified."
        elif grep -q 'NVX \[GR\]: green triangle pixel readback verified' "$NVX_RUN_LOG"; then
            echo "GR RESULT: hardware triangle draw, green pixel readback, and semaphore completed successfully!"
        elif grep -q 'NVX \[GR\]: black triangle pixel readback verified' "$NVX_RUN_LOG"; then
            echo "GR RESULT: hardware triangle rasterization, black pixel readback, and semaphore completed; texture output is not verified."
        elif grep -q 'NVX \[GR\]: triangle probe produced no verified colored pixels' "$NVX_RUN_LOG"; then
            echo "GR RESULT: clear readback passed, but the triangle produced no verified colored pixels."
        elif grep -qE 'NVX \[GR\]: 3D CLEAR_SURFACE (verified|readback verified)' "$NVX_RUN_LOG"; then
            echo "GR RESULT: 3D rasterizer clear and semaphore completed successfully!"
        elif grep -q 'NVX \[GR\]: I2M data write verified' "$NVX_RUN_LOG"; then
            echo "GR RESULT: graphics pipeline data write and semaphore completed successfully!"
        elif grep -q 'NVX \[GR\]: GR semaphore release completed' "$NVX_RUN_LOG"; then
            echo "GR RESULT: graphics semaphore completed; no draw has been verified."
        elif grep -q 'NVX \[GR\]:' "$NVX_RUN_LOG"; then
            echo "GR RESULT: graphics engine probe ran but did not complete; inspect the GR diagnostics above."
        fi
        if grep -q 'NVX \[ACCEL\]: GPU Copy' "$NVX_RUN_LOG"; then
            grep 'NVX \[ACCEL\]: GPU Copy' "$NVX_RUN_LOG" | tail -8 || true
            echo "2D COPY RESULT: GPU screen-copy submissions were logged."
        else
            echo "2D COPY RESULT: no GPU screen-copy submission was logged; the CopyBits fast path may not have been exercised."
        fi
        if grep -q '\[2D\]: GPU solid fill' "$NVX_RUN_LOG"; then
            grep '\[2D\]: GPU solid fill' "$NVX_RUN_LOG" | tail -8 || true
            echo "2D RESULT: GPU solid fills were submitted; verify rectangles visually and inspect fallback/corruption behavior."
        else
            echo "2D RESULT: no GPU solid-fill submission was logged; the new GDI fast path was not exercised or did not activate."
        fi
        if grep -q 'NVX \[RM\]: MMU fault queued' "$NVX_RUN_LOG"; then
            echo "RESULT: GPU MMU fault reported; accelerated queues were disabled and native display may have fallen back."
        elif grep -q 'NVX \[COPY-Q\]: submit timeout' "$NVX_RUN_LOG"; then
            echo "RESULT: Copy Engine submission timed out after initialization; native display may have fallen back."
        elif grep -q 'RM INIT_DONE received' "$NVX_RUN_LOG"; then
            if grep -q 'GPU copy completed and verified' "$NVX_RUN_LOG"; then
                echo "RESULT: GPU copy completion verified."
            else
                echo "RESULT: RM INIT_DONE received; GPU execution is still unverified."
            fi
        elif grep -q 'Bootstrap incomplete; staging retained' "$NVX_RUN_LOG"; then
            echo "RESULT: FWSEC passed but GSP bootstrap remains incomplete; inspect SEC2/GSP diagnostics."
        elif grep -q "NVX \[FWSEC-EXEC\]: FRTS initialized and WPR2 validated" "$NVX_RUN_LOG"; then
            echo "RESULT: FWSEC executed; FRTS and WPR2 validation passed."
        elif grep -q "retained for hardware safety" "$NVX_RUN_LOG"; then
            echo "RESULT: FWSEC completion was ambiguous; DMA storage was safely retained."
        elif grep -q "execution did not validate" "$NVX_RUN_LOG"; then
            echo "RESULT: FWSEC halted/failed validation; GSP boot remained blocked."
        elif grep -q "NVX \[FWSEC-DMA\]: buffer scrubbed and released" "$NVX_RUN_LOG"; then
            echo "RESULT: coherent FWSEC DMA staging passed and the buffer was released."
        elif grep -q "NVX \[FWSEC\]: desc=" "$NVX_RUN_LOG"; then
            echo "RESULT: complete PROM and FWSEC descriptor parsed read-only."
        elif grep -q "FWSEC/FRTS is required" "$NVX_RUN_LOG"; then
            echo "RESULT: GSP writes remained gated; inspect VBIOS probe status."
        elif grep -q "Mailbox0: 0x0000000000000091" "$NVX_RUN_LOG"; then
            echo "RESULT: SEC2 executed, but Booter Load returned 0x91."
        elif grep -q "Verified: 0xA0A0A0A0A0A0A0A0" "$NVX_RUN_LOG"; then
            echo "RESULT: WPR verification passed."
        elif grep -q "\[RESET\]" "$NVX_RUN_LOG"; then
            echo "RESULT: Windows invoked the reset callback; record the visible STOP code."
        else
            echo "RESULT: inconclusive; preserve the complete log and visible screen state."
        fi
    fi
}
trap finish EXIT

echo "==> Launching VFIO VM. QEMU will not reboot after a guest crash."
echo "==> For a booted guest use 'system_powerdown' and wait for XP to exit."
echo "==> If XP does not shut down, QEMU will remain running for manual recovery."
ln -sfn "$NVX_RUN_LOG" "$NVX_ROOT/vm_serial.log"
if [ "${NVX_AUTO_RETRY:-0}" = "1" ]; then
    MAX_RETRIES="${MAX_RETRIES:-10}" BOOT_TIMEOUT="${BOOT_TIMEOUT:-35}" \
        NVX_TEST_TIMEOUT="$NVX_TEST_TIMEOUT" \
        NVX_RUN_3DMARK="$NVX_RUN_3DMARK" \
        NVX_DRIVER_ISO="${NVX_DRIVER_ISO:-$NVX_ROOT/nvx_driver_full.iso}" \
        NVX_SERIAL_LOG="$NVX_RUN_LOG" \
        "$NVX_ROOT/test/run_vfio_xp_autoretry.sh"
else
    NVX_DRIVER_ISO="${NVX_DRIVER_ISO:-$NVX_ROOT/nvx_driver_full.iso}" \
    NVX_SERIAL_LOG="$NVX_RUN_LOG" \
        "$NVX_ROOT/test/run_vfio_vm.sh"
fi

finish
trap - EXIT

if [ "${NVX_DISPLAY_MODE_CYCLES:-0}" = "1" ] &&
   ! grep -Fq '[DISPLAY_CYCLES] PASS' "$NVX_RUN_LOG"; then
    echo "ERROR: repeated native display mode test did not pass; see $NVX_RUN_LOG" >&2
    exit 1
fi

if [ "$NVX_REQUIRE_HW_OPENGL" = "1" ] &&
   ! grep -q '\[OPENGL_RESULT\] RENDERED' "$NVX_RUN_LOG"; then
    echo "ERROR: hardware OpenGL was not proven; see $NVX_RUN_LOG" >&2
    exit 1
fi

# Application frame counters can advance after the ICD loses its channel.
# Never accept RENDERED when the native GPU submission path failed.
if [ "$NVX_REQUIRE_HW_OPENGL" = "1" ] &&
   grep -Eq '\[NVC0-BATCH\]: (submission did not complete|GPU kick/fence failed|reject channel/session)' "$NVX_RUN_LOG"; then
    echo "ERROR: native GPU submissions failed despite application frame markers; see $NVX_RUN_LOG" >&2
    exit 1
fi

if [ "$NVX_RUN_3DMARK" = "1" ]; then
    if grep -Fq "[3DMARK05_NOT_INSTALLED]" "$NVX_RUN_LOG"; then
        echo "ERROR: 3DMark05 executable was not found in the guest" >&2
        exit 1
    fi
    if grep -Fq "Failed to get a GL context" "${NVX_RUN_LOG%.log}-3dmark05.log"; then
        echo "ERROR: WineD3D adapter OpenGL context creation failed" >&2
        exit 1
    fi
    if ! grep -Fq '[3DMARK05_EXIT] code=0' "$NVX_RUN_LOG"; then
        echo "ERROR: 3DMark05 did not exit successfully; see $NVX_RUN_LOG and its 3DMark artifact" >&2
        exit 1
    fi
    if ! grep -Fq '[ALL_BENCHMARKS_FINISHED] Status: PASS' "$NVX_RUN_LOG"; then
        echo "ERROR: guest benchmark suite did not complete successfully; see $NVX_RUN_LOG" >&2
        exit 1
    fi
    echo "[3DMARK05_GPU_PROOF] PASS: NVC0 submissions completed on the GPU during the benchmark run" | tee -a "$NVX_RUN_LOG"
fi
