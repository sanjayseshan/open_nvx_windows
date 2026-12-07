#!/bin/bash
# Launch Windows XP x64 VM for testing RTX 3070 XDDM Driver
# Attach nvx_driver_full.iso as secondary CD-ROM (ide1-cd1)

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

qemu-system-x86_64 \
    -enable-kvm \
    -cpu host \
    -smp 2 \
    -m 2048 \
    -vga cirrus \
-boot order=d,menu=on   \
    -drive file=/mnt/files/en_win_xp_pro_x64_with_sp2_vl_x13-41611.iso,media=cdrom,if=ide,index=1 \
    -drive file=winxp_x64_new.qcow2,format=qcow2,media=disk,if=ide,index=0 \
    -boot c \
    -serial stdio \
    -qmp unix:/tmp/qmp-sock,server,nowait
