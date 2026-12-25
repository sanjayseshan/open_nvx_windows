#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE="$ROOT/submodules/wine"
NINE="$ROOT/dist_win98/nine"
OUT="$ROOT/dist_win98/legacy"

"$ROOT/build/build_win98_nine.sh"
"$ROOT/build/build_win98_graphics_tests.sh"
# build_win98_nine.sh built the Wine9x Win98 runtime into dist_win98/nine.
mkdir -p "$OUT"
cp "$NINE/ddraw.dll" "$OUT/ddraw.dll"
cp "$NINE/winedd.dll" "$NINE/wined3d.dll" "$OUT/"
cp "$ROOT/vm/test_outputs/win98/legacy_ddraw.exe" "$OUT/"
cp "$ROOT/vm/test_outputs/win98/nine_d3d9.exe" "$OUT/"

for file in "$OUT"/*.dll "$OUT"/*.exe; do
    file "$file" | grep -q 'PE32 executable.*Intel 80386' || {
        echo "Not an x86 PE binary: $file" >&2; exit 1;
    }
done

cat > "$OUT/README.txt" <<'EOF'
Experimental Windows 98 DirectDraw / legacy Direct3D test bundle

ddraw.dll          Wine9x Win98 DDraw switcher (install as Windows\\System\\ddraw.dll)
winedd.dll         Wine9x DirectDraw / Direct3D 6-7 implementation
wined3d.dll        Wine9x shared renderer; uses the system OpenGL ICD
legacy_ddraw.exe   DDraw + D3D3 HAL triangle-submission and visible-blit test
nine_d3d9.exe      Gallium Nine D3D9 60-frame clear/draw/present triangle test

The test runner writes API results to COM1. A passing D3D3 triangle submission
proves that the Wine9x DDraw/Direct3D path reaches its renderer; GPU activity
must also be confirmed from NVX submission records in the host serial log.
Back up the existing system DDRAW.DLL as DDSYS.DLL before installing the
switcher. The switcher routes OpenGL's DDraw calls to the original system DLL
and application DDraw calls to WineD3D.
EOF

{
    printf 'Wine (nvx/1.7.55, wine9x flavor): '
    git -C "$WINE" rev-parse HEAD
    sha256sum "$OUT"/*.dll "$OUT"/*.exe
} > "$OUT/build-manifest.txt"
echo "Win98 legacy DDraw test bundle staged: $OUT"
ls -lh "$OUT"
