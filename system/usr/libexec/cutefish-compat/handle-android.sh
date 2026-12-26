#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.2 — Rock-Solid Native Wayland Android App Handler (Waydroid)
# Fixes:
#   - Auto-configures SwiftShader fallback on NVIDIA GPUs (fixes Waydroid crash on NVIDIA!)
#   - Fixes infinite Waydroid reopen loop (Issue #13): avoids fighting multi-window respawn loops
#     and adds clean session/container lifecycle stop via `gleam stop android`
#   - Adds 1-click Google Play Store (`--gapps`) setup option
#   - Full file:// URI decoding + immediate Spotlight/Launcher indexing + auto-launch

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

WAYDROID_CFG="/var/lib/waydroid/waydroid.cfg"

configure_nvidia_waydroid_if_needed() {
    if lspci 2>/dev/null | grep -iE 'vga|3d|display' | grep -qi nvidia; then
        if [[ -f "$WAYDROID_CFG" ]] && ! grep -q "ro.hardware.egl=swiftshader" "$WAYDROID_CFG"; then
            echo "NVIDIA GPU detected — configuring Waydroid software EGL (SwiftShader) so Android renders cleanly..."
            sudo sed -i '/^ro\.hardware\.gralloc=/d; /^ro\.hardware\.egl=/d' "$WAYDROID_CFG" 2>/dev/null || true
            if grep -q '^\[properties\]' "$WAYDROID_CFG"; then
                sudo sed -i '/^\[properties\]/a ro.hardware.gralloc=default\nro.hardware.egl=swiftshader' "$WAYDROID_CFG" 2>/dev/null || true
            else
                printf '\n[properties]\nro.hardware.gralloc=default\nro.hardware.egl=swiftshader\n' | sudo tee -a "$WAYDROID_CFG" >/dev/null
            fi
            sudo waydroid upgrade -o >/dev/null 2>&1 || true
        fi
    fi
}

setup_android() {
    local image_type="${1:-VANILLA}"
    cf_run_in_terminal "Setup Android App Layer (Waydroid — ${image_type})" bash -c "
        set -euo pipefail
        echo 'Setting up Waydroid (${image_type}) for native Wayland Android apps on GleamOS...'
        echo 'Idle RAM impact when unused: 0 MB (container stays disabled at boot).'
        echo 'Note: Your login password will display as **** when typing.'
        echo ''
        if ! command -v waydroid >/dev/null 2>&1; then
            sudo apt-get update
            sudo apt-get install -y -o Dpkg::Options::='--force-confold' --no-install-recommends curl ca-certificates python3 lxc
            curl -fsSL https://repo.waydro.id | sudo bash
            sudo apt-get install -y -o Dpkg::Options::='--force-confold' --no-install-recommends waydroid
        fi

        sudo systemctl disable waydroid-container.service 2>/dev/null || true
        sudo modprobe binder_linux devices='binder,hwbinder,vndbinder' 2>/dev/null || true

        if [[ ! -f '$WAYDROID_CFG' ]] || [[ '$image_type' == 'GAPPS' ]]; then
            echo 'Downloading Android system image ($image_type)...'
            sudo waydroid init -s '$image_type' -f
        fi

        if lspci 2>/dev/null | grep -iE 'vga|3d|display' | grep -qi nvidia; then
            echo 'NVIDIA GPU detected — applying SwiftShader compatibility patch...'
            sudo sed -i '/^ro\.hardware\.gralloc=/d; /^ro\.hardware\.egl=/d' '$WAYDROID_CFG' 2>/dev/null || true
            if grep -q '^\[properties\]' '$WAYDROID_CFG'; then
                sudo sed -i '/^\[properties\]/a ro.hardware.gralloc=default\nro.hardware.egl=swiftshader' '$WAYDROID_CFG' 2>/dev/null || true
            else
                printf '\n[properties]\nro.hardware.gralloc=default\nro.hardware.egl=swiftshader\n' | sudo tee -a '$WAYDROID_CFG' >/dev/null
            fi
            sudo waydroid upgrade -o >/dev/null 2>&1 || true
        fi

        sudo systemctl start waydroid-container.service
        # Keep multi_windows off by default to prevent window respawn loops on Wayland;
        # users can toggle multi-window anytime via: waydroid prop set persist.waydroid.multi_windows true
        waydroid prop set persist.waydroid.multi_windows false 2>/dev/null || true
        sudo systemctl stop waydroid-container.service

        echo ''
        echo 'Android layer ($image_type) is ready!'
        echo '  - Double-click any .apk, .xapk, or .apkm file to install & launch.'
        echo '  - To completely exit Android and reclaim 100% RAM: run  gleam stop android  or click \"Stop Android Runtime\".'
    "
}

ensure_android_ready() {
    if ! command -v waydroid >/dev/null 2>&1 || [[ ! -f "$WAYDROID_CFG" ]]; then
        cf_notify "Android Layer" "First-time setup required. Opening terminal..."
        setup_android "VANILLA"
    fi
}

start_waydroid_session() {
    configure_nvidia_waydroid_if_needed || true
    if ! systemctl is-active --quiet waydroid-container.service 2>/dev/null; then
        cf_notify "Android Layer" "Starting Android runtime on demand..."
        pkexec systemctl start waydroid-container.service
    fi
    if ! waydroid status 2>/dev/null | grep -qi "RUNNING"; then
        if ! pgrep -u "$UID" -f 'waydroid session start' >/dev/null 2>&1; then
            nohup waydroid session start >/tmp/gleam-waydroid-${UID}.log 2>&1 </dev/null &
        fi
        for _ in $(seq 1 30); do
            if waydroid status 2>/dev/null | grep -qi "RUNNING"; then
                break
            fi
            sleep 1
        done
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
    new_pkg=$(comm -13 "$before_file" "$after_file" | head -n 1 || true)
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
        cf_notify "Android App Installed" "${app_name} is ready — launching now! Use 'Stop Android Runtime' when done to reclaim 100% RAM."
        nohup waydroid app launch "$new_pkg" >/dev/null 2>&1 </dev/null &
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
if [[ "$TARGET" == file://* ]]; then
    TARGET=$(python3 -c 'import sys, urllib.parse; print(urllib.parse.unquote(urllib.parse.urlparse(sys.argv[1]).path))' "$TARGET" 2>/dev/null || echo "${TARGET#file://}")
fi
LOWER="${TARGET,,}"

if [[ ! -f "$TARGET" ]]; then
    cf_notify "Android Install Failed" "File not found: $(basename "$TARGET")"
    exit 1
fi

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
            cf_notify "Android Install Failed" "Could not install $(basename "$TARGET"). Note: ARM-only APKs need libndk translation."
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
