#!/usr/bin/env bash
# Build and audit the Zink-on-NVK preview for every supported OS/arch, then stage it in
# build/cache/zink_preview/<os>/. Runs the (in-place, submodule-patching) Mesa builds strictly one
# after another: never overlap them or other repo builds. Needs the rust9x toolchain
# (build/build_rust9x_gnu_std.sh) and the host tools listed in docs/NVK_ZINK_PORT.md.
#
#   OS dir        NVK DLL (nvx_nvk.dll)   WDDM UMD (nvx_umd*_zink.dll)   GL ICD (Zink-enabled)
#   vista7-x64    nvk x64                 nvx_umd64_zink.dll             -
#   vista7-x86    nvk x86                 nvx_umd32_zink.dll (also WoW64)-
#   xp-x64        nvk x64                 -                              nvxogl64.dll
#   xp-x86        nvk x86                 -                              nvxogl32.dll
#   nt4           nvk x86-9x              -                              nvxogl32.dll (NT4 build)
#   win98         nvk x86-9x              -                              nvxogl32.dll (Win98 DIOC build)
# Not covered: Nine (mesa99.dll, XP/NT4/98 D3D9) stays on nvc0; NT 3.1 has no 3D; Win2000 uses the XP x86 files.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
O=build/cache/zink_preview; AUD=tools/audit_pe_imports.py
NVK() { echo "build/cache/nvk-win-$1/build/src/nouveau/vulkan/libvulkan_nouveau.dll"; }
for a in x64 x86 x86-9x; do build/build_nvk_win.sh "$a" >/dev/null; done
JOBS="${JOBS:-8}" make -C src_wddm build/nvx_umd64_zink.dll build/nvx_umd32_zink.dll >/dev/null
run_icd() { # arch variant [env...]
    local arch="$1"; shift
    env NVX_MESA_ZINK=1 NVX_MESA_ARCH="$arch" JOBS="${JOBS:-8}" "$@" build/build_mesa_xp64.sh >/dev/null
}
run_icd x64
run_icd x86
run_icd x86 NVX_MESA_NT4=1 NVX_MESA_NT4_OUT="$ROOT/build/cache/zink_icd/nt4"
run_icd x86 NVX_MESA_TRANSPORT=win98
rm -rf "$O"; mkdir -p "$O"/{vista7-x64,vista7-x86,xp-x64,xp-x86,nt4,win98}
cp "$(NVK x64)" "$O/vista7-x64/nvx_nvk.dll"; cp src_wddm/build/nvx_umd64_zink.dll "$O/vista7-x64/"
cp "$(NVK x86)" "$O/vista7-x86/nvx_nvk.dll"; cp src_wddm/build/nvx_umd32_zink.dll "$O/vista7-x86/"
cp "$(NVK x64)" "$O/xp-x64/nvx_nvk.dll";     cp build/cache/zink_icd/x64/nvxogl64.dll "$O/xp-x64/"
cp "$(NVK x86)" "$O/xp-x86/nvx_nvk.dll";     cp build/cache/zink_icd/x86/nvxogl32.dll "$O/xp-x86/"
cp "$(NVK x86-9x)" "$O/nt4/nvx_nvk.dll";     cp build/cache/zink_icd/nt4/nvxogl32.dll "$O/nt4/"
cp "$(NVK x86-9x)" "$O/win98/nvx_nvk.dll";   cp build/cache/zink_icd/win98/nvxogl32.dll "$O/win98/"
fail=0
aud() { "$AUD" "$@" || fail=1; }
aud x86_64 "$O/vista7-x64/nvx_nvk.dll" xp; aud x86_64 "$O/xp-x64/nvx_nvk.dll" xp; aud x86_64 "$O/xp-x64/nvxogl64.dll" xp
aud i686 "$O/vista7-x86/nvx_nvk.dll" xp; aud i686 "$O/xp-x86/nvx_nvk.dll" xp; aud i686 "$O/xp-x86/nvxogl32.dll" xp
aud i686 "$O/nt4/nvx_nvk.dll" nt4; aud i686 "$O/nt4/nvxogl32.dll" nt4
aud i686 "$O/win98/nvx_nvk.dll" win98; aud i686 "$O/win98/nvxogl32.dll" win98
exit $fail
