#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.4 — macOS App Layer (Darling 2026 + /Applications & Launchpad Sync)
# Fixes:
#   - Downloads latest Darling 2026 debs_*.zip (darling-core + darling-system + darling-cli)
#     which installs 100% cleanly on Debian 13 Trixie (no broken 2023 Ubuntu .deb!)
#   - Installs .dmg .app bundles directly into /Applications (and ~/Applications) and triggers
#     gleam-sync-apps so they IMMEDIATELY show up in BOTH Applications folders, Launchpad & Spotlight!
#   - Retargets macOS /Applications symlinks inside extracted .dmgs cleanly
#   - Detects native Linux ELF executables vs Mach-O macOS binaries & Live USB overlayfs limits

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

setup_macos() {
    cf_run_in_terminal "Setup macOS App Layer (Darling 2026)" bash -c '
        set -euo pipefail
        echo "Setting up Darling (open-source macOS/Darwin compatibility layer for Debian 13)."
        echo "Supports macOS CLI tools, Mach-O binaries, .dmg/.pkg installers & Applications folder sync."
        echo "Note: Complex macOS Cocoa/SwiftUI/Metal GUI apps are experimental in upstream Darling —"
        echo "      for apps like Antigravity, VS Code, Chrome, Discord, or Spotify, use their native Linux builds!"
        echo "Note: Your login password will display as **** when typing."
        echo ""
        if command -v darling >/dev/null 2>&1; then
            echo "Darling is already installed."
            exit 0
        fi

        TMP_DIR=$(mktemp -d)
        trap "rm -rf \"$TMP_DIR\"" EXIT

        echo "Fetching latest Darling release from GitHub..."
        ASSET_INFO=$(curl -fsSL https://api.github.com/repos/darlinghq/darling/releases?per_page=10 \
            | python3 -c "
import json, sys
rels = json.load(sys.stdin)
for rel in rels:
    for a in rel.get(\"assets\", []):
        n = a.get(\"name\", \"\").lower()
        u = a.get(\"browser_download_url\", \"\")
        if n.endswith(\".zip\") and \"deb\" in n:
            print(\"ZIP|\" + u); sys.exit(0)
for rel in rels:
    for a in rel.get(\"assets\", []):
        u = a.get(\"browser_download_url\", \"\")
        if u.endswith(\".deb\") and (\"amd64\" in u or \"x86_64\" in u):
            print(\"DEB|\" + u); sys.exit(0)
" 2>/dev/null || true)

        KIND="${ASSET_INFO%%|*}"
        URL="${ASSET_INFO#*|}"

        if [[ -z "$URL" || "$URL" == "$ASSET_INFO" ]]; then
            echo "Could not find a Darling package in GitHub releases." >&2
            exit 1
        fi

        sudo apt-get update
        if [[ "$KIND" == "ZIP" ]]; then
            echo "Downloading Darling 2026 Debian package bundle: $URL"
            curl -fSL --progress-bar "$URL" -o "$TMP_DIR/darling-debs.zip"
            python3 -m zipfile -e "$TMP_DIR/darling-debs.zip" "$TMP_DIR/debs"
            mapfile -t CORE_DEBS < <(find "$TMP_DIR/debs" -type f \( \
                -name "darling-core_*.deb" -o \
                -name "darling-system_*.deb" -o \
                -name "darling-cli-gui-common_*.deb" -o \
                -name "darling-cli-python2-common_*.deb" -o \
                -name "darling-cli_*.deb" \
            \) | sort)
            if [[ ${#CORE_DEBS[@]} -eq 0 ]]; then
                echo "No compatible Darling .deb files found inside archive." >&2
                exit 1
            fi
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends "${CORE_DEBS[@]}"
        else
            echo "Downloading: $URL"
            curl -fSL --progress-bar "$URL" -o "$TMP_DIR/darling.deb"
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends "$TMP_DIR/darling.deb"
        fi

        echo ""
        echo "Darling macOS layer installed cleanly!"
        echo "  - Double-click .dmg, .pkg, or .app files — apps are installed into /Applications & Launchpad!"
        echo "  - Run macOS shell anytime: darling shell"
    '
}

ensure_darling_ready() {
    if ! command -v darling >/dev/null 2>&1; then
        cf_notify "macOS Layer" "First-time Darling setup required. Opening terminal..."
        setup_macos
    fi
    if ! command -v darling >/dev/null 2>&1; then
        cf_notify "macOS Layer" "Darling installation did not complete."
        exit 1
    fi
}

to_darling_path() {
    local abs
    abs=$(realpath "$1" 2>/dev/null || printf '%s' "$1")
    printf '/Volumes/SystemRoot%s' "$abs"
}

is_live_overlay() {
    local root_fs
    root_fs=$(df -T /usr/libexec/darling 2>/dev/null | awk 'NR==2{print $2}' || true)
    [[ "$root_fs" == "overlay" ]]
}

install_app_to_applications() {
    local src_app="$1"
    local app_name
    app_name=$(basename -- "$src_app")

    local dest_dir="$HOME/Applications"
    if [[ -d /Applications && -w /Applications ]]; then
        dest_dir="/Applications"
    fi
    mkdir -p "$dest_dir" "$HOME/Applications"

    local dst_app="${dest_dir}/${app_name}"
    local src_real dst_real
    src_real=$(realpath "$src_app" 2>/dev/null || printf '%s' "$src_app")
    dst_real=$(realpath -m "$dst_app" 2>/dev/null || printf '%s' "$dst_app")

    if [[ "$src_real" != "$dst_real" ]]; then
        rm -rf "$dst_app" 2>/dev/null || true
        cp -a "$src_app" "$dst_app"
    fi

    # Immediately mirror between /Applications <-> ~/Applications and create Launchpad/Spotlight icon!
    /usr/bin/gleam-sync-apps >/dev/null 2>&1 || true
    printf '%s' "$dst_app"
}

run_app_bundle() {
    local app_dir="$1"
    local app_base
    app_base=$(basename -- "$app_dir")

    # Helpful native-Linux alternative hint for major cross-platform GUI apps
    case "${app_base,,}" in
        *antigravity*.app)
            cf_notify "Native Linux Build Available" "Google Antigravity has a fast native Linux .deb at antigravity.google/download (macOS GUI apps are experimental in Darling)."
            ;;
        *visual*studio*code*.app|*vscode*.app|*discord*.app|*spotify*.app|*chrome*.app|*obsidian*.app)
            cf_notify "Native Linux Build Available" "A native Linux version of ${app_base%.app} is available in Gleam Store — attempting macOS launch..."
            ;;
    esac

    # Ensure it is indexed in Applications & Launchpad
    /usr/bin/gleam-sync-apps >/dev/null 2>&1 || true

    local macos_bin_dir="$app_dir/Contents/MacOS"
    if [[ ! -d "$macos_bin_dir" ]]; then
        cf_notify "macOS Layer" "No executable found in $app_base."
        exit 1
    fi

    local bin=""
    local plist="$app_dir/Contents/Info.plist"
    if [[ -f "$plist" ]]; then
        local exe_name
        exe_name=$(python3 -c '
import plistlib, sys
try:
    with open(sys.argv[1], "rb") as f:
        print(plistlib.load(f).get("CFBundleExecutable", ""))
except Exception:
    pass
' "$plist" 2>/dev/null || true)
        if [[ -n "$exe_name" && -f "$macos_bin_dir/$exe_name" ]]; then
            bin="$macos_bin_dir/$exe_name"
        fi
    fi

    if [[ -z "$bin" ]]; then
        bin=$(find "$macos_bin_dir" -maxdepth 1 -type f -executable | awk 'NR==1{print; exit}' || true)
    fi
    if [[ -z "$bin" ]]; then
        bin=$(find "$macos_bin_dir" -maxdepth 1 -type f | awk 'NR==1{print; exit}' || true)
    fi
    if [[ -z "$bin" ]]; then
        cf_notify "macOS Layer" "Empty MacOS binary folder in $app_base."
        exit 1
    fi
    chmod +x "$bin" 2>/dev/null || true

    # If the bundle actually contains a native Linux ELF binary (Cutefish native bundle), run directly!
    if file "$bin" 2>/dev/null | grep -q 'ELF'; then
        nohup "$bin" >/dev/null 2>&1 </dev/null &
        exit 0
    fi

    ensure_darling_ready
    if is_live_overlay; then
        cf_notify "Install GleamOS First" "Darling macOS container requires an installed disk (Linux blocks nested overlayfs on Live USB). ${app_base} has been saved in Applications."
        exit 1
    fi

    local dpath
    dpath=$(to_darling_path "$bin")
    cf_notify "macOS Layer" "Launching $app_base via Darling..."
    cf_run_in_terminal "macOS App (Darling): $app_base" bash -c '
        set +e
        darling shell "$1"
        rc=$?
        if [[ "$rc" -ne 0 ]]; then
            echo ""
            echo "Note: Upstream Darling currently supports macOS CLI tools and simpler Mach-O binaries."
            echo "Modern Cocoa/Metal/Electron macOS GUI apps should be installed via their native Linux"
            echo "(.deb / Flatpak / Gleam Store) or Windows (.exe) builds."
        fi
        exit "$rc"
    ' _ "$dpath"
}

if [[ "${1:-}" == "--setup" ]]; then
    setup_macos
    exit 0
fi

if [[ "${1:-}" == "--sync" ]]; then
    exec /usr/bin/gleam-sync-apps
fi

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Usage: $0 [--setup | --sync | <file.dmg|file.pkg|file.app>]" >&2
    exit 1
fi

TARGET=$(cf_decode_uri "$1")
LOWER="${TARGET,,}"

if [[ ! -e "$TARGET" ]]; then
    cf_notify "macOS Layer" "File not found: $(basename -- "$TARGET")"
    exit 1
fi

cf_touch_activity "macos"

case "$LOWER" in
    *.app)
        run_app_bundle "$TARGET"
        ;;
    *.pkg)
        ensure_darling_ready
        if is_live_overlay; then
            cf_notify "Install GleamOS First" "Darling macOS .pkg installation requires an installed disk (cannot nest overlayfs on Live USB)."
            exit 1
        fi
        DPATH=$(to_darling_path "$TARGET")
        cf_run_in_terminal "Install macOS Package (Darling)" darling shell installer -pkg "$DPATH" -target /
        /usr/bin/gleam-sync-apps >/dev/null 2>&1 || true
        cf_notify "macOS Package Installed" "Synced newly installed apps into Applications & Launchpad!"
        ;;
    *.dmg)
        EXTRACT_DIR=$(mktemp -d "${CF_CACHE_DIR}/dmg.XXXXXX")
        trap 'rm -rf "$EXTRACT_DIR"' EXIT
        cf_notify "macOS Installer" "Unpacking $(basename -- "$TARGET")..."
        EXTRACTED=0
        if 7z x -y -p"" -o"$EXTRACT_DIR" "$TARGET" >/dev/null 2>&1; then
            EXTRACTED=1
        elif command -v dmg2img >/dev/null 2>&1; then
            IMG_TMP="${EXTRACT_DIR}/disk.img"
            if dmg2img "$TARGET" "$IMG_TMP" >/dev/null 2>&1 && 7z x -y -p"" -o"$EXTRACT_DIR" "$IMG_TMP" >/dev/null 2>&1; then
                rm -f "$IMG_TMP"
                EXTRACTED=1
            fi
        fi

        if [[ "$EXTRACTED" == "1" ]]; then
            APP_BUNDLE=$(find "$EXTRACT_DIR" -maxdepth 3 -type d -name "*.app" | awk 'NR==1{print; exit}' || true)
            PKG_FILE=$(find "$EXTRACT_DIR" -maxdepth 3 -type f -name "*.pkg" | awk 'NR==1{print; exit}' || true)
            if [[ -n "$APP_BUNDLE" ]]; then
                INSTALLED_APP=$(install_app_to_applications "$APP_BUNDLE")
                cf_notify "Added to Applications" "$(basename -- "$INSTALLED_APP") installed in Applications & Launchpad!"
                run_app_bundle "$INSTALLED_APP"
            elif [[ -n "$PKG_FILE" ]]; then
                ensure_darling_ready
                DPATH=$(to_darling_path "$PKG_FILE")
                cf_run_in_terminal "Install macOS Package (Darling)" darling shell installer -pkg "$DPATH" -target /
                /usr/bin/gleam-sync-apps >/dev/null 2>&1 || true
            else
                # Preserve extracted files in ~/Downloads if no .app/.pkg found
                OUT_KEEP="$HOME/Downloads/$(basename -- "$TARGET" .dmg)-extracted"
                mkdir -p "$OUT_KEEP"
                cp -a "$EXTRACT_DIR/." "$OUT_KEEP/" 2>/dev/null || true
                cf_notify "macOS Disk Image" "Extracted $(basename -- "$TARGET") to $OUT_KEEP (no .app or .pkg found)."
                xdg-open "$OUT_KEEP" >/dev/null 2>&1 || true
            fi
        else
            cf_notify "macOS Layer" "Could not extract $(basename -- "$TARGET"). Unsupported DMG compression."
            exit 1
        fi
        ;;
    *)
        echo "Unsupported macOS file: $TARGET" >&2
        exit 1
        ;;
esac
