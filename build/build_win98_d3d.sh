#!/usr/bin/env bash
# Windows 98 SE DirectDraw / Direct3D 6-9 runtime: the wine9x flavor of the
# Wine fork (switchers d3d9/d3d8/ddraw + wined3d/wined9/wined8/winedd), which
# renders through the NVX OpenGL ICD (Zink on NVK, nvc0 fallback). Replaces the
# former Gallium Nine bundle (build_win98_nine.sh) and the legacy DDraw bundle.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE="$ROOT/submodules/wine"
STAGE="$ROOT/build/cache/wine-win98-x86-out"
OUT="$ROOT/dist_win98"
DLLS=(d3d9.dll d3d8.dll ddraw.dll wined3d.dll wined9.dll wined8.dll winedd.dll)

"$ROOT/build/build_wine.sh" --os win98 --arch x86 --out "$STAGE"

mkdir -p "$OUT"
for dll in "${DLLS[@]}"; do
    [[ -s "$STAGE/$dll" ]] || { echo "missing $STAGE/$dll" >&2; exit 1; }
    file "$STAGE/$dll" | grep -q 'PE32 executable.*Intel 80386' || {
        echo "Not an x86 PE DLL: $STAGE/$dll" >&2; exit 1;
    }
    python3 "$ROOT/tools/audit_pe_imports.py" i686 "$STAGE/$dll" win98
    install -m 0644 "$STAGE/$dll" "$OUT/$dll"
done
for sw in d3d9 d3d8; do
    i686-w64-mingw32-objdump -p "$OUT/$sw.dll" | grep "Direct3DCreate${sw#d3d}" >/dev/null || {
        echo "$sw.dll does not export Direct3DCreate${sw#d3d}" >&2; exit 1;
    }
done

# DOS-mode registry import used by install.bat: OpenGL ICD + WineD3D routing.
printf 'REGEDIT4\r\n\r\n[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\OpenGLDrivers]\r\n"NVX"="nvxogl32.dll"\r\n\r\n[HKEY_LOCAL_MACHINE\\Software\\D9Switcher]\r\n"global"="wine"\r\n\r\n' \
    > "$OUT/NVX3D.REG"

{
    printf 'Wine (nvx/1.7.55, wine9x flavor): '
    git -C "$WINE" rev-parse HEAD
    (cd "$OUT" && sha256sum "${DLLS[@]}")
} > "$OUT/d3d-build-manifest.txt"
echo "==> Win98 WineD3D runtime staged in $OUT"
