#!/usr/bin/env bash
# Compatibility wrapper: wine9x-flavor WineD3D runtime (x86).
# NVX_WINE9X_TARGET=xp (default, vm/wined3d_xp/x86) or win98 (build/cache/wine-win98-x86-out);
# see build/build_wine.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
case "${NVX_WINE9X_TARGET:-xp}" in
    xp|win98) ;;
    *) echo "NVX_WINE9X_TARGET must be xp or win98" >&2; exit 1 ;;
esac
exec "$ROOT/build/build_wine.sh" --os "${NVX_WINE9X_TARGET:-xp}" --arch x86
