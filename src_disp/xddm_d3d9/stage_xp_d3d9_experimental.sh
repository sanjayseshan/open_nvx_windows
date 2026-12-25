#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${1:-${ROOT}/build/xp_d3d9_experimental}"

# This directory is a generated bundle. Clear only files/directories owned by
# this staging script so a rerun cannot leave obsolete target aliases beside
# the current OS-specific payloads.
rm -rf "${OUT}/display" "${OUT}/probe" "${OUT}/miniport"
rm -f "${OUT}/README.txt" \
    "${OUT}/w2k_nine_build.log" \
    "${OUT}/worker/d3d9.dll" "${OUT}/worker/mesa99.dll" \
    "${OUT}/worker/nvx9worker.exe" \
    "${OUT}/worker/run_xp_nine_worker.cmd"
mkdir -p "${OUT}/worker"
NVX_NINE_WINNT=0x0500 \
NVX_NINE_OUTPUT_DIR="${OUT}/worker" \
    "${ROOT}/build/build_d3d9_nine.sh"
"${ROOT}/src_disp/xddm_d3d9/build_xp_nine_worker.sh"
MINIPORT_OUT="${ROOT}/build/cache/xp-d3d9-video-heap"
NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
NVX_OPENRM_RELINK=1 NVX_OPENRM_KEEP_OUTPUT=1 \
NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=1 \
NVX_OPENRM_OUTPUT_DIR="${MINIPORT_OUT}" \
    "${ROOT}/src_driver/tools/compile_openrm_manifest.sh"
W2K_MINIPORT_OUT="${ROOT}/build/cache/w2k-d3d9-video-heap"
NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
NVX_OPENRM_RELINK=1 NVX_OPENRM_KEEP_OUTPUT=1 \
NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=1 NVX_SUBSYSTEM_VERSION=5.0 \
NVX_OPENRM_OUTPUT_DIR="${W2K_MINIPORT_OUT}" \
    "${ROOT}/src_driver/tools/compile_openrm_manifest.sh"
mkdir -p "${OUT}/miniport/win2000-x86" "${OUT}/miniport/xp-x86" \
    "${OUT}/miniport/xp-x64"
install -m 0644 "${W2K_MINIPORT_OUT}/nvxmp-openrm32.sys" \
    "${OUT}/miniport/win2000-x86/nvxmp.sys"
install -m 0644 "${MINIPORT_OUT}/nvxmp-openrm32.sys" \
    "${OUT}/miniport/xp-x86/nvxmp.sys"
install -m 0644 "${MINIPORT_OUT}/nvxmp-openrm.sys" \
    "${OUT}/miniport/xp-x64/nvxmp.sys"
make -C "${ROOT}/src_disp" clean
cleanup_display_build() {
    make -C "${ROOT}/src_disp" clean >/dev/null
    make -C "${ROOT}/src_disp" nvxdisp.dll nvxdisp32.dll >/dev/null
}
trap cleanup_display_build EXIT
NVX_DISP_SERIAL_DIAGNOSTIC=1 make -C "${ROOT}/src_disp" \
    NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1 \
    XP32_WINNT=0x0501 XP32_SUBSYSTEM=5.1 nvxdisp.dll nvxdisp32.dll

mkdir -p "${OUT}/display/win2000-x86" "${OUT}/display/xp-x86" \
    "${OUT}/display/xp-x64" "${OUT}/worker" "${OUT}/probe/win2000-x86" \
    "${OUT}/probe/xp-x86" "${OUT}/probe/xp-x64"
install -m 0644 "${ROOT}/src_disp/nvxdisp32.dll" \
    "${OUT}/display/xp-x86/nvxdisp.dll"
install -m 0644 "${ROOT}/src_disp/nvxdisp.dll" \
    "${OUT}/display/xp-x64/nvxdisp.dll"
install -m 0644 "${ROOT}/build/xp_nine_worker/nvx9worker.exe" \
    "${OUT}/worker/nvx9worker.exe"
install -m 0644 "${ROOT}/src_disp/xddm_d3d9/XP_EXPERIMENTAL_README.txt" \
    "${OUT}/README.txt"
install -m 0644 "${ROOT}/src_disp/xddm_d3d9/run_xp_nine_worker.cmd" \
    "${OUT}/worker/run_xp_nine_worker.cmd"
make -C "${ROOT}/src_disp" clean
NVX_DISP_SERIAL_DIAGNOSTIC=1 make -C "${ROOT}/src_disp" \
    NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1 \
    XP32_WINNT=0x0500 XP32_SUBSYSTEM=5.0 nvxdisp32.dll
install -m 0644 "${ROOT}/src_disp/nvxdisp32.dll" \
    "${OUT}/display/win2000-x86/nvxdisp.dll"

for target in win2000-x86 xp-x86 xp-x64; do
    case "${target}" in
    win2000-x86)
        cc=i686-w64-mingw32-gcc; winnt=0x0500; minor=0; arch=i686 ;;
    xp-x86)
        cc=i686-w64-mingw32-gcc; winnt=0x0501; minor=1; arch=i686 ;;
    xp-x64)
        cc=x86_64-w64-mingw32-gcc; winnt=0x0502; minor=2; arch=x86_64 ;;
    esac
    "${cc}" -O2 -static-libgcc -mwindows -D_WIN32_WINNT="${winnt}" \
        -DNVX_XDDM_D3D9_HAL_PROBE=1 \
        -Wl,--major-subsystem-version=5 \
        -Wl,--minor-subsystem-version="${minor}" \
        "${ROOT}/test/win98/nine_d3d9.c" -ld3d9 -lddraw -lgdi32 -luser32 \
        -o "${OUT}/probe/${target}/halprobe.exe"
    if [[ "${target}" == win2000-x86 ]]; then
        floor=win2000
    else
        floor=xp
    fi
    python3 "${ROOT}/tools/audit_pe_imports.py" "${arch}" \
        "${OUT}/probe/${target}/halprobe.exe" "${floor}"
done

python3 "${ROOT}/tools/audit_pe_imports.py" i686 \
    "${OUT}/miniport/win2000-x86/nvxmp.sys" win2000
python3 "${ROOT}/tools/audit_pe_imports.py" i686 \
    "${OUT}/miniport/xp-x86/nvxmp.sys" xp
python3 "${ROOT}/tools/audit_pe_imports.py" x86_64 \
    "${OUT}/miniport/xp-x64/nvxmp.sys" xp

for dll in d3d9.dll mesa99.dll nvx9worker.exe; do
    python3 "${ROOT}/tools/audit_pe_imports.py" i686 \
        "${OUT}/worker/${dll}" win2000
done

echo "Staged experimental Windows 2000/XP D3D9 files: ${OUT}"
