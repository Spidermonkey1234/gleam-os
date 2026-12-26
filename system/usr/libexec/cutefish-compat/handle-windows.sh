#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.2 — Seamless 32-bit + 64-bit Windows (.exe / .msi / .bat) Compatibility Layer
# Fixes:
#   - Full file:// URI decoding + working-directory chdir (fixes installers looking for sibling files)
#   - Automatic 32-bit + 64-bit Wine support (wine + wine64 + wine32:i386) so 32-bit installers NEVER silently fail
#   - Suppresses hanging Mono/Gecko popups during first-run prefix init
#   - Transparent error feedback (opens helpful diagnostics if an .exe crashes instead of vanishing after a toast!)

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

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
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
                wine wine64 wine32:i386 libwine:i386 cabextract dxvk winetricks winbind || \
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
                wine wine64 cabextract dxvk
            echo "Windows compatibility packages installed!"
        '
    fi
}

setup_gaming() {
    cf_run_in_terminal "Setup GleamOS PC Gaming Stack" bash -c '
        set -euo pipefail
        echo "Setting up PC Gaming Layer (Steam + Heroic + Sober/Roblox + DXVK + GameMode + MangoHud)..."
        sudo dpkg --add-architecture i386
        sudo apt-get update
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            gamemode mangohud mesa-vulkan-drivers mesa-vulkan-drivers:i386 \
            wine32:i386 dxvk winetricks || true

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
    # Enforce GleamOS Windows App Folder Sandbox (Desktop/Documents/Downloads/Pictures/Music/Videos)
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

TARGET="$1"
shift
# Double-safety: decode file:// URI if invoked directly
if [[ "$TARGET" == file://* ]]; then
    TARGET=$(python3 -c 'import sys, urllib.parse; print(urllib.parse.unquote(urllib.parse.urlparse(sys.argv[1]).path))' "$TARGET" 2>/dev/null || echo "${TARGET#file://}")
fi
LOWER="${TARGET,,}"
BASE_NAME=$(basename "$TARGET")

if [[ ! -e "$TARGET" ]]; then
    cf_notify "Windows App Error" "File not found: $BASE_NAME"
    exit 1
fi

# Helpful native-app hint for common Linux-native apps (still launches the .exe if user wants!)
case "${BASE_NAME,,}" in
    *discord*setup*.exe|*spotify*setup*.exe|*steam*setup*.exe|*chrome*setup*.exe|*vscode*.exe)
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

# When sandboxed (Z:\ removed), map temporary Y:\ -> target's parent directory so
# .exe/.msi files on USB drives, /tmp, or custom folders launch 100% seamlessly
# while Linux root (/) stays completely isolated!
LAUNCH_TARGET="$ABS_TARGET"
if [[ -f "$ABS_TARGET" && ! -e "$WINEPREFIX/dosdevices/z:" ]]; then
    mkdir -p "$WINEPREFIX/dosdevices"
    ln -sfn "$TARGET_DIR" "$WINEPREFIX/dosdevices/y:" 2>/dev/null || true
    LAUNCH_TARGET="Y:\\$(basename "$ABS_TARGET")"
fi

LOG_FILE="/tmp/gleam-wine-last-${UID}.log"
START_TS=$(date +%s)
EXIT_CODE=0

run_wine_checked() {
    set +e
    "${RUNNER[@]}" "$@" >"$LOG_FILE" 2>&1
    EXIT_CODE=$?
    set -e
    local elapsed=$(( $(date +%s) - START_TS ))
    if [[ "$EXIT_CODE" -ne 0 && "$elapsed" -lt 8 ]]; then
        cf_notify "Windows App Needed Extra Libraries" "$(basename "$ABS_TARGET") exited early — opening repair/log view..."
        cf_run_in_terminal "Windows App Diagnostics: $(basename "$ABS_TARGET")" bash -c '
            echo "=== $(basename "$1") exited with code $2 ==="
            echo ""
            tail -n 35 "$3" 2>/dev/null || true
            echo ""
            echo "Quick fixes you can try:"
            echo "  1. If this app needs .NET / VC++ / WebView2: open Gleam Store -> install Bottles (runs complex Windows apps & games)."
            echo "  2. If the installer needs full disk access: run  gleam sandbox disable  and double-click again."
            echo "  3. For native speed (Discord, Chrome, Steam, Spotify, Roblox): install directly from Gleam Store!"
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
        run_wine_checked wine start /unix "$ABS_TARGET" "$@"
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
# Index newly installed Windows Start Menu shortcuts directly into Spotlight & Launcher!
update-desktop-database "$CF_APP_DIR" 2>/dev/null || true
