#!/usr/bin/env bash
# GleamOS OTA Release Packager (3-second workflow!)
# Usage: bash build-gleam-update.sh <version> "<release notes>" [--publish]
# Outputs to D:\cutefish-flow\updates\:
#   - manifest.json                  (upload to GitHub Releases)
#   - gleam-update-latest.tar.gz     (upload to GitHub Releases)
#   - gleam-os-<version>.gleamupdate (offline 1-click USB/Downloads file!)
set -euo pipefail

VER="${1:-1.1.0}"
NOTES="${2:-GleamOS 1.1 Ultimate Edition — Pure-C gleamd hotkey daemon, 12 4K wallpapers (including Aurora Fjord), Clipboard History (Win+V), Web Apps Studio, First-Boot Welcome, Live RAM Flex Card (Win+B), 1-Click Update Rollback, Game Boost (Win+G), Smart Screenshots (Win+Shift+S), zero-driver Wi-Fi printing & full codecs.}"
SRC="/mnt/d/cutefish-flow/iso/config/includes.chroot"
OUT="/mnt/d/cutefish-flow/updates"
mkdir -p "$OUT"

# Update version file cleanly before packaging
printf '%s\n' "$VER" > "$SRC/etc/gleam/version"

TAR_NAME="gleam-update-latest.tar.gz"
OFFLINE_NAME="gleam-os-${VER}.gleamupdate"

echo "=== Packaging GleamOS v${VER} OTA Update (clean Linux 0755/0644 permissions) ==="
STAGE=$(mktemp -d /tmp/gleam-ota-stage.XXXXXX)
trap 'rm -rf "$STAGE"' EXIT
rsync -a "$SRC/etc" "$SRC/usr" "$STAGE/"
find "$STAGE" -type d -exec chmod 0755 {} +
find "$STAGE" -type f -exec chmod 0644 {} +
chmod 0440 "$STAGE/etc/sudoers.d/"* 2>/dev/null || true
chmod 0755 "$STAGE/usr/bin/"* "$STAGE/usr/libexec/cutefish-compat/"* "$STAGE/usr/lib/systemd/system-sleep/"* 2>/dev/null || true
find "$STAGE/etc" "$STAGE/usr/bin" "$STAGE/usr/lib/systemd" "$STAGE/usr/share/applications" -type f -exec sed -i 's/\r$//' {} + 2>/dev/null || true
find "$STAGE/usr/libexec/cutefish-compat" -type f -name '*.sh' -exec sed -i 's/\r$//' {} + 2>/dev/null || true
tar -C "$STAGE" --owner=0 --group=0 -czf "$OUT/$TAR_NAME" etc usr
cp -f "$OUT/$TAR_NAME" "$OUT/$OFFLINE_NAME"

SHA=$(sha256sum "$OUT/$TAR_NAME" | awk '{print $1}')
SIZE_MB=$(du -h "$OUT/$TAR_NAME" | awk '{print $1}')

python3 - "$OUT/manifest.json" "$VER" "$SHA" "$TAR_NAME" "$NOTES" <<'PY'
import json, sys
out, ver, sha, tar, notes = sys.argv[1:6]
manifest = {
    "version": ver,
    "tarball": tar,
    "sha256": sha,
    "notes": notes,
    "packages": [
        "earlyoom", "gamemode", "lz4", "locales", "gettext-base",
        "wl-clipboard", "bc",
        "thermald", "irqbalance", "mesa-vulkan-drivers",
        "firmware-linux-free", "firmware-misc-nonfree", "firmware-iwlwifi",
        "firmware-realtek", "firmware-atheros", "firmware-amd-graphics",
        "intel-microcode", "amd64-microcode",
        "wine", "cabextract", "dxvk", "winetricks", "winbind", "flatpak", "libfuse2t64", "fuse3",
        "ntfs-3g", "exfatprogs", "alsa-ucm-conf", "firmware-sof-signed", "wvkbd", "xclip",
        "spice-vdagent", "qemu-guest-agent", "open-vm-tools", "mdadm",
        "cups", "avahi-daemon", "ipp-usb",
        "gstreamer1.0-plugins-good", "gstreamer1.0-plugins-bad",
        "gstreamer1.0-plugins-ugly", "gstreamer1.0-libav",
        "ffmpeg", "libspa-0.2-bluetooth",
        "fonts-liberation", "fonts-crosextra-carlito", "papirus-icon-theme",
        "7zip", "unzip", "unrar-free", "zstd", "xz-utils", "bzip2",
        "rpm2cpio", "cpio", "libarchive-tools", "squashfs-tools"
    ]
}
with open(out, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
PY

echo "PACKAGED:"
echo "  $OUT/manifest.json"
echo "  $OUT/$TAR_NAME ($SIZE_MB, SHA-256: $SHA)"
echo "  $OUT/$OFFLINE_NAME (offline double-click update)"

# Auto-publish to GitHub Releases if --publish is passed (includes ISO + SHA-256!)
if [[ "${3:-}" == "--publish" ]]; then
    REPO="Spidermonkey1234/gleam-os"
    ISO_DIR="/mnt/d/cutefish-flow/out"
    ASSETS=("$OUT/manifest.json" "$OUT/$TAR_NAME")
    if [[ -f "$ISO_DIR/gleam-os-${VER}-amd64.iso" ]]; then
        ASSETS+=("$ISO_DIR/gleam-os-${VER}-amd64.iso")
        [[ -f "$ISO_DIR/gleam-os-${VER}-amd64.iso.sha256" ]] && ASSETS+=("$ISO_DIR/gleam-os-${VER}-amd64.iso.sha256")
    fi
    echo "=== Publishing v${VER} to GitHub Releases (${REPO}) ==="
    gh release delete "v${VER}" --repo "$REPO" --yes 2>/dev/null || true
    gh release create "v${VER}" \
        "${ASSETS[@]}" \
        --repo "$REPO" \
        --title "GleamOS ${VER} — Ultimate Edition" \
        --notes "$NOTES" \
        --latest
    echo "PUBLISHED_TO_GITHUB_OK"
fi
echo "OTA_PACKAGE_OK"
