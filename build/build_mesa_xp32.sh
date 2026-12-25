#!/usr/bin/env bash
# Compatibility wrapper: XP x86 Mesa ICD via build/build_mesa.sh (environment
# as for build_mesa_xp64.sh; NVX_MESA_ARCH is forced to x86).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NVX_MESA_ARCH=x86 exec "$ROOT/build/build_mesa.sh" "$@"
