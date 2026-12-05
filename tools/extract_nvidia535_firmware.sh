#!/usr/bin/env bash
# Extract the exact GSP blobs used by NVIDIA Linux x86-64 535.113.01.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNFILE="${NVX_NVIDIA_535_RUNFILE:-$ROOT/vendor/nvidia-535.113.01/NVIDIA-Linux-x86_64-535.113.01-no-compat32.run}"
EXPECTED_RUNFILE=705ea3e47f31d49109f9d48e8057bcffaec0cfae70f62b7636a1d4e1d8cd4e78
EXPECTED_TU10X=be2c3bb39cee2c4bd6680dce9eb75b26105c576e5aaf2c82f59d11a79f103749
EXPECTED_GA10X=e30231ec0d317021770e16c81ae2c0553f728d0344248827582f78132c9447d4

[[ -s "$RUNFILE" ]] || { echo "Missing NVIDIA 535.113.01 runfile: $RUNFILE" >&2; exit 1; }
actual="$(sha256sum "$RUNFILE" | awk '{print $1}')"
[[ "$actual" == "$EXPECTED_RUNFILE" ]] || {
    echo "Unexpected NVIDIA 535 runfile SHA-256: $actual" >&2
    exit 1
}

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nvx-nvidia535-firmware.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
sh "$RUNFILE" --extract-only --target "$WORK/extracted" >/dev/null

TU10X="$WORK/extracted/firmware/gsp_tu10x.bin"
GA10X="$WORK/extracted/firmware/gsp_ga10x.bin"
for firmware in "$TU10X" "$GA10X"; do
    [[ -s "$firmware" ]] || { echo "Missing extracted GSP firmware: $firmware" >&2; exit 1; }
done
[[ "$(sha256sum "$TU10X" | awk '{print $1}')" == "$EXPECTED_TU10X" ]] || {
    echo "Unexpected gsp_tu10x.bin contents" >&2; exit 1;
}
[[ "$(sha256sum "$GA10X" | awk '{print $1}')" == "$EXPECTED_GA10X" ]] || {
    echo "Unexpected gsp_ga10x.bin contents" >&2; exit 1;
}
[[ "$(sha256sum "$ROOT/dist_full/gsp_ga10x.bin" | awk '{print $1}')" == "$EXPECTED_GA10X" ]] || {
    echo "Existing GA10x payload no longer matches NVIDIA 535 firmware" >&2; exit 1;
}

install -m 0644 "$TU10X" "$ROOT/dist_full/gsp_tu10x.bin"
echo "Extracted matching 535.113.01 Turing firmware into dist_full/gsp_tu10x.bin"
echo "Verified the GA10x payload hash against the NVIDIA 535 extraction"
