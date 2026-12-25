#!/usr/bin/env bash
# Compatibility wrapper: upstream-flavor (configure) WineD3D for XP.
# NVX_WINE_ARCHES selects x64 (default) and/or x86; see build/build_wine.sh.
set -euo pipefail
NVX_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
for nvx_arch in ${NVX_WINE_ARCHES:-x64}; do
    case "$nvx_arch" in
        x64|x86) ;;
        *) echo "Unsupported Wine architecture: $nvx_arch" >&2; exit 1 ;;
    esac
    "$NVX_ROOT/build/build_wine.sh" --os xp --arch "$nvx_arch" --flavor upstream
done
