#!/usr/bin/env bash
# Shared VFIO passthrough selection for XP and Win98 test VMs.

NVX_GPU_BDF="${NVX_GPU_BDF:-0000:01:00.0}"
NVX_GPU_AUDIO_BDF="${NVX_GPU_AUDIO_BDF-0000:01:00.1}"

nvx_validate_bdf() {
    [[ "$1" =~ ^[0-9a-fA-F]{4}:[0-9a-fA-F]{2}:[0-9a-fA-F]{2}\.[0-7]$ ]]
}

if ! nvx_validate_bdf "$NVX_GPU_BDF"; then
    echo "Error: NVX_GPU_BDF must be a PCI BDF such as 0000:01:00.0." >&2
    exit 1
fi
NVX_GPU_SYSFS="/sys/bus/pci/devices/$NVX_GPU_BDF"
if [ ! -e "$NVX_GPU_SYSFS/driver" ] ||
   [ "$(basename "$(readlink -f "$NVX_GPU_SYSFS/driver")")" != vfio-pci ]; then
    echo "Error: $NVX_GPU_BDF is not bound to vfio-pci." >&2
    exit 1
fi
NVX_GPU_GROUP="$(basename "$(readlink -f "$NVX_GPU_SYSFS/iommu_group")")"
if [ -z "$NVX_GPU_GROUP" ] || [ ! -r "/dev/vfio/$NVX_GPU_GROUP" ] ||
   [ ! -w "/dev/vfio/$NVX_GPU_GROUP" ]; then
    echo "Error: VFIO group $NVX_GPU_GROUP for $NVX_GPU_BDF is unavailable." >&2
    exit 1
fi

NVX_QEMU_GPU_ARGS=(-device "vfio-pci,host=$NVX_GPU_BDF,multifunction=on,x-vga=on,addr=02.0")
if [ -n "$NVX_GPU_AUDIO_BDF" ]; then
    if ! nvx_validate_bdf "$NVX_GPU_AUDIO_BDF"; then
        echo "Error: NVX_GPU_AUDIO_BDF must be empty or a PCI BDF such as 0000:01:00.1." >&2
        exit 1
    fi
    NVX_GPU_AUDIO_SYSFS="/sys/bus/pci/devices/$NVX_GPU_AUDIO_BDF"
    if [ ! -e "$NVX_GPU_AUDIO_SYSFS/driver" ] ||
       [ "$(basename "$(readlink -f "$NVX_GPU_AUDIO_SYSFS/driver")")" != vfio-pci ]; then
        echo "Error: $NVX_GPU_AUDIO_BDF is not bound to vfio-pci." >&2
        exit 1
    fi
    NVX_AUDIO_GROUP="$(basename "$(readlink -f "$NVX_GPU_AUDIO_SYSFS/iommu_group")")"
    if [ "$NVX_AUDIO_GROUP" != "$NVX_GPU_GROUP" ]; then
        echo "Error: GPU and audio functions must be in the same VFIO group." >&2
        exit 1
    fi
    NVX_QEMU_GPU_ARGS+=(-device "vfio-pci,host=$NVX_GPU_AUDIO_BDF,addr=02.1")
fi
