#!/usr/bin/env bash
set -euo pipefail

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

export WINEPREFIX="$CF_DATA_DIR/wine-prefix"
export WINEDEBUG="-all"
export WINEARCH="win64"

ensure_wine_installed() {
    if ! command -v wine >/dev/null 2>&1; then
        cf_run_in_terminal "Install Windows Compatibility Layer (Wine WoW64)" bash -c '
            set -euo pipefail
            sudo apt-get update
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends wine wine64 cabextract dxvk
        '
    fi
}

setup_gaming() {
    cf_run_in_terminal "Setup GleamOS PC Gaming Stack" bash -c '
        set -euo pipefail
        echo "Setting up PC Gaming Layer (Steam + Heroic + DXVK + GameMode + MangoHud)..."
        sudo dpkg --add-architecture i386
        sudo apt-get update
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            gamemode mangohud mesa-vulkan-drivers mesa-vulkan-drivers:i386 \
            dxvk winetricks || true

        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo
        echo "Installing Heroic Games Launcher (Epic / GOG / Amazon + GE-Proton manager)..."
        flatpak install --user -y flathub com.heroicgameslauncher.hgl || true
        echo "Installing Steam (Flatpak — zero host library bloat)..."
        flatpak install --user -y flathub com.valvesoftware.Steam || true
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
            echo "Initializing lightweight Windows 10 compatibility prefix (first run only)..."
            mkdir -p "$WINEPREFIX"
            wineboot --init >/dev/null 2>&1 || true
            wineserver -w 2>/dev/null || true
            wine reg add "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion" /v CurrentVersion /t REG_SZ /d 10.0 /f >/dev/null 2>&1 || true
            # Enable DXVK hardware DirectX->Vulkan translation automatically on Vulkan-capable GPUs
            if [[ -d /usr/share/vulkan/icd.d ]] && [[ -n "$(ls -A /usr/share/vulkan/icd.d 2>/dev/null)" ]] && command -v dxvk-setup >/dev/null 2>&1; then
                echo "Enabling DXVK DirectX 9/10/11 hardware acceleration..."
                dxvk-setup install --symlink >/dev/null 2>&1 || true
            fi
            echo "Windows compatibility layer ready!"
        ' _ "$WINEPREFIX"
    fi
    # Enforce GleamOS 1.2.0 Windows App Folder Sandbox (Desktop/Documents/Downloads/Pictures/Music/Videos)
    /usr/bin/gleam-wine-sandbox apply 2>/dev/null || true
    if [[ ! -d /usr/share/vulkan/icd.d ]] || [[ -z "$(ls -A /usr/share/vulkan/icd.d 2>/dev/null)" ]]; then
        export PROTON_USE_WINED3D=1
    fi
}

if [[ "${1:-}" == "--setup" ]]; then
    init_prefix
    cf_notify "Windows Layer Ready" "Wine WoW64 + DXVK prefix initialized at $WINEPREFIX"
    exit 0
fi

if [[ "${1:-}" == "--setup-gaming" ]]; then
    setup_gaming
    exit 0
fi

TARGET="$1"
shift
LOWER="${TARGET,,}"

init_prefix
cf_touch_activity "windows"

RUNNER=()
if command -v gamemoderun >/dev/null 2>&1; then
    RUNNER=(gamemoderun)
fi

# When sandboxed (Z:\ removed), map temporary Y:\ -> target's parent directory so
# .exe/.msi files on USB drives, /tmp, or custom folders launch 100% seamlessly
# while Linux root (/) stays completely isolated!
LAUNCH_TARGET="$TARGET"
if [[ -f "$TARGET" && ! -e "$WINEPREFIX/dosdevices/z:" ]]; then
    ABS_TARGET=$(realpath "$TARGET" 2>/dev/null || echo "$TARGET")
    mkdir -p "$WINEPREFIX/dosdevices"
    ln -sfn "$(dirname "$ABS_TARGET")" "$WINEPREFIX/dosdevices/y:" 2>/dev/null || true
    LAUNCH_TARGET="Y:\\$(basename "$ABS_TARGET")"
fi

case "$LOWER" in
    *.msi)
        cf_notify "Windows Installer" "Launching $(basename "$TARGET")..."
        "${RUNNER[@]}" wine msiexec /i "$LAUNCH_TARGET" "$@"
        ;;
    *.bat|*.cmd)
        cf_run_in_terminal "Windows Script: $(basename "$TARGET")" wine cmd /c "$LAUNCH_TARGET" "$@"
        ;;
    *.lnk)
        "${RUNNER[@]}" wine start /unix "$TARGET" "$@"
        ;;
    *.exe)
        cf_notify "Windows App" "Starting $(basename "$TARGET")..."
        "${RUNNER[@]}" wine "$LAUNCH_TARGET" "$@"
        ;;
    *)
        echo "Unsupported Windows file: $TARGET" >&2
        exit 1
        ;;
esac

cf_touch_activity "windows"
# Index newly installed Windows Start Menu shortcuts directly into Spotlight & Launcher!
update-desktop-database "$CF_APP_DIR" 2>/dev/null || true
