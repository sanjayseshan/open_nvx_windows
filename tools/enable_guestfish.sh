#!/usr/bin/env bash
set -euo pipefail

# Allow non-root libguestfs/supermin to read host kernel images on Ubuntu/Debian.
if [[ $EUID -ne 0 ]]; then
    echo "Run as root: sudo $0" >&2
    exit 1
fi

chmod 0644 /boot/vmlinuz-*
echo "Updated /boot/vmlinuz-* permissions to 0644 for guestfish/supermin."
