#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.3 — Smart Idle Compatibility Reape
# Stops idle Wine servers and Waydroid sessions/containers after 5 minutes of inactivity
# so background compatibility layers return to 0 MB RAM when unused.

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

IDLE_LIMIT=300
NOW=$(date +%s)

is_idle_past_limit() {
    local layer="$1"
    local stamp_file="$CF_CACHE_DIR/last_active_${layer}"
    [[ -f "$stamp_file" ]] || return 0
    local last
    last=$(cat "$stamp_file" 2>/dev/null || echo 0)
    [[ "$last" =~ ^[0-9]+$ ]] || last=0
    (( NOW - last >= IDLE_LIMIT ))
}

# 1. Reap idle Wine server if only Wine background daemons remain (no user .exe apps)
has_user_wine_app() {
    local pid comm cmdline
    while read -r pid; do
        [[ -r "/proc/$pid/comm" ]] || continue
        comm=$(tr '[:upper:]' '[:lower:]' < "/proc/$pid/comm" 2>/dev/null || true)
        cmdline=$(tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null || true)
        case "$comm" in
            services.exe|winedevice.exe|plugplay.exe|svchost.exe|rpcss.exe|explorer.exe|conhost.exe|tabtip.exe|start.exe|wineboot.exe|wineserver)
                continue
                ;;
        esac
        if [[ "$comm" == *.exe ]] || printf '%s' "$cmdline" | grep -qi '\.exe'; then
            return 0
        fi
    done < <(pgrep -u "$UID" -f '\.exe' 2>/dev/null || true)
    return 1
}

if command -v wineserver >/dev/null 2>&1; then
    if pgrep -u "$UID" -x wineserver >/dev/null 2>&1; then
        if ! has_user_wine_app && is_idle_past_limit "windows"; then
            WINEPREFIX="$CF_DATA_DIR/wine-prefix" wineserver -k 2>/dev/null || true
        fi
    fi
fi

# 2. Reap idle Waydroid session & container when no user Android app is in foreground
has_active_android_app() {
    # Check resumed foreground activity inside Android; launcher/home/empty = idle
    local focused
    focused=$(timeout 3 waydroid shell dumpsys activity activities 2>/dev/null \
        | grep -iE 'mResumedActivity|topResumedActivity' | awk 'NR==1{print; exit}' || true)
    [[ -n "$focused" ]] || return 1
    if printf '%s' "$focused" | grep -qiE 'launcher|Launcher|systemui|SystemUI|waydroid\.desktop'; then
        return 1
    fi
    return 0
}

if command -v waydroid >/dev/null 2>&1; then
    if pgrep -u "$UID" -f 'waydroid session' >/dev/null 2>&1; then
        if is_idle_past_limit "android"; then
            if ! waydroid status 2>/dev/null | grep -qiE '^Session:[[:space:]]*RUNNING' || ! has_active_android_app; then
                waydroid session stop 2>/dev/null || true
                sudo -n systemctl stop waydroid-container.service 2>/dev/null || true
            fi
        fi
    fi
fi

# 3. Auto-sync any manually moved macOS .app bundles in ~/Applications or ~/.darling/Applications
if [[ -d "$HOME/Applications" || -d "$HOME/.darling/Applications" ]]; then
    /usr/bin/gleam-sync-apps >/dev/null 2>&1 || true
fi
