#!/usr/bin/env bash
# Shared helper library for GleamOS 1.2.3 Universal App Compatibility Layer & Desktop Tools.

CF_DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/cutefish-compat"
CF_CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/cutefish-compat"
CF_APP_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
CF_LIBEXEC="/usr/libexec/cutefish-compat"

mkdir -p "$CF_DATA_DIR" "$CF_CACHE_DIR" "$CF_APP_DIR"

cf_decode_uri() {
    local target="$1"
    if [[ "$target" == file://* ]]; then
        python3 -c 'import sys, urllib.parse; print(urllib.parse.unquote(urllib.parse.urlparse(sys.argv[1]).path))' "$target" 2>/dev/null || printf '%s\n' "${target#file://}"
    else
        printf '%s\n' "$target"
    fi
}

cf_init_wayland_env() {
    local uid
    uid=$(id -u)
    export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/${uid}}"
    export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=${XDG_RUNTIME_DIR}/bus}"

    # Verify or auto-discover a live Wayland socket without blindly forcing GDK_BACKEND=wayland
    if [[ -z "${WAYLAND_DISPLAY:-}" || ! -S "${XDG_RUNTIME_DIR}/${WAYLAND_DISPLAY}" ]]; then
        local sock base found=""
        for sock in "${XDG_RUNTIME_DIR}"/cutefish-[0-9]* "${XDG_RUNTIME_DIR}"/wayland-[0-9]*; do
            [[ -S "$sock" ]] || continue
            base=$(basename "$sock")
            [[ "$base" == *.lock || "$base" == *-shell.control ]] && continue
            found="$base"
            break
        done
        if [[ -n "$found" ]]; then
            export WAYLAND_DISPLAY="$found"
        else
            unset WAYLAND_DISPLAY 2>/dev/null || true
        fi
    fi

    # Verify or auto-discover a live XWayland / X11 DISPLAY for Wine, X11 apps & GTK fallback
    local disp_ok=0
    if [[ -n "${DISPLAY:-}" && "${DISPLAY}" == :* ]]; then
        local dnum="${DISPLAY#:}"
        dnum="${dnum%%.*}"
        [[ -S "/tmp/.X11-unix/X${dnum}" ]] && disp_ok=1
    fi
    if [[ "$disp_ok" == "0" ]]; then
        local xs best="" any="" xnum xuid
        for xs in /tmp/.X11-unix/X[0-9]*; do
            [[ -S "$xs" ]] || continue
            xnum="${xs##*/X}"
            xuid=$(stat -c '%u' "$xs" 2>/dev/null || echo -1)
            if [[ "$xuid" == "$uid" && -z "$best" ]]; then
                best=":${xnum}"
            fi
            [[ -z "$any" ]] && any=":${xnum}"
        done
        if [[ -n "$best" ]]; then
            export DISPLAY="$best"
        elif [[ -n "$any" ]]; then
            export DISPLAY="$any"
        fi
    fi
}

cf_notify() {
    local title="$1"
    local body="$2"
    if command -v notify-send >/dev/null 2>&1 && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
        notify-send --app-name="GleamOS" -- "$title" "$body" || true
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

    local q_title cmd_str
    printf -v q_title '%q' "$title"
    printf -v cmd_str '%q ' "$@"
    local runner="printf '=== %s ===\\n\\n' ${q_title}; ${cmd_str}; status=\$?; echo ''; if [ \$status -ne 0 ]; then echo \"Exited with error code \$status\"; fi; read -rp 'Press Enter to close...' _; exit \$status"

    if command -v cutefish-terminal >/dev/null 2>&1; then
        cutefish-terminal -e bash -c "$runner"
    elif command -v x-terminal-emulator >/dev/null 2>&1; then
        x-terminal-emulator -e bash -c "$runner"
    else
        bash -c "$cmd_str"
    fi
}

cf_touch_activity() {
    local layer="$1"
    date +%s > "$CF_CACHE_DIR/last_active_${layer}"
}

cf_rss_kb_for_pattern() {
    local pattern="$1"
    local total=0
    local page_kb pid rss
    page_kb=$(( $(getconf PAGESIZE 2>/dev/null || echo 4096) / 1024 ))
    [[ "$page_kb" -gt 0 ]] || page_kb=4
    while read -r pid; do
        [[ -r "/proc/$pid/statm" ]] || continue
        rss=$(awk '{print $2}' "/proc/$pid/statm" 2>/dev/null || echo 0)
        [[ "$rss" =~ ^[0-9]+$ ]] || rss=0
        total=$((total + rss * page_kb))
    done < <(pgrep -u "$UID" -f "$pattern" 2>/dev/null || true)
    echo "$total"
}
