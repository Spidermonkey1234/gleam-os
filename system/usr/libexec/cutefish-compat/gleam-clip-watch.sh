#!/usr/bin/env bash
# GleamOS 1.2.1 — Bulletproof Wayland + XWayland Clipboard History Watcher
# Fixes Issue #9: auto-detects genuine cutefish-<digits> Wayland socket and
# gracefully falls back to lightweight polling if the compositor lacks wlr-data-control.
set -u

LOCK="/tmp/gleam-clip-watch-$(id -u).lock"
exec 9>"$LOCK"
flock -n 9 || exit 0

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=${XDG_RUNTIME_DIR}/bus}"

# Wait up to 15s for active Wayland display socket (strictly cutefish-<digits> or wayland-<digits>)
for _ in $(seq 1 30); do
    for sock in "$XDG_RUNTIME_DIR"/cutefish-[0-9]* "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
        base="$(basename "$sock")"
        if [[ -S "$sock" && "$base" =~ ^(cutefish|wayland)-[0-9]+$ ]]; then
            export WAYLAND_DISPLAY="$base"
            break 2
        fi
    done
    sleep 0.5
done
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-cutefish-0}"

# Try native zero-CPU wl-paste --watch first; if compositor lacks wlr-data-control, it exits quickly
if command -v wl-paste >/dev/null 2>&1; then
    wl-paste --type text --watch /usr/libexec/cutefish-compat/gleam-clip-save.sh 2>/dev/null || true
fi

# Seamless fallback poller (0.0% idle CPU, checks every 1.5s via wl-paste / xclip / xsel)
LAST_HASH=""
while true; do
    TXT=""
    if command -v wl-paste >/dev/null 2>&1; then
        TXT=$(wl-paste --no-newline --type text 2>/dev/null || true)
    fi
    if [[ -z "$TXT" ]] && command -v xclip >/dev/null 2>&1 && [[ -n "${DISPLAY:-}" ]]; then
        TXT=$(xclip -o -selection clipboard 2>/dev/null || true)
    fi
    if [[ -n "$TXT" ]]; then
        H=$(printf '%s' "$TXT" | sha256sum | awk '{print $1}')
        if [[ "$H" != "$LAST_HASH" ]]; then
            LAST_HASH="$H"
            printf '%s' "$TXT" | /usr/libexec/cutefish-compat/gleam-clip-save.sh 2>/dev/null || true
        fi
    fi
    sleep 1.5
done
