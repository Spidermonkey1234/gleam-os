#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.3 — Seamless 32-bit + 64-bit Windows (.exe / .msi / .bat / .lnk) Layer
# Fixes:
#   - Auto-discovers XWayland DISPLAY before launching Wine
#   - Splits Debian `main` packages (wine32:i386/dxvk/winbind) from optional `contrib` (winetricks)
#   - Cleans temporary Y:\ sandbox drive immediately on exit (zero stale symlink escape!)
#   - Passes $LAUNCH_TARGET for .lnk files too + per-PID log isolation

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

export WINEPREFIX="$CF_DATA_DIR/wine-prefix"
export WINEDEBUG="-all,err+module,err+process"
export WINEARCH="win64"

ensure_wine_installed() {
    local need_install=0
    if ! command -v wine >/dev/null 2>&1; then
        need_install=1
    elif ! dpkg -s wine32:i386 >/dev/null 2>&1 && [[ ! -x /usr/lib/wine/wine ]]; then
        need_install=1
    fi
    if [[ "$need_install" == "1" ]]; then
        cf_run_in_terminal "Install Windows Compatibility Layer (32-bit + 64-bit Wine)" bash -c '
            set -euo pipefail
            echo "Installing full 32-bit + 64-bit Windows app support (Wine + DXVK)..."
            echo "Note: Your login password will display as **** when typing."
            sudo dpkg --add-architecture i386
            sudo apt-get update
            # Install Debian main packages first so missing contrib never drops wine32:i386!
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
                wine wine64 wine32:i386 libwine:i386 cabextract dxvk winbind
            # Optional contrib helper
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends winetricks 2>/dev/null || true
            # Keep winbind daemon off at boot (0 MB idle RAM)
            sudo systemctl disable --now winbind.service 2>/dev/null || true
            echo "Windows compatibility packages installed!"
        '
    fi
    if ! command -v wine >/dev/null 2>&1; then
        cf_notify "Windows Layer Error" "Wine installation did not complete. Check your internet connection and retry."
        exit 1
    fi
}

setup_gaming() {
    cf_run_in_terminal "Setup GleamOS PC Gaming Stack" bash -c '
        set -euo pipefail
        echo "Setting up PC Gaming Layer (Steam + Heroic + Bottles + DXVK + GameMode + MangoHud)..."
        sudo dpkg --add-architecture i386
        sudo apt-get update
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            gamemode mangohud mesa-vulkan-drivers mesa-vulkan-drivers:i386 \
            wine wine64 wine32:i386 dxvk winbind || true
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends winetricks 2>/dev/null || true
        sudo systemctl disable --now winbind.service 2>/dev/null || true

        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo
        echo "Installing Heroic Games Launcher (Epic / GOG / Amazon + GE-Proton)..."
        flatpak install --user -y flathub com.heroicgameslauncher.hgl || true
        echo "Installing Steam (Flatpak — zero host library bloat)..."
        flatpak install --user -y flathub com.valvesoftware.Steam || true
        echo "Installing Bottles (Advanced Windows .EXE & Game Manager)..."
        flatpak install --user -y flathub com.usebottles.bottles || true
        echo ""
        echo "Gaming Stack Ready! Press Win+G (gleam boost) for max FPS."
    '
}

init_prefix() {
    ensure_wine_installed
    if [[ ! -d "$WINEPREFIX/drive_c" ]]; then
        cf_run_in_terminal "GleamOS Windows Layer — First-Time Setup" bash -c '
            set -euo pipefail
            export WINEPREFIX="$1"
            export WINEDEBUG="-all"
            export WINEARCH="win64"
            export WINEDLLOVERRIDES="mscoree,mshtml="
            echo "Initializing Windows 10 (32-bit + 64-bit) compatibility prefix (first run only)..."
            mkdir -p "$WINEPREFIX"
            wineboot --init >/dev/null 2>&1 || true
            wineserver -w 2>/dev/null || true
            wine reg add "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion" /v CurrentVersion /t REG_SZ /d 10.0 /f >/dev/null 2>&1 || true
            if [[ -d /usr/share/vulkan/icd.d ]] && [[ -n "$(ls -A /usr/share/vulkan/icd.d 2>/dev/null)" ]] && command -v dxvk-setup >/dev/null 2>&1; then
                echo "Enabling DXVK DirectX 9/10/11 hardware acceleration..."
                dxvk-setup install --symlink >/dev/null 2>&1 || true
            fi
            echo "Windows compatibility layer ready!"
        ' _ "$WINEPREFIX"
    fi
    # Enforce GleamOS Windows App Folder Sandbox and purge any leftover Y:\ mapping
    rm -f "$WINEPREFIX/dosdevices/y:" 2>/dev/null || true
    /usr/bin/gleam-wine-sandbox apply 2>/dev/null || true
    if [[ ! -d /usr/share/vulkan/icd.d ]] || [[ -z "$(ls -A /usr/share/vulkan/icd.d 2>/dev/null)" ]]; then
        export PROTON_USE_WINED3D=1
    fi
}

if [[ "${1:-}" == "--setup" ]]; then
    init_prefix
    cf_notify "Windows Layer Ready" "32-bit & 64-bit Wine + DXVK prefix initialized at $WINEPREFIX"
    exit 0
fi

if [[ "${1:-}" == "--setup-gaming" ]]; then
    setup_gaming
    exit 0
fi

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Usage: $0 [--setup | --setup-gaming | <file.exe|file.msi|file.bat|file.lnk>]" >&2
    exit 1
fi

TARGET=$(cf_decode_uri "$1")
shift
LOWER="${TARGET,,}"
BASE_NAME=$(basename -- "$TARGET")

if [[ ! -e "$TARGET" ]]; then
    cf_notify "Windows App Error" "File not found: $BASE_NAME"
    exit 1
fi

# Helpful native-app hint for common Linux-native apps (still launches the .exe if user wants!)
case "${BASE_NAME,,}" in
    *discord*setup*.exe|*spotify*setup*.exe|*steam*setup*.exe|*chrome*setup*.exe|*vscode*.exe|*code*setup*.exe)
        cf_notify "Native App Tip" "A faster native Linux version of ${BASE_NAME%.*} is available in Gleam Store — launching Windows .EXE now..."
        ;;
esac

init_prefix
cf_touch_activity "windows"

RUNNER=()
if command -v gamemoderun >/dev/null 2>&1; then
    RUNNER=(gamemoderun)
fi

ABS_TARGET=$(realpath "$TARGET" 2>/dev/null || echo "$TARGET")
TARGET_DIR=$(dirname "$ABS_TARGET")
cd "$TARGET_DIR" 2>/dev/null || true

# When sandboxed (Z:\ removed), map temporary Y:\ -> target's parent directory for this launch only
# and remove it immediately on exit so no sandbox escape persists!
LAUNCH_TARGET="$ABS_TARGET"
TEMP_Y_MAPPED=0
LOG_FILE="${XDG_RUNTIME_DIR:-/tmp}/gleam-wine-$$.log"

cleanup() {
    if [[ "$TEMP_Y_MAPPED" == "1" ]]; then
        rm -f "$WINEPREFIX/dosdevices/y:" 2>/dev/null || true
    fi
    rm -f "$LOG_FILE" 2>/dev/null || true
}
trap cleanup EXIT

if [[ -f "$ABS_TARGET" && ! -e "$WINEPREFIX/dosdevices/z:" ]]; then
    mkdir -p "$WINEPREFIX/dosdevices"
    ln -sfn "$TARGET_DIR" "$WINEPREFIX/dosdevices/y:" 2>/dev/null || true
    TEMP_Y_MAPPED=1
    LAUNCH_TARGET="Y:\\$(basename -- "$ABS_TARGET")"
fi

START_TS=$(date +%s)
EXIT_CODE=0

run_wine_checked() {
    set +e
    "${RUNNER[@]}" "$@" >"$LOG_FILE" 2>&1
    EXIT_CODE=$?
    set -e
    local elapsed=$(( $(date +%s) - START_TS ))
    if [[ "$EXIT_CODE" -ne 0 && "$elapsed" -lt 8 ]]; then
        cf_notify "Windows App Needed Extra Libraries" "$(basename -- "$ABS_TARGET") exited early — opening repair/log view..."
        cf_run_in_terminal "Windows App Diagnostics: $(basename -- "$ABS_TARGET")" bash -c '
            echo "=== $(basename -- "$1") exited with code $2 ==="
            echo ""
            tail -n 35 "$3" 2>/dev/null || true
            echo ""
            echo "Quick fixes you can try:"
            echo "  1. If this app needs .NET / VC++ / WebView2: open Gleam Store -> install Bottles (runs complex Windows apps & games)."
            echo "  2. If the installer needs full disk access: run  gleam sandbox disable  and double-click again."
            echo "  3. For native speed (Discord, Chrome, VS Code, Steam, Spotify, Roblox): install directly from Gleam Store!"
        ' _ "$ABS_TARGET" "$EXIT_CODE" "$LOG_FILE"
    fi
}

case "$LOWER" in
    *.msi)
        cf_notify "Windows Installer" "Launching $BASE_NAME..."
        run_wine_checked wine msiexec /i "$LAUNCH_TARGET" "$@"
        ;;
    *.bat|*.cmd)
        cf_run_in_terminal "Windows Script: $BASE_NAME" wine cmd /c "$LAUNCH_TARGET" "$@"
        ;;
    *.lnk)
        run_wine_checked wine start /unix "$LAUNCH_TARGET" "$@"
        ;;
    *.exe)
        cf_notify "Windows App" "Starting $BASE_NAME..."
        run_wine_checked wine "$LAUNCH_TARGET" "$@"
        ;;
    *)
        echo "Unsupported Windows file: $TARGET" >&2
        exit 1
        ;;
esac

cf_touch_activity "windows"
update-desktop-database "$CF_APP_DIR" 2>/dev/null || true
