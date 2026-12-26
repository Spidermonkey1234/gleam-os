#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.3 — Rock-Solid Native Wayland Android App Handler (Waydroid)
# Fixes:
#   - Installs `iptables` so Android apps & browser have full internet (NAT)
#   - Writes persist.waydroid.multi_windows=false directly into waydroid.cfg (fixes Issue #13!)
#   - Uses strict `^Session: RUNNING` status check (never confuses Container with Session)
#   - Atomic split-APK (.xapk/.apkm) installation via `pm install-create/write/commit` + OBB copy
#   - Non-TTY pkexec helper for NVIDIA SwiftShader patching + optional `--install-arm` (libndk)

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

WAYDROID_CFG="/var/lib/waydroid/waydroid.cfg"

configure_nvidia_waydroid_if_needed() {
    if lspci 2>/dev/null | grep -iE 'vga|3d|display' | grep -qi nvidia; then
        if [[ -f "$WAYDROID_CFG" ]] && ! grep -q "ro.hardware.egl=swiftshader" "$WAYDROID_CFG"; then
            local cmd='
                sed -i "/^ro\.hardware\.gralloc=/d; /^ro\.hardware\.egl=/d" /var/lib/waydroid/waydroid.cfg 2>/dev/null || true
                if grep -q "^\[properties\]" /var/lib/waydroid/waydroid.cfg; then
                    sed -i "/^\[properties\]/a ro.hardware.gralloc=default\nro.hardware.egl=swiftshader" /var/lib/waydroid/waydroid.cfg
                else
                    printf "\n[properties]\nro.hardware.gralloc=default\nro.hardware.egl=swiftshader\n" >> /var/lib/waydroid/waydroid.cfg
                fi
                waydroid upgrade -o >/dev/null 2>&1 || true
            '
            if [[ -t 0 ]]; then
                sudo bash -c "$cmd" || true
            elif command -v pkexec >/dev/null 2>&1; then
                pkexec bash -c "$cmd" || true
            fi
        fi
    fi
}

setup_android() {
    local image_type="${1:-VANILLA}"
    cf_run_in_terminal "Setup Android App Layer (Waydroid — ${image_type})" bash -c '
        set -euo pipefail
        IMAGE_TYPE="$1"
        WAYDROID_CFG="/var/lib/waydroid/waydroid.cfg"
        echo "Setting up Waydroid (${IMAGE_TYPE}) for native Wayland Android apps on GleamOS..."
        echo "Idle RAM impact when unused: 0 MB (container stays disabled at boot)."
        echo "Note: Your login password will display as **** when typing."
        echo ""
        sudo apt-get update
        # iptables is required by waydroid-net.sh so Android apps & browser have working internet!
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            curl ca-certificates python3 lxc iptables

        if ! command -v waydroid >/dev/null 2>&1; then
            curl -fsSL https://repo.waydro.id | sudo bash
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends waydroid
        fi

        sudo systemctl disable waydroid-container.service 2>/dev/null || true
        sudo modprobe binder_linux devices="binder,hwbinder,vndbinder" 2>/dev/null || true

        if [[ ! -f "$WAYDROID_CFG" ]] || [[ "$IMAGE_TYPE" == "GAPPS" ]]; then
            echo "Downloading Android system image (${IMAGE_TYPE})..."
            sudo waydroid init -s "$IMAGE_TYPE" -f
        fi

        # Write multi_windows=false directly into waydroid.cfg so Wayland never loops/spawns invisible windows
        sudo sed -i "/^persist\.waydroid\.multi_windows=/d" "$WAYDROID_CFG" 2>/dev/null || true
        if grep -q "^\[properties\]" "$WAYDROID_CFG"; then
            sudo sed -i "/^\[properties\]/a persist.waydroid.multi_windows=false" "$WAYDROID_CFG"
        else
            printf "\n[properties]\npersist.waydroid.multi_windows=false\n" | sudo tee -a "$WAYDROID_CFG" >/dev/null
        fi

        if lspci 2>/dev/null | grep -iE "vga|3d|display" | grep -qi nvidia; then
            echo "NVIDIA GPU detected — applying SwiftShader compatibility patch..."
            sudo sed -i "/^ro\.hardware\.gralloc=/d; /^ro\.hardware\.egl=/d" "$WAYDROID_CFG" 2>/dev/null || true
            sudo sed -i "/^\[properties\]/a ro.hardware.gralloc=default\nro.hardware.egl=swiftshader" "$WAYDROID_CFG"
        fi

        sudo waydroid upgrade -o >/dev/null 2>&1 || true
        sudo systemctl stop waydroid-container.service 2>/dev/null || true

        echo ""
        echo "Android layer (${IMAGE_TYPE}) is ready!"
        echo "  - Double-click any .apk, .xapk, or .apkm file to install & launch."
        echo "  - For ARM-only Android games (e.g. Subway Surfers): run  gleam enable android-arm"
        echo "  - To exit Android and reclaim 100% RAM: run  gleam stop android"
    ' _ "$image_type"
}

setup_arm_translation() {
    cf_run_in_terminal "Install Android ARM Translation (libndk)" bash -c '
        set -euo pipefail
        if ! command -v waydroid >/dev/null 2>&1 || [[ ! -f /var/lib/waydroid/waydroid.cfg ]]; then
            echo "Waydroid is not set up yet. Run: gleam enable android"
            exit 1
        fi
        echo "Installing ARM/ARM64 translation (libndk) for Waydroid via casualsnek/waydroid_script..."
        sudo apt-get update -qq
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends git python3-venv python3-pip lzip sqlite3
        TMP=$(mktemp -d)
        trap "rm -rf \"$TMP\"" EXIT
        git clone --depth=1 https://github.com/casualsnek/waydroid_script.git "$TMP/ws"
        python3 -m venv "$TMP/venv"
        "$TMP/venv/bin/pip" install -q -r "$TMP/ws/requirements.txt"
        sudo systemctl stop waydroid-container.service 2>/dev/null || true
        sudo "$TMP/venv/bin/python" "$TMP/ws/main.py" install libndk
        echo ""
        echo "ARM translation (libndk) installed! ARM-only APKs & games will now run natively."
    '
}

ensure_android_ready() {
    if ! command -v waydroid >/dev/null 2>&1 || [[ ! -f "$WAYDROID_CFG" ]]; then
        cf_notify "Android Layer" "First-time setup required. Opening terminal..."
        setup_android "VANILLA"
    fi
    if ! command -v waydroid >/dev/null 2>&1 || [[ ! -f "$WAYDROID_CFG" ]]; then
        cf_notify "Android Setup Incomplete" "Waydroid setup did not finish. Run 'gleam enable android' to retry."
        exit 1
    fi
}

is_session_running() {
    waydroid status 2>/dev/null | grep -qiE '^Session:[[:space:]]*RUNNING'
}

start_waydroid_session() {
    configure_nvidia_waydroid_if_needed || true
    if ! systemctl is-active --quiet waydroid-container.service 2>/dev/null; then
        cf_notify "Android Layer" "Starting Android runtime on demand..."
        if [[ -t 0 ]]; then
            sudo systemctl start waydroid-container.service
        else
            pkexec systemctl start waydroid-container.service
        fi
    fi
    if ! is_session_running; then
        if ! pgrep -u "$UID" -f 'waydroid session start' >/dev/null 2>&1; then
            nohup waydroid session start >"${XDG_RUNTIME_DIR:-/tmp}/gleam-waydroid.log" 2>&1 </dev/null &
        fi
        for _ in $(seq 1 35); do
            if is_session_running; then
                break
            fi
            sleep 1
        done
    fi
    if ! is_session_running; then
        cf_notify "Android Layer Error" "Waydroid session did not start. Check ${XDG_RUNTIME_DIR:-/tmp}/gleam-waydroid.log"
        exit 1
    fi
}

snapshot_packages() {
    waydroid app list 2>/dev/null | awk -F': ' '/^packageName:/ {print $2}' | sort -u || true
}

finish_and_launch_new_app() {
    local before_file="$1"
    local label="$2"
    local after_file
    after_file=$(mktemp)

    sleep 2
    snapshot_packages > "$after_file"
    local new_pkg
    new_pkg=$(comm -13 "$before_file" "$after_file" | awk 'NR==1{print; exit}' || true)
    rm -f "$before_file" "$after_file"

    update-desktop-database "$CF_APP_DIR" 2>/dev/null || true

    if [[ -n "$new_pkg" ]]; then
        local app_name="$label"
        local dfile="$CF_APP_DIR/waydroid.${new_pkg}.desktop"
        if [[ -f "$dfile" ]]; then
            local parsed
            parsed=$(awk -F= '/^Name=/{print $2; exit}' "$dfile" 2>/dev/null || true)
            [[ -n "$parsed" ]] && app_name="$parsed"
        fi
        cf_notify "Android App Installed" "${app_name} is ready — launching now! Use 'gleam stop android' when done to reclaim 100% RAM."
        nohup waydroid app launch "$new_pkg" >/dev/null 2>&1 </dev/null &
    else
        cf_notify "Android App Installed" "${label} is installed! Press the Windows key (Spotlight) or open Launchpad to launch it."
    fi
}

install_split_apks() {
    local extract_dir="$1"
    mapfile -t APKS < <(find "$extract_dir" -type f -iname "*.apk" | sort)
    if [[ ${#APKS[@]} -eq 0 ]]; then
        return 1
    fi

    if [[ ${#APKS[@]} -eq 1 ]]; then
        waydroid app install "${APKS[0]}"
        return $?
    fi

    # Atomic multi-APK split install via Android PackageManager session
    local total_size=0 sz
    for apk in "${APKS[@]}"; do
        sz=$(stat -c '%s' "$apk" 2>/dev/null || echo 0)
        total_size=$((total_size + sz))
    done

    local sess_out sess_id
    sess_out=$(waydroid shell pm install-create -S "$total_size" 2>&1 || true)
    sess_id=$(printf '%s' "$sess_out" | grep -oE '\[[0-9]+\]' | tr -d '[]' | awk 'NR==1{print; exit}' || true)

    if [[ -z "$sess_id" ]]; then
        # Fallback if pm install-create is unavailable
        local ok=0
        for apk in "${APKS[@]}"; do
            if waydroid app install "$apk"; then ok=1; fi
        done
        [[ "$ok" == "1" ]]
        return $?
    fi

    local idx=0
    for apk in "${APKS[@]}"; do
        sz=$(stat -c '%s' "$apk")
        if ! waydroid shell pm install-write -S "$sz" "$sess_id" "split_${idx}.apk" - < "$apk" >/dev/null 2>&1; then
            waydroid shell pm install-abandon "$sess_id" >/dev/null 2>&1 || true
            return 1
        fi
        idx=$((idx + 1))
    done

    local commit_out
    commit_out=$(waydroid shell pm install-commit "$sess_id" 2>&1 || true)
    if ! printf '%s' "$commit_out" | grep -qi 'Success'; then
        waydroid shell pm install-abandon "$sess_id" >/dev/null 2>&1 || true
        return 1
    fi

    # Copy any bundled Android/obb assets into Waydroid shared storage
    if [[ -d "$extract_dir/Android/obb" ]]; then
        local obb_dst="$HOME/.local/share/waydroid/data/media/0/Android/obb"
        mkdir -p "$obb_dst" 2>/dev/null || true
        cp -rf "$extract_dir/Android/obb/"* "$obb_dst/" 2>/dev/null || true
    fi
    return 0
}

if [[ "${1:-}" == "--setup" ]]; then
    shift
    if [[ "${1:-}" == "--gapps" ]]; then
        setup_android "GAPPS"
    else
        setup_android "VANILLA"
    fi
    exit 0
fi

if [[ "${1:-}" == "--install-arm" ]]; then
    setup_arm_translation
    exit 0
fi

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Usage: $0 [--setup [--gapps] | --install-arm | <file.apk|file.xapk|file.apkm>]" >&2
    exit 1
fi

TARGET=$(cf_decode_uri "$1")
LOWER="${TARGET,,}"

if [[ ! -f "$TARGET" ]]; then
    cf_notify "Android Install Failed" "File not found: $(basename -- "$TARGET")"
    exit 1
fi

ensure_android_ready
start_waydroid_session
cf_touch_activity "android"

BEFORE_PKGS=$(mktemp)
EXTRACT_DIR=""
cleanup() {
    rm -f "$BEFORE_PKGS"
    [[ -n "$EXTRACT_DIR" ]] && rm -rf "$EXTRACT_DIR"
}
trap cleanup EXIT

snapshot_packages > "$BEFORE_PKGS"

case "$LOWER" in
    *.apk)
        cf_notify "Android Installer" "Installing $(basename -- "$TARGET")..."
        if waydroid app install "$TARGET"; then
            finish_and_launch_new_app "$BEFORE_PKGS" "$(basename -- "$TARGET" .apk)"
        else
            cf_notify "Android Install Failed" "Could not install $(basename -- "$TARGET"). For ARM-only games, run: gleam enable android-arm"
            exit 1
        fi
        ;;
    *.xapk|*.apkm)
        EXTRACT_DIR=$(mktemp -d "${CF_CACHE_DIR}/xapk.XXXXXX")
        cf_notify "Android Bundle" "Unpacking $(basename -- "$TARGET")..."
        if ! 7z x -y -p"" -o"$EXTRACT_DIR" "$TARGET" >/dev/null 2>&1; then
            cf_notify "Android Install Failed" "Could not unpack $(basename -- "$TARGET")."
            exit 1
        fi
        if install_split_apks "$EXTRACT_DIR"; then
            finish_and_launch_new_app "$BEFORE_PKGS" "$(basename -- "$TARGET")"
        else
            cf_notify "Android Install Failed" "Split APK install failed for $(basename -- "$TARGET"). For ARM-only games, run: gleam enable android-arm"
            exit 1
        fi
        ;;
    *)
        cf_notify "Android Installer" "Unsupported file type: $(basename -- "$TARGET")"
        exit 1
        ;;
esac

cf_touch_activity "android"
