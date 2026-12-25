#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.0 — Native Wayland Android App Handler (Waydroid)
# Fixes:
#   - 100% GleamOS branding (zero leftover "Cutefish" messages)
#   - Auto-refreshes desktop launcher & Spotlight immediately after APK install
#   - Detects newly installed Android package & launches it right away so APKs never "vanish"

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

WAYDROID_CFG="/var/lib/waydroid/waydroid.cfg"

setup_android() {
    local image_type="${1:-VANILLA}"
    cf_run_in_terminal "Setup Android App Layer (Waydroid)" bash -c "
        set -euo pipefail
        echo 'Setting up Waydroid for native Wayland Android apps on GleamOS...'
        echo 'Idle RAM impact when unused: 0 MB (container stays disabled at boot).'
        echo ''
        if ! command -v waydroid >/dev/null 2>&1; then
            sudo apt-get update
            sudo apt-get install -y -o Dpkg::Options::='--force-confold' --no-install-recommends curl ca-certificates python3 lxc
            curl -fsSL https://repo.waydro.id | sudo bash
            sudo apt-get install -y -o Dpkg::Options::='--force-confold' --no-install-recommends waydroid
        fi

        sudo systemctl disable waydroid-container.service 2>/dev/null || true
        sudo modprobe binder_linux devices='binder,hwbinder,vndbinder' 2>/dev/null || true

        if [[ ! -f '$WAYDROID_CFG' ]]; then
            echo 'Downloading Android system image ($image_type)...'
            sudo waydroid init -s '$image_type'
        fi

        sudo systemctl start waydroid-container.service
        waydroid prop set persist.waydroid.multi_windows true 2>/dev/null || true
        sudo systemctl stop waydroid-container.service

        echo ''
        echo 'Android layer is ready! Double-click .apk, .xapk, or .apkm files to install & launch.'
        echo 'Tip: For ARM-only Android games on x86_64, you can add libndk via waydroid_script.'
    "
}

ensure_android_ready() {
    if ! command -v waydroid >/dev/null 2>&1 || [[ ! -f "$WAYDROID_CFG" ]]; then
        cf_notify "Android Layer" "First-time setup required. Opening terminal..."
        setup_android "VANILLA"
    fi
}

start_waydroid_session() {
    if ! systemctl is-active --quiet waydroid-container.service 2>/dev/null; then
        cf_notify "Android Layer" "Starting Android runtime on demand..."
        pkexec systemctl start waydroid-container.service
    fi
    if ! pgrep -u "$UID" -f 'waydroid session' >/dev/null 2>&1; then
        nohup waydroid session start >/dev/null 2>&1 &
        for _ in $(seq 1 25); do
            if waydroid status 2>/dev/null | grep -qi "RUNNING"; then
                break
            fi
            sleep 1
        done
    fi
    waydroid prop set persist.waydroid.multi_windows true 2>/dev/null || true
}

snapshot_packages() {
    waydroid app list 2>/dev/null | awk -F': ' '/^packageName:/ {print $2}' | sort -u || true
}

finish_and_launch_new_app() {
    local before_file="$1"
    local label="$2"
    local after_file
    after_file=$(mktemp)

    # Wait briefly for Waydroid to finish writing .desktop launcher entries
    sleep 2
    snapshot_packages > "$after_file"
    local new_pkg
    new_pkg=$(comm -13 "$before_file" "$after_file" | head -n 1 || true)
    rm -f "$before_file" "$after_file"

    # Refresh GleamOS Launchpad & Spotlight immediately so the new app is searchable right away
    update-desktop-database "$CF_APP_DIR" 2>/dev/null || true

    if [[ -n "$new_pkg" ]]; then
        local app_name="$label"
        local dfile="$CF_APP_DIR/waydroid.${new_pkg}.desktop"
        if [[ -f "$dfile" ]]; then
            local parsed
            parsed=$(awk -F= '/^Name=/{print $2; exit}' "$dfile" 2>/dev/null || true)
            [[ -n "$parsed" ]] && app_name="$parsed"
        fi
        cf_notify "Android App Installed" "${app_name} is ready — launching now! You can also find it anytime via Win key (Spotlight) or Launchpad."
        nohup waydroid app launch "$new_pkg" >/dev/null 2>&1 &
    else
        cf_notify "Android App Installed" "${label} is installed! Press the Windows key (Spotlight) or open Launchpad to launch it."
    fi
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

TARGET="$1"
LOWER="${TARGET,,}"

ensure_android_ready
start_waydroid_session
cf_touch_activity "android"

BEFORE_PKGS=$(mktemp)
snapshot_packages > "$BEFORE_PKGS"

case "$LOWER" in
    *.apk)
        cf_notify "Android Installer" "Installing $(basename "$TARGET")..."
        if waydroid app install "$TARGET"; then
            finish_and_launch_new_app "$BEFORE_PKGS" "$(basename "$TARGET" .apk)"
        else
            rm -f "$BEFORE_PKGS"
            cf_notify "Android Install Failed" "Could not install $(basename "$TARGET")."
            exit 1
        fi
        ;;
    *.xapk|*.apkm)
        EXTRACT_DIR="$CF_CACHE_DIR/extract/$(basename "$TARGET")"
        rm -rf "$EXTRACT_DIR"
        mkdir -p "$EXTRACT_DIR"
        cf_notify "Android Bundle" "Unpacking $(basename "$TARGET")..."
        7z x -y -o"$EXTRACT_DIR" "$TARGET" >/dev/null 2>&1
        mapfile -t APKS < <(find "$EXTRACT_DIR" -type f -name "*.apk")
        if [[ ${#APKS[@]} -eq 0 ]]; then
            rm -f "$BEFORE_PKGS"
            cf_notify "Android Install Failed" "No .apk files found inside $(basename "$TARGET")."
            exit 1
        fi
        for apk in "${APKS[@]}"; do
            waydroid app install "$apk" || true
        done
        finish_and_launch_new_app "$BEFORE_PKGS" "$(basename "$TARGET")"
        ;;
    *)
        rm -f "$BEFORE_PKGS"
        ;;
esac

cf_touch_activity "android"
