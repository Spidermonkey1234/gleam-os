#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.3 — Native Linux App Handler (.AppImage, .flatpakref, appstream://, .deb, .rpm, .jar, .sh)

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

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
        sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends podman distrobox
        echo ""
        echo "Distrobox is ready! Example:"
        echo "  distrobox create --name fedora --image fedora:latest"
        echo "  distrobox enter fedora"
        echo "  distrobox-export --app <app-name>"
    '
}

pin_appimage() {
    local src="$1"
    local base name slug app_dir dst esc_dst desktop_file
    base=$(basename -- "$src")
    name="${base%.*}"
    slug=$(printf '%s' "${name,,}" | tr -cs 'a-z0-9._-' '-' | sed 's/^-//; s/-$//')
    [[ -n "$slug" ]] || slug="app"
    app_dir="$HOME/Applications"
    mkdir -p "$app_dir"
    dst="$app_dir/$base"
    if [[ "$(realpath "$src")" != "$(realpath -m "$dst")" ]]; then
        cp -u "$src" "$dst" 2>/dev/null || true
    fi
    chmod +x "$dst" 2>/dev/null || true

    # Escape Freedesktop Exec= double-quoted specials (\, ", `, $, %)
    esc_dst="${dst//\\/\\\\}"
    esc_dst="${esc_dst//\"/\\\"}"
    esc_dst="${esc_dst//\`/\\\`}"
    esc_dst="${esc_dst//\$/\\\$}"
    esc_dst="${esc_dst//%/%%}"

    desktop_file="$CF_APP_DIR/appimage-${slug}.desktop"
    cat > "$desktop_file" <<EOF
[Desktop Entry]
Type=Application
Name=${name}
Exec=/usr/bin/cf-compat run "${esc_dst}" %u
Icon=application-x-executable
Categories=Utility;
Terminal=false
EOF
    update-desktop-database "$CF_APP_DIR" 2>/dev/null || true
}

if [[ "${1:-}" == "--setup" ]]; then
    setup_linux
    exit 0
fi

if [[ "${1:-}" == "--setup-distrobox" ]]; then
    setup_distrobox
    exit 0
fi

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Usage: $0 [--setup | --setup-distrobox | <target>]" >&2
    exit 1
fi

TARGET=$(cf_decode_uri "$1")
shift
LOWER="${TARGET,,}"

case "$LOWER" in
    *.appimage)
        if [[ ! -f "$TARGET" ]]; then
            cf_notify "AppImage Error" "File not found: $(basename -- "$TARGET")"
            exit 1
        fi
        ABS_TARGET=$(realpath "$TARGET")
        chmod +x "$ABS_TARGET" 2>/dev/null || true
        pin_appimage "$ABS_TARGET" || true
        if [[ -e /dev/fuse ]]; then
            # Only fallback to --appimage-extract-and-run if FUSE fails immediately (<3s)!
            start_ts=$(date +%s)
            err_log=$(mktemp "${XDG_RUNTIME_DIR:-/tmp}/gleam-appimage.XXXXXX")
            set +e
            "$ABS_TARGET" "$@" 2>"$err_log"
            rc=$?
            set -e
            elapsed=$(( $(date +%s) - start_ts ))
            if [[ "$rc" -ne 0 && "$elapsed" -lt 3 ]] && grep -qiE 'fuse|dlopen|libfuse|mount' "$err_log" 2>/dev/null; then
                rm -f "$err_log"
                exec "$ABS_TARGET" --appimage-extract-and-run "$@"
            fi
            rm -f "$err_log"
            exit "$rc"
        else
            exec "$ABS_TARGET" --appimage-extract-and-run "$@"
        fi
        ;;
    appstream:*)
        # Case-insensitive strip of appstream:// or appstream:
        APP_ID=$(printf '%s' "$TARGET" | sed -E 's/^[Aa][Pp][Pp][Ss][Tt][Rr][Ee][Aa][Mm]:(\/\/)?//; s|^/||; s|/$||')
        if ! [[ "$APP_ID" =~ ^[A-Za-z0-9._-]+$ ]]; then
            cf_notify "Invalid App ID" "Refused invalid appstream identifier."
            exit 1
        fi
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
        cf_run_in_terminal "Install Flatpak App: $(basename -- "$TARGET")" bash -c '
            set -euo pipefail
            echo "Installing $(basename -- "$1")..."
            flatpak install --user -y "$1"
            update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
            echo ""
            echo "Installed! Press the Windows key (Spotlight) or open Launchpad to run it."
        ' _ "$(realpath "$TARGET")"
        ;;
    *.deb)
        cf_run_in_terminal "Install Debian Package: $(basename -- "$TARGET")" bash -c '
            set -euo pipefail
            echo "Installing $(basename -- "$1")..."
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
                distrobox list 2>/dev/null | grep -qw fedora || distrobox create --yes --name fedora --image fedora:latest
                distrobox enter fedora -- sudo dnf install -y "$1"
                echo ""
                echo "Installed inside Fedora Distrobox! To add an icon to GleamOS Launchpad, run:"
                echo "  distrobox enter fedora -- distrobox-export --app <app-name>"
            ' _ "$(realpath "$TARGET")"
        else
            cf_run_in_terminal "Extract RPM Package: $(basename -- "$TARGET")" bash -c '
                set -euo pipefail
                out_dir="$HOME/Downloads/$(basename -- "$1" .rpm)-extracted"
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
        ABS_TARGET=$(realpath "$TARGET")
        chmod +x "$ABS_TARGET" 2>/dev/null || true
        cf_run_in_terminal "Run Installer / Script: $(basename -- "$ABS_TARGET")" bash -c '
            cd "$(dirname "$1")"
            exec "$@"
        ' _ "$ABS_TARGET" "$@"
        ;;
    *.jar)
        ABS_TARGET=$(realpath "$TARGET")
        if command -v java >/dev/null 2>&1; then
            exec java -jar "$ABS_TARGET" "$@"
        else
            cf_run_in_terminal "Install Java Runtime & Launch $(basename -- "$ABS_TARGET")" bash -c '
                set -euo pipefail
                echo "Installing Java Runtime (default-jre)..."
                sudo apt-get update -qq
                sudo apt-get install -y --no-install-recommends default-jre
                echo "Launching $(basename -- "$1")..."
                exec java -jar "$1"
            ' _ "$ABS_TARGET"
        fi
        ;;
    *)
        exec xdg-open "$TARGET"
        ;;
esac
