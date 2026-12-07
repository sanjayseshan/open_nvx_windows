#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR"

NVX_DRIVER_ISO="${NVX_DRIVER_ISO:-$ROOT_DIR/nvx_driver_full.iso}"
NVX_SERIAL_LOG="${NVX_SERIAL_LOG:-$ROOT_DIR/vm_serial.log}"
NVX_VM_MEMORY_MB="${NVX_VM_MEMORY_MB:-3072}"
NVX_VNC_ENABLE="${NVX_VNC_ENABLE:-0}"
NVX_VNC_PORT="${NVX_VNC_PORT:-5911}"
source "$SCRIPT_DIR/vfio_gpu_config.sh"

NVX_QEMU_NETWORK_ARGS=(-net none)
if [ "$NVX_VNC_ENABLE" = "1" ]; then
    if ! [[ "$NVX_VNC_PORT" =~ ^[0-9]+$ ]] ||
       [ "$NVX_VNC_PORT" -lt 1024 ] || [ "$NVX_VNC_PORT" -gt 65535 ]; then
        echo "Error: NVX_VNC_PORT must be a TCP port between 1024 and 65535." >&2
        exit 1
    fi
    NVX_QEMU_NETWORK_ARGS=(
        -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:${NVX_VNC_PORT}-:5900"
        -device rtl8139,netdev=net0,addr=03.0
    )
fi

NVX_QEMU_CDROM_ARGS=()
if [ -f "$NVX_DRIVER_ISO" ]; then
    NVX_QEMU_CDROM_ARGS=(-cdrom "$NVX_DRIVER_ISO")
    NVX_CDROM_STATUS="$NVX_DRIVER_ISO"
else
    NVX_CDROM_STATUS="not attached (optional)"
fi

if ! [[ "$NVX_VM_MEMORY_MB" =~ ^[0-9]+$ ]] || [ "$NVX_VM_MEMORY_MB" -lt 1024 ]; then
    echo "Error: NVX_VM_MEMORY_MB must be an integer of at least 1024." >&2
    exit 1
fi
NVX_MEMLOCK_KB="$(ulimit -Sl)"
if [ "$NVX_MEMLOCK_KB" != unlimited ]; then
    NVX_REQUIRED_MEMLOCK_KB=$((NVX_VM_MEMORY_MB * 1024 + 262144))
    if [ "$NVX_MEMLOCK_KB" -lt "$NVX_REQUIRED_MEMLOCK_KB" ]; then
        echo "Error: memlock limit ${NVX_MEMLOCK_KB}KB is too small for ${NVX_VM_MEMORY_MB}MB VFIO RAM." >&2
        echo "Use a smaller NVX_VM_MEMORY_MB or apply the memlock setup in ROOTLESS_TESTING.md." >&2
        exit 1
    fi
fi

if [ "$EUID" -eq 0 ]; then
    chmod 660 /dev/vfio/* 2>/dev/null || true
fi

LOGITECH_KBD="/dev/input/by-id/usb-Logitech_USB_Receiver-if02-event-kbd"
LOGITECH_MOUSE="/dev/input/by-id/usb-Logitech_USB_Receiver-if02-event-mouse"

shopt -s nullglob
VFIO_GROUP_NODES=(/dev/vfio/[0-9]*)
if [ "${#VFIO_GROUP_NODES[@]}" -eq 0 ]; then
    echo "Error: no VFIO IOMMU group node is available. See ROOTLESS_TESTING.md." >&2
    exit 1
fi
for dev in /dev/vfio/vfio "${VFIO_GROUP_NODES[@]}" "$LOGITECH_KBD" "$LOGITECH_MOUSE"; do
    if [ ! -r "$dev" ] || [ ! -w "$dev" ]; then
        echo "Error: $dev is not accessible to $(id -un). See ROOTLESS_TESTING.md." >&2
        exit 1
    fi
done

for _ in $(seq 1 50); do
    qemu-img info "$ROOT_DIR/winxp_x32.qcow2" >/dev/null 2>&1 && break
    sleep 0.1
done
if ! qemu-img info "$ROOT_DIR/winxp_x32.qcow2" >/dev/null 2>&1; then
    echo "Error: winxp_x32.qcow2 is still locked; refusing to start QEMU." >&2
    exit 1
fi

echo "=================================================================="
echo " Starting Windows XP x32 VM with configurable VFIO GPU             "
echo "=================================================================="
echo "GPU: $NVX_GPU_BDF${NVX_GPU_AUDIO_BDF:+ (audio $NVX_GPU_AUDIO_BDF)}"
echo "Driver CD: $NVX_CDROM_STATUS"
echo "Serial log: $NVX_SERIAL_LOG"
echo "Guest RAM: ${NVX_VM_MEMORY_MB} MB (memlock: ${NVX_MEMLOCK_KB} KB)"
echo "Input: Dedicated Logitech Keyboard & Mouse (PS/2 mapping)"
if [ "$NVX_VNC_ENABLE" = "1" ]; then
    echo "Guest TightVNC forwarded locally: 127.0.0.1:${NVX_VNC_PORT} -> guest TCP 5900"
fi
echo "------------------------------------------------------------------"

qemu-system-x86_64 \
    -enable-kvm \
    -m "$NVX_VM_MEMORY_MB" \
    -cpu host,migratable=off,host-cache-info=on,invtsc=on \
    -smp 4 \
    -no-hpet \
    -global kvm-apic.vapic=false \
    -rtc base=localtime,clock=host,driftfix=none \
    -global kvm-pit.lost_tick_policy=discard \
    -vga none \
    "${NVX_QEMU_NETWORK_ARGS[@]}" \
    "${NVX_QEMU_GPU_ARGS[@]}" \
    -drive file="$ROOT_DIR/winxp_x32.qcow2",format=qcow2,if=ide \
    "${NVX_QEMU_CDROM_ARGS[@]}" \
    -object input-linux,id=logitech_kbd,evdev="$LOGITECH_KBD",grab_all=on,repeat=on \
    -object input-linux,id=logitech_mouse,evdev="$LOGITECH_MOUSE" \
    -serial "file:$NVX_SERIAL_LOG" \
    -no-reboot \
    -monitor unix:/tmp/qemu-monitor.sock,server,nowait \
    -monitor stdio
