#!/usr/bin/env bash
# Shared helper library for GleamOS Universal App Compatibility Layer.

CF_DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/cutefish-compat"
CF_CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/cutefish-compat"
CF_APP_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
CF_LIBEXEC="/usr/libexec/cutefish-compat"

mkdir -p "$CF_DATA_DIR" "$CF_CACHE_DIR" "$CF_APP_DIR"

cf_notify() {
    local title="$1"
    local body="$2"
    if command -v notify-send >/dev/null 2>&1 && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
        notify-send --app-name="GleamOS" "$title" "$body" || true
    else
        printf '[GleamOS] %s: %s\n' "$title" "$body"
    fi
}

cf_run_in_terminal() {
    local title="$1"
    shift
    if [[ -t 0 && -t 1 ]]; then
        "$@"
        return $?
    fi

    local cmd_str
    printf -v cmd_str '%q ' "$@"
    local runner="echo '=== ${title} ==='; ${cmd_str}; status=\$?; echo ''; if [ \$status -ne 0 ]; then echo 'Exited with error code '\$status; fi; read -rp 'Press Enter to close...' _"

    if command -v cutefish-terminal >/dev/null 2>&1; then
        cutefish-terminal -e bash -lc "$runner"
    elif command -v x-terminal-emulator >/dev/null 2>&1; then
        x-terminal-emulator -e bash -lc "$runner"
    else
        bash -lc "$cmd_str"
    fi
}

cf_touch_activity() {
    local layer="$1"
    date +%s > "$CF_CACHE_DIR/last_active_${layer}"
}

cf_rss_kb_for_pattern() {
    local pattern="$1"
    local total=0
    local pid rss
    while read -r pid; do
        [[ -r "/proc/$pid/statm" ]] || continue
        rss=$(awk '{print $2}' "/proc/$pid/statm" 2>/dev/null || echo 0)
        total=$((total + rss * 4))
    done < <(pgrep -f "$pattern" 2>/dev/null || true)
    echo "$total"
}
