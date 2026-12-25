#!/bin/sh
set -eu

# The XP Win32 shim header is part of the forked Mesa (submodules/mesa,
# src/nvx/xp_include/nvx_win32_xp.h); nothing is patched at test time.
repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cc=${MINGW_CC:-x86_64-w64-mingw32-gcc}
wine=${WINE:-wine}
tmp_dir=$(mktemp -d "${TMPDIR:-/tmp}/nvx-mesa-xp-shim.XXXXXX")
trap 'rm -rf "$tmp_dir"' EXIT HUP INT TERM

"$cc" -static -O2 -o "$tmp_dir/mesa_xp_shim_smoke.exe" \
  "$repo_root/test/mesa_xp_shim_smoke.c"
WINEDEBUG=${WINEDEBUG:--all} "$wine" "$tmp_dir/mesa_xp_shim_smoke.exe"
