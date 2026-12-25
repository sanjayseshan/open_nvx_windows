#!/usr/bin/env bash
# Compatibility wrapper: the Mesa ICD build is build/build_mesa.sh, which reads
# the same environment (NVX_MESA_ARCH, NVX_MESA_TRANSPORT=win98, NVX_MESA_NT4=1,
# NVX_MESA_ZINK, NVX_MESA_PROFILE, NVX_MESA_NT4_OUT, ...). Default arch: x64.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
exec "$ROOT/build/build_mesa.sh" "$@"
