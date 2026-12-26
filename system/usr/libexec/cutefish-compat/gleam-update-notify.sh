#!/usr/bin/env bash
# Quiet daily background update check (runs via systemd timer, 0 MB idle)
set -euo pipefail

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

# Skip in Live ISO
if [[ -d /run/live/medium ]]; then
    exit 0
fi

OUT=$(/usr/bin/gleam-update check 2>/dev/null || true)
if [[ "$OUT" == UPDATE\|* ]]; then
    NEW_VER=$(printf '%s\n' "$OUT" | cut -d'|' -f3)
    STATE="${HOME}/.cache/gleam/last-notified-ver"
    mkdir -p "${HOME}/.cache/gleam"
    PREV=$(cat "$STATE" 2>/dev/null || echo "")
    if [[ -n "$NEW_VER" && "$NEW_VER" != "$PREV" ]]; then
        if command -v notify-send >/dev/null 2>&1 && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
            if notify-send --app-name="GleamOS" -- \
                "GleamOS ${NEW_VER} Available" \
                "Open Gleam Updater from Spotlight to update in 1 click (automatic rollback snapshot included)." 2>/dev/null; then
                printf '%s\n' "$NEW_VER" > "$STATE"
            fi
        fi
    fi
fi
