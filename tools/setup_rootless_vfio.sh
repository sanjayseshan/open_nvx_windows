#!/usr/bin/env bash
set -euo pipefail

RULES_FILE="/etc/udev/rules.d/70-nvx-rootless-vfio.rules"
LIMITS_FILE="/etc/security/limits.d/90-nvx-vfio.conf"

usage() {
    echo "Usage: sudo $0 [user]" >&2
    echo "Grant a user KVM/VFIO access and configure an unlimited memlock limit." >&2
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
    usage
    exit 0
fi
if [[ $# -gt 1 ]]; then
    usage
    exit 2
fi
if [[ "$EUID" -ne 0 ]]; then
    echo "Error: run this setup script with sudo." >&2
    exit 1
fi

TARGET_USER="${1:-${SUDO_USER:-}}"
if [[ -z "$TARGET_USER" || "$TARGET_USER" == root ]]; then
    echo "Error: specify a non-root login user (for example: sudo $0 \$USER)." >&2
    exit 2
fi
if ! id "$TARGET_USER" >/dev/null 2>&1; then
    echo "Error: user '$TARGET_USER' does not exist." >&2
    exit 1
fi

if ! getent group kvm >/dev/null; then
    groupadd --system kvm
fi
usermod -aG kvm "$TARGET_USER"

install -d -m 0755 /etc/udev/rules.d /etc/security/limits.d
cat >"$RULES_FILE" <<'EOF'
# NVX rootless QEMU/VFIO testing: membership in kvm grants device access.
KERNEL=="kvm", GROUP="kvm", MODE="0660"
SUBSYSTEM=="vfio", GROUP="kvm", MODE="0660"
EOF
chmod 0644 "$RULES_FILE"

cat >"$LIMITS_FILE" <<'EOF'
# VFIO pins guest RAM; QEMU needs a memlock allowance at least as large as VM RAM.
@kvm soft memlock unlimited
@kvm hard memlock unlimited
EOF
chmod 0644 "$LIMITS_FILE"

if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules
    udevadm trigger --action=change --sysname-match=kvm 2>/dev/null || true
    udevadm trigger --action=change --subsystem-match=vfio 2>/dev/null || true
fi

# Apply the same restricted group permissions immediately; udev maintains them
# for devices created later. The kvm group may access every VFIO group node.
if [[ -e /dev/kvm ]]; then
    chgrp kvm /dev/kvm
    chmod 0660 /dev/kvm
fi
shopt -s nullglob
for device in /dev/vfio/vfio /dev/vfio/[0-9]*; do
    [[ -e "$device" ]] || continue
    chgrp kvm "$device"
    chmod 0660 "$device"
done

echo "Rootless VFIO access configured for '$TARGET_USER'."
echo "Log out and back in before launching QEMU as that user."
echo "Then verify: id; ulimit -Sl; test -r /dev/kvm -a -w /dev/kvm"
echo "See ROOTLESS_TESTING.md for VFIO binding and troubleshooting."
