#!/usr/bin/env bash
set -euo pipefail

# Lightweight idle reaper: stops Waydroid session and Wine server after 5 minutes
# of inactivity so background compatibility layers consume 0 MB RAM when unused.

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
    (( NOW - last >= IDLE_LIMIT ))
}

# Reap idle Wine server if no visible .exe apps are running
if command -v wineserver >/dev/null 2>&1; then
    if pgrep -u "$UID" -x wineserver >/dev/null 2>&1; then
        if ! pgrep -u "$UID" -f '\.exe' >/dev/null 2>&1 && is_idle_past_limit "windows"; then
            WINEPREFIX="$CF_DATA_DIR/wine-prefix" wineserver -k 2>/dev/null || true
        fi
    fi
fi

# Reap idle Waydroid session if running without active Android apps
if command -v waydroid >/dev/null 2>&1; then
    if pgrep -u "$UID" -f 'waydroid session' >/dev/null 2>&1; then
        if is_idle_past_limit "android"; then
            if ! waydroid status 2>/dev/null | grep -qi "RUNNING" || [[ -z "$(waydroid app list 2>/dev/null | head -n1)" ]]; then
                waydroid session stop 2>/dev/null || true
            fi
        fi
    fi
fi
