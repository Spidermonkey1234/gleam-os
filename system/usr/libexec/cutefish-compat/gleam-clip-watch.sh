#!/usr/bin/env bash
# GleamOS 1.2.2 — Zero-Focus-Steal Clipboard History Watcher
# CRITICAL FIX: Never poll `wl-paste` on compositors without zwlr_data_control_manager_v1!
# Polling wl-paste without wlr-data-control spawns an invisible xdg_toplevel popup every 1.5s
# that steals Wayland keyboard focus, slamming shut Spotlight, Dock Apps menu, browser popups,
# and interrupting held keys in games (Roblox/Sober).
set -u

LOCK="/tmp/gleam-clip-watch-$(id -u).lock"
exec 9>"$LOCK"
flock -n 9 || exit 0

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=${XDG_RUNTIME_DIR}/bus}"

# Detect genuine Wayland display socket (cutefish-<digits> or wayland-<digits>)
for _ in $(seq 1 20); do
    for sock in "$XDG_RUNTIME_DIR"/cutefish-[0-9]* "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
        base="$(basename "$sock")"
        if [[ -S "$sock" && "$base" =~ ^(cutefish|wayland)-[0-9]+$ ]]; then
            export WAYLAND_DISPLAY="$base"
            break 2
        fi
    done
    sleep 0.5
done

# Only use wl-paste --watch if the compositor genuinely advertises zwlr_data_control_manager_v1
# (never spawns a focus-stealing window when wlr-data-control is present).
if command -v wl-paste >/dev/null 2>&1 && command -v wayland-info >/dev/null 2>&1; then
    if wayland-info 2>/dev/null | grep -qiE 'zwlr_data_control_manager_v1|ext_data_control_manager_v1'; then
        exec wl-paste --type text --watch /usr/libexec/cutefish-compat/gleam-clip-save.sh
    fi
fi

# Otherwise passively watch XWayland clipboard via xclip ONLY (never creates a Wayland window,
# zero focus stealing, 0.0% CPU). If XWayland DISPLAY isn't active yet, wait quietly.
LAST_HASH=""
while true; do
    if [[ -z "${DISPLAY:-}" ]]; then
        for xsock in /tmp/.X11-unix/X*; do
            [[ -S "$xsock" ]] || continue
            export DISPLAY=":${xsock##*X}"
            break
        done
    fi
    if [[ -n "${DISPLAY:-}" ]] && command -v xclip >/dev/null 2>&1; then
        TXT=$(timeout 1 xclip -o -selection clipboard 2>/dev/null || true)
        if [[ -n "$TXT" ]]; then
            H=$(printf '%s' "$TXT" | sha256sum | awk '{print $1}')
            if [[ "$H" != "$LAST_HASH" ]]; then
                LAST_HASH="$H"
                printf '%s' "$TXT" | /usr/libexec/cutefish-compat/gleam-clip-save.sh 2>/dev/null || true
            fi
        fi
    fi
    sleep 2
done
