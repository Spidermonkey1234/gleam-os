#!/usr/bin/env bash
set -euo pipefail

# gleam-boot-apply.sh — Safely updates GRUB default entry & timeout via drop-in
export PATH="/usr/sbin:/sbin:/usr/bin:/bin:${PATH:-}"

if (( EUID != 0 )); then
    echo "Must be run as root (via pkexec)." >&2
    exit 1
fi

ENTRY="${1:-0}"
TIMEOUT="${2:-3}"

# Sanitize timeout to base-10 integer 0..30 (prevents octal parsing errors like 08/09)
if ! [[ "$TIMEOUT" =~ ^[0-9]+$ ]]; then
    TIMEOUT=3
else
    TIMEOUT=$((10#$TIMEOUT))
    if (( TIMEOUT > 30 )); then
        TIMEOUT=30
    fi
fi

# Strip control characters and newlines; single-quote safely to prevent shell injection in update-grub
ENTRY=$(printf '%s' "$ENTRY" | tr -d '\000-\037\177')
[[ -n "$ENTRY" ]] || ENTRY="0"
SAFE_ENTRY=${ENTRY//\'/\'\\\'\'}

mkdir -p /etc/default/grub.d
cat > /etc/default/grub.d/98-gleam-boot.cfg <<EOF
# Managed by GleamOS Boot Order Manager (gleam-boot)
GRUB_DEFAULT='${SAFE_ENTRY}'
GRUB_TIMEOUT=${TIMEOUT}
GRUB_TIMEOUT_STYLE=menu
EOF
chmod 0644 /etc/default/grub.d/98-gleam-boot.cfg

if command -v update-grub >/dev/null 2>&1; then
    update-grub
fi
