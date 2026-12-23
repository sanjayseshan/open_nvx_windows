#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${ROOT}/build/xp_nine_worker"
CC="${XP_WORKER_CC:-i686-w64-mingw32-gcc}"

mkdir -p "${OUT}"
"${CC}" \
  -std=gnu99 -Wall -Wextra -Werror -O2 -mwindows \
  -I"${ROOT}/src_driver" \
  "${ROOT}/src_disp/xddm_d3d9/xp_nine_worker.c" \
  -o "${OUT}/nvx9worker.exe" \
  -lgdi32 -luser32

printf 'Built experimental worker: %s\n' "${OUT}/nvx9worker.exe"
