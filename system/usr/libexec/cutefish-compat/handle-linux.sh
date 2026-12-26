#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.2 — Native Linux App Handler (.AppImage, .flatpakref, appstream://, .deb, .rpm, .jar, .sh)

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

setup_linux() {
    if command -v flatpak >/dev/null 2>&1; then
        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo
        cf_notify "Linux Apps Ready" "Flathub and AppImage support are configured."
    else
        echo "Flatpak is not installed." >&2
        exit 1
    fi
}

setup_distrobox() {
    cf_run_in_terminal "Enable Cross-Distro Linux Apps (Distrobox)" bash -c '
        set -euo pipefail
        echo "Installing Podman and Distrobox for Fedora/Arch/Ubuntu app support..."
        sudo apt-get update
        sudo apt-get install -y --no-install-recommends podman distrobox
        echo ""
        echo "Distrobox is ready! Example:"
        echo "  distrobox create --name fedora --image fedora:latest"
        echo "  distrobox enter fedora"
        echo "  distrobox-export --app <app-name>"
    '
}

pin_appimage() {
    local src="$1"
    local base
    base=$(basename "$src")
    local name="${base%.*}"
    local app_dir="$HOME/Applications"
    mkdir -p "$app_dir"
    local dst="$app_dir/$base"
    if [[ "$(realpath "$src")" != "$(realpath -m "$dst")" ]]; then
        cp -n "$src" "$dst" 2>/dev/null || true
    fi
    chmod +x "$dst" 2>/dev/null || true

    local desktop_file="$CF_APP_DIR/appimage-${name,,}.desktop"
    if [[ ! -f "$desktop_file" ]]; then
        cat > "$desktop_file" <<EOF
[Desktop Entry]
Type=Application
Name=${name}
Exec="${dst}" %U
Icon=application-x-executable
Categories=Utility;
Terminal=false
EOF
        update-desktop-database "$CF_APP_DIR" 2>/dev/null || true
    fi
}

if [[ "${1:-}" == "--setup" ]]; then
    setup_linux
    exit 0
fi

if [[ "${1:-}" == "--setup-distrobox" ]]; then
    setup_distrobox
    exit 0
fi

TARGET="$1"
shift
if [[ "$TARGET" == file://* ]]; then
    TARGET=$(python3 -c 'import sys, urllib.parse; print(urllib.parse.unquote(urllib.parse.urlparse(sys.argv[1]).path))' "$TARGET" 2>/dev/null || echo "${TARGET#file://}")
fi
LOWER="${TARGET,,}"

case "$LOWER" in
    *.appimage)
        chmod +x "$TARGET" 2>/dev/null || true
        pin_appimage "$TARGET" || true
        if [[ -e /dev/fuse ]]; then
            "$TARGET" "$@" || exec "$TARGET" --appimage-extract-and-run "$@"
        else
            exec "$TARGET" --appimage-extract-and-run "$@"
        fi
        ;;
    appstream:*)
        APP_ID="${TARGET#appstream://}"
        APP_ID="${APP_ID#appstream:}"
        APP_ID="${APP_ID#/}"
        APP_ID="${APP_ID%/}"
        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo 2>/dev/null || true
        cf_run_in_terminal "Install from Gleam Store: ${APP_ID}" bash -c '
            set -euo pipefail
            echo "Installing $1 from Flathub..."
            flatpak install --user -y flathub "$1"
            update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
            echo ""
            echo "Installed! Press the Windows key (Spotlight) or open Launchpad to run it."
        ' _ "$APP_ID"
        ;;
    *.flatpakref|*.flatpak)
        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo 2>/dev/null || true
        cf_run_in_terminal "Install Flatpak App: $(basename "$TARGET")" bash -c '
            set -euo pipefail
            echo "Installing $(basename "$1")..."
            flatpak install --user -y "$1"
            update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
            echo ""
            echo "Installed! Press the Windows key (Spotlight) or open Launchpad to run it."
        ' _ "$(realpath "$TARGET")"
        ;;
    *.deb)
        cf_run_in_terminal "Install Debian Package: $(basename "$TARGET")" bash -c '
            set -euo pipefail
            echo "Installing $(basename "$1")..."
            echo "Note: Your login password will display as **** when typing."
            sudo apt-get update -qq || true
            sudo apt-get install -y "$1"
            echo ""
            echo "Installed successfully! You can now launch it from Spotlight (Win key) or Launchpad."
        ' _ "$(realpath "$TARGET")"
        ;;
    *.rpm)
        if command -v distrobox >/dev/null 2>&1; then
            cf_run_in_terminal "Install RPM via Distrobox" bash -c '
                set -euo pipefail
                distrobox list | grep -q fedora || distrobox create --yes --name fedora --image fedora:latest
                distrobox enter fedora -- sudo dnf install -y "$1"
            ' _ "$(realpath "$TARGET")"
        else
            cf_run_in_terminal "Extract RPM Package: $(basename "$TARGET")" bash -c '
                set -euo pipefail
                out_dir="$HOME/Downloads/$(basename "$1" .rpm)-extracted"
                mkdir -p "$out_dir"
                (cd "$out_dir" && rpm2cpio "$1" | cpio -idmv)
                echo ""
                echo "Extracted to: $out_dir"
                echo "Tip: For full Fedora RPM install, run: gleam enable distrobox"
                xdg-open "$out_dir" >/dev/null 2>&1 || true
            ' _ "$(realpath "$TARGET")"
        fi
        ;;
    *.sh|*.run|*.bin)
        chmod +x "$TARGET" 2>/dev/null || true
        cf_run_in_terminal "Run Installer / Script: $(basename "$TARGET")" "$TARGET" "$@"
        ;;
    *.jar)
        if command -v java >/dev/null 2>&1; then
            exec java -jar "$TARGET" "$@"
        else
            cf_run_in_terminal "Install Java Runtime & Launch $(basename "$TARGET")" bash -c '
                set -euo pipefail
                echo "Installing Java Runtime (default-jre)..."
                sudo apt-get update -qq
                sudo apt-get install -y --no-install-recommends default-jre
                echo "Launching $(basename "$1")..."
                exec java -jar "$1"
            ' _ "$(realpath "$TARGET")"
        fi
        ;;
    *)
        exec xdg-open "$TARGET"
        ;;
esac
