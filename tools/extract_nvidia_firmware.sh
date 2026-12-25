#!/usr/bin/env bash
# Extract the GSP-RM firmware blobs that match the OpenRM release in the
# open-gpu-kernel-modules submodule from NVIDIA's Linux x86-64 runfile.
#
# Usage: tools/extract_nvidia_firmware.sh [VERSION]
#   VERSION defaults to the OpenRM release the driver is built from.
#   NVX_FETCH_RUNFILE=1 downloads a missing runfile from download.nvidia.com.
#   NVX_NVIDIA_RUNFILE=<path> overrides the runfile location.
#
# Each version pins the runfile SHA-256 and every extracted blob, so a changed
# download or a mismatched firmware/RM pair fails instead of being embedded.
#
# Family map (src/nvidia/arch/nvalloc/common/inc/nv-firmware.h):
#   gsp_tu10x.bin + ucodes_tu10x.bin: TU10x, TU11x, GA100
#   gsp_ga10x.bin + ucodes_ga10x.bin: GA10x, AD10x, GH100, GB10x, GB20x,
#                                     GB10y, GB20y, GR10x
# 535 has no ucodes_*.bin; from R570 on, GSP-RM loads its booter/FWSEC/
# scrubber ucodes from ucodes_*.bin and the kernel driver must pass it in.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="${1:-620.85.02}"

case "$VERSION" in
535.113.01)
    EXPECTED_RUNFILE=705ea3e47f31d49109f9d48e8057bcffaec0cfae70f62b7636a1d4e1d8cd4e78
    BLOBS=(gsp_tu10x.bin gsp_ga10x.bin)
    HASHES=(be2c3bb39cee2c4bd6680dce9eb75b26105c576e5aaf2c82f59d11a79f103749
            e30231ec0d317021770e16c81ae2c0553f728d0344248827582f78132c9447d4)
    ;;
620.85.02)
    EXPECTED_RUNFILE=71fb23fadfbfd219d6eab943fe1f8576605278ab88256bb4e4fdb2d34ef4a81e
    BLOBS=(gsp_tu10x.bin gsp_ga10x.bin ucodes_tu10x.bin ucodes_ga10x.bin)
    HASHES=(ee3b9fef8ecde17587c825d92cc12a9f920fa7f26a64df34ecd3f47cfa0c4f71
            2da65872affcb63ff5e72277e56aef1ccb879112c94c9dbade924690caf8e422
            a6446051dabda54b14bb96da08cfe6988fa35bf6b0b0442679da932818df421a
            2104976ffcb0104362fd0c2b7738bb1a5c5ad17e3903adcf05f1609906a92b64)
    ;;
*)
    echo "No pinned firmware hashes for NVIDIA $VERSION" >&2
    exit 1
    ;;
esac

RUNNAME="NVIDIA-Linux-x86_64-$VERSION-no-compat32.run"
RUNFILE="${NVX_NVIDIA_RUNFILE:-$ROOT/vendor/nvidia-$VERSION/$RUNNAME}"
if [[ ! -s "$RUNFILE" && "${NVX_FETCH_RUNFILE:-0}" == 1 ]]; then
    mkdir -p "$(dirname "$RUNFILE")"
    curl -fL --retry 3 -o "$RUNFILE.part" \
        "https://download.nvidia.com/XFree86/Linux-x86_64/$VERSION/$RUNNAME"
    mv "$RUNFILE.part" "$RUNFILE"
fi
[[ -s "$RUNFILE" ]] || {
    echo "Missing NVIDIA $VERSION runfile: $RUNFILE (set NVX_FETCH_RUNFILE=1 to download)" >&2
    exit 1
}
actual="$(sha256sum "$RUNFILE" | awk '{print $1}')"
[[ "$actual" == "$EXPECTED_RUNFILE" ]] || {
    echo "Unexpected NVIDIA $VERSION runfile SHA-256: $actual" >&2
    exit 1
}

OUT="${NVX_FIRMWARE_OUT:-$ROOT/dist_full}"
mkdir -p "$OUT"
# Skip extraction when every blob is already in place.
all_ok=1
for i in "${!BLOBS[@]}"; do
    f="$OUT/${BLOBS[$i]}"
    if [[ ! -s "$f" || "$(sha256sum "$f" | awk '{print $1}')" != "${HASHES[$i]}" ]]; then
        all_ok=0
        break
    fi
done
if (( all_ok )); then
    echo "NVIDIA $VERSION firmware already present and verified in $OUT"
    exit 0
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-nvidia-firmware.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
sh "$RUNFILE" --extract-only --target "$WORK/extracted" >/dev/null

for i in "${!BLOBS[@]}"; do
    src="$WORK/extracted/firmware/${BLOBS[$i]}"
    [[ -s "$src" ]] || { echo "Missing extracted firmware: ${BLOBS[$i]}" >&2; exit 1; }
    [[ "$(sha256sum "$src" | awk '{print $1}')" == "${HASHES[$i]}" ]] || {
        echo "Unexpected ${BLOBS[$i]} contents" >&2; exit 1;
    }
    install -m 0644 "$src" "$OUT/${BLOBS[$i]}"
    echo "Extracted NVIDIA $VERSION ${BLOBS[$i]} into $OUT"
done
