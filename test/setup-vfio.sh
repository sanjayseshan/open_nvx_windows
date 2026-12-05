#!/usr/bin/env bash
set -euo pipefail

VFIO_CONF="/etc/modprobe.d/vfio.conf"
MODULES_FILE="/etc/modules"
NVX_GPU_PCI_ID="${NVX_GPU_PCI_ID:-10de:2488}"
NVX_GPU_AUDIO_PCI_ID="${NVX_GPU_AUDIO_PCI_ID-10de:228b}"
NVX_GPU_BDF="${NVX_GPU_BDF:-0000:01:00.0}"
NVX_GPU_AUDIO_BDF="${NVX_GPU_AUDIO_BDF-0000:01:00.1}"

if ! [[ "$NVX_GPU_PCI_ID" =~ ^[[:xdigit:]]{4}:[[:xdigit:]]{4}$ ]] ||
   { [ -n "$NVX_GPU_AUDIO_PCI_ID" ] &&
     ! [[ "$NVX_GPU_AUDIO_PCI_ID" =~ ^[[:xdigit:]]{4}:[[:xdigit:]]{4}$ ]]; }; then
    echo "Error: GPU PCI IDs must use vendor:device format, e.g. 10de:2484." >&2
    exit 1
fi

require_root() {
    if [ "$EUID" -ne 0 ]; then
        echo "Error: This action must be run as root (use sudo)." >&2
        exit 1
    fi
}

enable_vfio() {
    echo "=== [1/4] Configuring early boot VFIO for selected NVIDIA PCI IDs ==="
    NVX_VFIO_IDS="$NVX_GPU_PCI_ID"
    if [ -n "$NVX_GPU_AUDIO_PCI_ID" ]; then
        NVX_VFIO_IDS+=",$NVX_GPU_AUDIO_PCI_ID"
    fi
    cat <<EOF > "$VFIO_CONF"
# Selected NVIDIA GPU and optional audio PCI function
options vfio-pci ids=${NVX_VFIO_IDS}
softdep nvidia pre: vfio-pci
softdep nouveau pre: vfio-pci
softdep snd_hda_intel pre: vfio-pci
EOF
    echo "Wrote $VFIO_CONF"

    echo "=== [2/4] Ensuring vfio modules load on boot ==="
    for mod in vfio vfio_iommu_type1 vfio_pci; do
        if ! grep -q "^${mod}$" "$MODULES_FILE" 2>/dev/null; then
            echo "$mod" >> "$MODULES_FILE"
            echo "Added $mod to $MODULES_FILE"
        fi
    done

    echo "=== [3/4] Updating initramfs ==="
    update-initramfs -u

    echo "=== [4/4] Done! ==="
    echo "PCI IDs ${NVX_VFIO_IDS} are configured to bind directly to VFIO at boot."
    echo ""
    read -rp "Do you want to reboot now to apply? [Y/n]: " resp
    if [[ ! "$resp" =~ ^[Nn]$ ]]; then
        echo "Rebooting..."
        reboot
    else
        echo "Please reboot manually when ready ('sudo reboot')."
    fi
}

disable_vfio() {
    echo "=== [1/3] Removing early boot VFIO configuration ==="
    rm -f "$VFIO_CONF"
    sed -i '/^vfio/d' "$MODULES_FILE" 2>/dev/null || true

    echo "=== [2/3] Updating initramfs ==="
    update-initramfs -u

    echo "=== [3/3] Done! ==="
    echo "VFIO early boot disabled. The selected GPU will use its normal host driver on next boot."
    echo ""
    read -rp "Do you want to reboot now to apply? [Y/n]: " resp
    if [[ ! "$resp" =~ ^[Nn]$ ]]; then
        echo "Rebooting..."
        reboot
    else
        echo "Please reboot manually when ready ('sudo reboot')."
    fi
}

status_vfio() {
    echo "=== Current GPU Binding Status ==="
    echo -n "GPU ($NVX_GPU_BDF): "
    lspci -nnk -s "$NVX_GPU_BDF" | grep "Kernel driver in use" || echo "None"
    if [ -n "$NVX_GPU_AUDIO_BDF" ]; then
        echo -n "GPU audio ($NVX_GPU_AUDIO_BDF): "
        lspci -nnk -s "$NVX_GPU_AUDIO_BDF" | grep "Kernel driver in use" || echo "None"
    fi
    echo -n "AMD iGPU (0d:00.0): "
    lspci -nnk -s 0d:00.0 | grep "Kernel driver in use" || echo "None"
    echo ""
    echo -n "VFIO Early Boot Config: "
    if [ -f "$VFIO_CONF" ]; then
        echo "ENABLED ($VFIO_CONF present)"
    else
        echo "DISABLED"
    fi
    echo -n "VFIO Group: "
    ls -l /dev/vfio/ 2>/dev/null | grep -v total || echo "No active VFIO groups"
}

case "${1:-}" in
    enable)
        require_root
        enable_vfio
        ;;
    disable)
        require_root
        disable_vfio
        ;;
    status)
        status_vfio
        ;;
    *)
        echo "Usage: sudo $0 {enable|disable|status}"
        echo "Set NVX_GPU_PCI_ID and optional NVX_GPU_AUDIO_PCI_ID for another GPU."
        exit 1
        ;;
esac

