#!/usr/bin/env bash
# Quiet daily background update check (runs via systemd timer, 0 MB idle)
set -euo pipefail

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=${XDG_RUNTIME_DIR}/bus}"

# Skip in Live ISO
[[ -d /run/live/medium ]] && exit 0

OUT=$(/usr/bin/gleam-update check 2>/dev/null || true)
if [[ "$OUT" == UPDATE\|* ]]; then
    NEW_VER=$(echo "$OUT" | cut -d'|' -f3)
    STATE="${HOME}/.cache/gleam/last-notified-ver"
    mkdir -p "${HOME}/.cache/gleam"
    PREV=$(cat "$STATE" 2>/dev/null || echo "")
    if [[ "$NEW_VER" != "$PREV" ]]; then
        echo "$NEW_VER" > "$STATE"
        notify-send --app-name="GleamOS" \
            "GleamOS ${NEW_VER} Available" \
            "Open Gleam Updater from Spotlight to update in 1 click (automatic rollback snapshot included)." 2>/dev/null || true
    fi
fi
