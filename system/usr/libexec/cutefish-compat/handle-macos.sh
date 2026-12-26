#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.2 — macOS App Layer (Darling Preview)
# Fixes: Removes missing `jq` dependency (uses built-in python3) + full file:// URI decoding.

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

setup_macos() {
    cf_run_in_terminal "Setup macOS App Layer (Darling — Preview)" bash -c '
        set -euo pipefail
        echo "Setting up Darling (open-source macOS/Darwin translation layer — Preview)."
        echo "Note: macOS CLI tools and simpler apps work best; complex Cocoa/Metal GUI apps are experimental."
        echo "Note: Your login password will display as **** when typing."
        echo ""
        if command -v darling >/dev/null 2>&1; then
            echo "Darling is already installed."
            exit 0
        fi

        TMP_DIR=$(mktemp -d)
        trap "rm -rf \"$TMP_DIR\"" EXIT

        echo "Checking latest Darling Debian release on GitHub..."
        DEB_URL=$(curl -fsSL https://api.github.com/repos/darlinghq/darling/releases \
            | python3 -c "
import json, sys
for rel in json.load(sys.stdin):
    for a in rel.get(\"assets\", []):
        u = a.get(\"browser_download_url\", \"\")
        if u.endswith(\".deb\") and (\"amd64\" in u or \"x86_64\" in u):
            print(u); sys.exit(0)
" 2>/dev/null || true)

        if [[ -n "$DEB_URL" ]]; then
            echo "Downloading: $DEB_URL"
            curl -fSL --progress-bar "$DEB_URL" -o "$TMP_DIR/darling.deb"
            sudo apt-get update
            sudo apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends "$TMP_DIR/darling.deb"
            echo ""
            echo "Darling Preview installed! Double-click .dmg or .pkg files, or run: darling shell"
        else
            echo "No prebuilt amd64 .deb asset found in Darling GitHub releases."
            echo "Check https://github.com/darlinghq/darling/releases for updated Debian builds."
            exit 1
        fi
    '
}

ensure_darling_ready() {
    if ! command -v darling >/dev/null 2>&1; then
        cf_notify "macOS Layer (Preview)" "First-time Darling setup required. Opening terminal..."
        setup_macos
    fi
}

run_app_bundle() {
    local app_dir="$1"
    local macos_bin_dir="$app_dir/Contents/MacOS"
    if [[ ! -d "$macos_bin_dir" ]]; then
        cf_notify "macOS Layer (Preview)" "No executable found in $(basename "$app_dir")."
        exit 1
    fi
    local bin
    bin=$(find "$macos_bin_dir" -maxdepth 1 -type f -executable | head -n 1 || true)
    if [[ -z "$bin" ]]; then
        bin=$(find "$macos_bin_dir" -maxdepth 1 -type f | head -n 1 || true)
    fi
    if [[ -z "$bin" ]]; then
        cf_notify "macOS Layer (Preview)" "Empty MacOS binary folder in $(basename "$app_dir")."
        exit 1
    fi
    chmod +x "$bin" 2>/dev/null || true
    cf_notify "macOS Layer (Preview)" "Launching $(basename "$app_dir") via Darling (experimental)..."
    cf_run_in_terminal "macOS App (Darling Preview): $(basename "$app_dir")" darling shell "$bin"
}

if [[ "${1:-}" == "--setup" ]]; then
    setup_macos
    exit 0
fi

TARGET="$1"
if [[ "$TARGET" == file://* ]]; then
    TARGET=$(python3 -c 'import sys, urllib.parse; print(urllib.parse.unquote(urllib.parse.urlparse(sys.argv[1]).path))' "$TARGET" 2>/dev/null || echo "${TARGET#file://}")
fi
LOWER="${TARGET,,}"

ensure_darling_ready
cf_touch_activity "macos"

case "$LOWER" in
    *.app)
        run_app_bundle "$TARGET"
        ;;
    *.pkg)
        cf_run_in_terminal "Install macOS Package (Preview)" darling shell installer -pkg "$TARGET" -target /
        ;;
    *.dmg)
        EXTRACT_DIR="$CF_CACHE_DIR/extract/$(basename "$TARGET" .dmg)"
        rm -rf "$EXTRACT_DIR"
        mkdir -p "$EXTRACT_DIR"
        cf_notify "macOS Layer (Preview)" "Extracting $(basename "$TARGET")..."
        if 7z x -y -o"$EXTRACT_DIR" "$TARGET" >/dev/null 2>&1; then
            APP_BUNDLE=$(find "$EXTRACT_DIR" -maxdepth 3 -type d -name "*.app" | head -n 1 || true)
            PKG_FILE=$(find "$EXTRACT_DIR" -maxdepth 3 -type f -name "*.pkg" | head -n 1 || true)
            if [[ -n "$APP_BUNDLE" ]]; then
                run_app_bundle "$APP_BUNDLE"
            elif [[ -n "$PKG_FILE" ]]; then
                cf_run_in_terminal "Install macOS Package (Preview)" darling shell installer -pkg "$PKG_FILE" -target /
            else
                cf_notify "macOS Layer (Preview)" "Extracted $(basename "$TARGET") to $EXTRACT_DIR (no .app or .pkg found)."
                xdg-open "$EXTRACT_DIR" >/dev/null 2>&1 || true
            fi
        else
            cf_notify "macOS Layer (Preview)" "Could not extract $(basename "$TARGET"). Unsupported DMG compression."
            exit 1
        fi
        ;;
    *)
        echo "Unsupported macOS file: $TARGET" >&2
        exit 1
        ;;
esac
