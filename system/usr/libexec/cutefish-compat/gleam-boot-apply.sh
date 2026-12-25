#!/usr/bin/env bash
set -euo pipefail

# gleam-boot-apply.sh — Safely updates GRUB default entry & timeout via drop-in
ENTRY="${1:-0}"
TIMEOUT="${2:-3}"

# Sanitize timeout to integer 0..30
if ! [[ "$TIMEOUT" =~ ^[0-9]+$ ]] || (( TIMEOUT > 30 )); then
    TIMEOUT=3
fi

# Strip any quotes/newlines from ENTRY
ENTRY=$(printf '%s' "$ENTRY" | tr -d '\r\n"')

mkdir -p /etc/default/grub.d
cat > /etc/default/grub.d/98-gleam-boot.cfg <<EOF
# Managed by GleamOS Boot Order Manager (gleam-boot)
GRUB_DEFAULT="${ENTRY}"
GRUB_TIMEOUT=${TIMEOUT}
GRUB_TIMEOUT_STYLE=menu
EOF
chmod 0644 /etc/default/grub.d/98-gleam-boot.cfg

if command -v update-grub >/dev/null 2>&1; then
    update-grub
fi
