#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
OUT_DIR=${NVX_WIN98_D3D9_OUT:-"$ROOT_DIR/build/cache/nvx-win98-d3d9"}
OUT="$OUT_DIR/nvxdd9.dll"
TRACE_DEFINE=
if [ "${NVX_WIN98_D3D9_TRACE:-0}" = 1 ]; then
    TRACE_DEFINE=-DNVX_WIN98_D3D9_TRACE=1
fi

mkdir -p "$OUT_DIR"
i686-w64-mingw32-gcc \
    -O2 -march=i486 -Wall -Wextra -Werror -Wno-cast-function-type \
    -fno-asynchronous-unwind-tables -fno-builtin -m32 -shared -nostdlib \
    $TRACE_DEFINE \
    -I"$ROOT_DIR/src_win98/winvbe_drv" \
    -Wl,-e,_DllMain@12 -Wl,--kill-at -Wl,--image-base,0xB00C0000 \
    -Wl,--file-alignment,0x1000 -Wl,--disable-dynamicbase -Wl,--disable-nxcompat \
    -o "$OUT" "$SCRIPT_DIR/nvx_dd9.c" "$SCRIPT_DIR/nvx_mesa9_bridge.c" \
    -lkernel32 -lgcc
python3 "$ROOT_DIR/src_win98/tools/peshared.py" "$OUT"
file "$OUT"
i686-w64-mingw32-objdump -p "$OUT" | rg 'DriverInit|DllMain|Direct3DCreate9' >/dev/null
python3 "$ROOT_DIR/tools/audit_pe_imports.py" i686 "$OUT" win98
