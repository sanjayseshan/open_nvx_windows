#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA9X="$ROOT/submodules/mesa9x"
WINE9X="$ROOT/submodules/wine9x"
OUT="$ROOT/dist_win98/nine"

echo "==> Build Mesa Gallium Nine frontend (x86)"
NVX_NINE_WIN98=1 NVX_NINE_OUTPUT_DIR="$OUT" "$ROOT/build/build_d3d9_nine.sh"
echo "==> Build Wine9x Win98 switcher/runtime in a disposable source tree"
NVX_WINE9X_TARGET=win98 "$ROOT/build/build_wine9x_xp.sh"

mkdir -p "$OUT"

# Audit the DLLs on the Microsoft-runtime D3D9 -> Wine9x -> Gallium Nine path.
# winedd.dll is a separate DirectDraw component and is not loaded by this D3D9
# chain; it has its own Win9x compatibility surface.
for dll in d3d9.dll wined9.dll wined3d.dll mesa99.dll; do
    python3 "$ROOT/tools/audit_pe_imports.py" i686 "$OUT/$dll" win98
done

for dll in "$OUT"/*.dll; do
    file "$dll" | grep -q 'PE32 executable.*Intel 80386' || {
        echo "Not an x86 PE DLL: $dll" >&2; exit 1;
    }
done
MESA_EXPORTS="$(i686-w64-mingw32-objdump -p "$OUT/mesa99.dll")"
SWITCHER_EXPORTS="$(i686-w64-mingw32-objdump -p "$OUT/d3d9.dll")"
[[ "$MESA_EXPORTS" == *Direct3DCreate9* ]]
[[ "$SWITCHER_EXPORTS" == *Direct3DCreate9* ]]

cat > "$OUT/README.txt" <<'EOF'
Optional Direct3D 9 runtime for Windows 98 SE

This is a build bundle, not yet validated on the Win98 guest.

  d3d9.dll     Wine9x D3D9 switcher for Win98
  mesa99.dll   Mesa Gallium Nine D3D9 frontend
  wined3d.dll  Wine9x shared D3D implementation
  wined9.dll   Wine9x D3D9 compatibility backend

For a controlled test, back up the existing Windows\\System\\d3d9.dll as
msd3d9.dll, install these DLLs in Windows\\System, and set the test program's
executable name under HKLM\\Software\\D9Switcher to the string "nineforce".
The Wine9x switcher README documents per-application routing. Restore the
backup to undo the test. Runtime compatibility and accelerated D3D9 are not
confirmed until a Win98 D3D9 application completes a test with GPU submissions.
EOF

{
    printf 'Mesa Nine: '
    git -C "$MESA9X" rev-parse HEAD
    printf 'Wine9x: '
    git -C "$WINE9X" rev-parse HEAD
    printf 'Wine9x pthread9x: '
    git -C "$WINE9X/pthread9x" rev-parse HEAD
    sha256sum "$OUT"/*.dll
} > "$OUT/build-manifest.txt"

echo "==> Win98 Nine bundle staged at $OUT"
ls -lh "$OUT"
