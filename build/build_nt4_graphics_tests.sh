#!/usr/bin/env bash
# Build the Win98 graphics suite (GDI squares, OpenGL cube, WGL gears,
# DDraw/D3D legacy, Gallium Nine) as NT 4.0 executables. Each binary links
# src_nt4/nvx_nt4_user_compat.c so imports NT4 lacks (EnumDisplayMonitors,
# Toolhelp module walk, ...) resolve at run time or fall back. Also stages
# the Wine9x DirectDraw/Direct3D 1-7 runtime app-locally: NT4's opengl32
# does not import ddraw, so winedd.dll can be loaded as ddraw.dll beside the
# test without the Wine9x switcher.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${NVX_NT4_TEST_OUT:-$ROOT/vm/test_outputs/nt4}"
NT4_3D="${NVX_NT4_3D_DIR:-$ROOT/dist_nt4_3d}"
WINE9X="${NVX_NT4_WINE9X_DIR:-$ROOT/vm/wined3d_nt4/x86}"
mkdir -p "$OUT"

CC="${NT4_CC:-i686-w64-mingw32-gcc}"
OBJDUMP="${NT4_OBJDUMP:-i686-w64-mingw32-objdump}"
COMPAT="$OUT/nvx_nt4_user_compat.o"
"$CC" -O2 -c "$ROOT/src_nt4/nvx_nt4_user_compat.c" -o "$COMPAT"
COMMON=(
    -O2 -static-libgcc -Wno-cast-function-type
    -D_WIN32_WINNT=0x0400 -DWINVER=0x0400
    -DNVX_WIN98_TEST_BUILD=1
    -Wl,--major-subsystem-version,4 -Wl,--minor-subsystem-version,0
    -Wl,--major-os-version,4 -Wl,--minor-os-version,0
)

"$CC" "${COMMON[@]}" -mwindows -DNVX_WIN98_GL_FRAMES=30 \
    "$ROOT/test/test_gpu_accel.c" "$COMPAT" -lopengl32 -lgdi32 -luser32 \
    -o "$OUT/antigravity.exe"
"$CC" -x c "${COMMON[@]}" -mwindows -I"$ROOT/src_driver" \
    "$ROOT/test/3d_tests/glxgears_main.cpp" -x none "$COMPAT" \
    -lopengl32 -lgdi32 -luser32 -o "$OUT/wglgears.exe"
"$CC" "${COMMON[@]}" -mwindows "$ROOT/test/win98/runner.c" "$COMPAT" \
    -ladvapi32 -o "$OUT/runner.exe"
"$CC" "${COMMON[@]}" -mwindows "$ROOT/test/win98/legacy_ddraw.c" "$COMPAT" \
    -lddraw -ldxguid -lgdi32 -luser32 -lole32 -o "$OUT/legacy_ddraw.exe"
if [[ ! -s "$NT4_3D/d3d9.dll" ]]; then
    echo "Missing $NT4_3D/d3d9.dll; run NVX_NINE_NT4=1 build/build_d3d9_nine.sh" >&2
    exit 1
fi
"$CC" "${COMMON[@]}" -mwindows "$ROOT/test/win98/nine_d3d9.c" "$COMPAT" \
    -L"$NT4_3D" -ld3d9 -lgdi32 -luser32 -o "$OUT/nine_d3d9.exe"

if [[ -z "${NVX_NT4_WINE9X_DIR:-}" && ( ! -s "$WINE9X/winedd.dll" || ! -s "$WINE9X/wined3d.dll" ) ]]; then
    "$ROOT/build/build_wine.sh" --os nt4 --arch x86
fi
for dll in winedd wined3d; do
    [[ -s "$WINE9X/$dll.dll" ]] || {
        echo "Missing $WINE9X/$dll.dll; run build/build_wine.sh --os nt4 --arch x86" >&2
        exit 1
    }
done
cp "$WINE9X/winedd.dll" "$OUT/ddraw.dll"
cp "$WINE9X/wined3d.dll" "$OUT/wined3d.dll"

for binary in "$OUT"/antigravity.exe "$OUT"/wglgears.exe "$OUT"/runner.exe \
              "$OUT"/legacy_ddraw.exe "$OUT"/nine_d3d9.exe; do
    info="$("$OBJDUMP" -p "$binary")"
    if ! grep -q $'MajorSubsystemVersion\t4' <<<"$info" ||
       ! grep -q $'MinorSubsystemVersion\t0' <<<"$info"; then
        echo "Error: $binary is not marked subsystem 4.0" >&2
        exit 1
    fi
    if "$OBJDUMP" -d "$binary" | grep -q '%xmm'; then
        echo "Error: $binary contains SSE code (NT4 does not enable SSE)" >&2
        exit 1
    fi
    echo "Built: $binary"
done
