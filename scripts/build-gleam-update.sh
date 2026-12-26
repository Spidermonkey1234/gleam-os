#!/usr/bin/env bash
# GleamOS 1.2.3 Signed OTA Release Packager (Ed25519 + SHA-256)
# Usage: bash build-gleam-update.sh <version> "<release notes>" [--publish]
# Outputs to D:\cutefish-flow\updates\:
#   - manifest.json                  (SHA-256 + Ed25519 signature)
#   - gleam-update-latest.tar.gz     (clean installed-system OTA payload)
#   - gleam-os-<version>.gleamupdate (offline 1-click USB/Downloads file)
set -euo pipefail

VER="${1:-1.2.3}"
NOTES="${2:-GleamOS 1.2.3 Rock-Solid Release — Ed25519 signed OTAs, APT pinning (fixes Cutefish 1.0 revert), compact 50 MB initrd (fixes BIOS kernel panic), multi-monitor & fast-shutdown live wallpapers, native Cutefish clipboard with image thumbnails, Win+L lock screen, fixed Store search & web apps, fixed Wine/Waydroid/macOS/Archive compat layers, ASUS X515MA mic quirk, legacy NVIDIA 8600M GT & Chromium Google sign-in fixes.}"
SRC="/mnt/d/cutefish-flow/iso/config/includes.chroot"
OUT="/mnt/d/cutefish-flow/updates"
SIGN_KEY="/root/.gleam-keys/ota-signing-ed25519.key"
mkdir -p "$OUT"

# Update version file cleanly before packaging
printf '%s\n' "$VER" > "$SRC/etc/gleam/version"

TAR_NAME="gleam-update-latest.tar.gz"
OFFLINE_NAME="gleam-os-${VER}.gleamupdate"

echo "=== Packaging GleamOS v${VER} Signed OTA Update ==="
STAGE=$(mktemp -d /tmp/gleam-ota-stage.XXXXXX)
trap 'rm -rf "$STAGE"' EXIT

# Copy system files while EXCLUDING live-USB-only, security-sensitive live policies, and obsolete files!
rsync -a \
    --exclude='etc/xdg/autostart/cutefish-installer.desktop' \
    --exclude='usr/share/applications/cutefish-installer.desktop' \
    --exclude='usr/share/polkit-1/actions/org.cutefish.installer.policy' \
    --exclude='etc/apt/apt.conf.d/99-cutefish-live-clock.conf' \
    --exclude='usr/lib/live' \
    --exclude='usr/libexec/cutefish-compat/__pycache__' \
    --exclude='usr/libexec/cutefish-compat/spotlight-hotkey-daemon.py' \
    --exclude='etc/sddm.conf.d' \
    --exclude='etc/skel/.config/kcminputrc' \
    --exclude='etc/xdg/autostart/gleamd.desktop' \
    --exclude='etc/xdg/autostart/gleam-clip-watch.desktop' \
    --exclude='usr/lib/systemd/user/gleam-clipboard.service' \
    --exclude='usr/libexec/cutefish-compat/gleam-clip-*' \
    --exclude='usr/share/applications/gleam-clip.desktop' \
    "$SRC/etc" "$SRC/usr" "$STAGE/"

# Strip CRLF FIRST (before restricting permissions like 0440 on sudoers.d!)
find "$STAGE/etc" "$STAGE/usr/bin" "$STAGE/usr/lib/systemd" "$STAGE/usr/share/applications" -type f -exec sed -i 's/\r$//' {} + 2>/dev/null || true
find "$STAGE/usr/libexec/cutefish-compat" -type f -name '*.sh' -exec sed -i 's/\r$//' {} + 2>/dev/null || true

# Apply clean strict Linux permissions
find "$STAGE" -type d -exec chmod 0755 {} +
find "$STAGE" -type f -exec chmod 0644 {} +
if [[ -d "$STAGE/etc/sudoers.d" ]]; then
    chmod 0750 "$STAGE/etc/sudoers.d"
    chmod 0440 "$STAGE/etc/sudoers.d/"* 2>/dev/null || true
fi
chmod 0755 "$STAGE/usr/bin/"* \
    "$STAGE/usr/lib/systemd/system-sleep/"* \
    "$STAGE/etc/initramfs-tools/hooks/"* 2>/dev/null || true
for f in "$STAGE/usr/libexec/cutefish-compat/"*; do
    [[ -f "$f" ]] || continue
    case "$(basename "$f")" in
        common.sh) chmod 0644 "$f" ;;
        *) chmod 0755 "$f" ;;
    esac
done

tar -C "$STAGE" --owner=0 --group=0 -czf "$OUT/$TAR_NAME" etc usr
cp -f "$OUT/$TAR_NAME" "$OUT/$OFFLINE_NAME"

SHA=$(sha256sum "$OUT/$TAR_NAME" | awk '{print $1}')
SIZE_MB=$(du -h "$OUT/$TAR_NAME" | awk '{print $1}')

# Generate Ed25519 cryptographic signature over the tarball (verifiable via /etc/gleam/release-signing.pub)
ED25519_SIG=""
if [[ -f "$SIGN_KEY" ]]; then
    SIG_BIN="$STAGE/tarball.sig"
    openssl pkeyutl -sign -inkey "$SIGN_KEY" -rawin -in "$OUT/$TAR_NAME" -out "$SIG_BIN"
    # Self-verify immediately against embedded public key
    openssl pkeyutl -verify -pubin -inkey "$SRC/etc/gleam/release-signing.pub" -rawin -in "$OUT/$TAR_NAME" -sigfile "$SIG_BIN" >/dev/null
    ED25519_SIG=$(base64 -w 0 "$SIG_BIN")
    cp -f "$SIG_BIN" "$OUT/${TAR_NAME}.sig"
    echo "  Ed25519 signature generated & self-verified OK."
else
    echo "WARNING: Signing key $SIGN_KEY missing — OTA unsigned!" >&2
    exit 1
fi

python3 - "$OUT/manifest.json" "$VER" "$SHA" "$TAR_NAME" "$NOTES" "$ED25519_SIG" <<'PY'
import json, sys
out, ver, sha, tar, notes, sig = sys.argv[1:7]
manifest = {
    "version": ver,
    "tarball": tar,
    "sha256": sha,
    "ed25519_sig": sig,
    "notes": notes,
    "packages": [
        "earlyoom", "gamemode", "lz4", "locales", "gettext-base",
        "wl-clipboard", "bc", "pciutils", "iptables", "mokutil", "wayland-utils",
        "thermald", "irqbalance", "mesa-vulkan-drivers",
        "firmware-linux-free", "firmware-misc-nonfree", "firmware-iwlwifi",
        "firmware-realtek", "firmware-atheros", "firmware-amd-graphics",
        "intel-microcode", "amd64-microcode",
        "wine", "cabextract", "dxvk", "winbind", "flatpak", "libfuse2t64", "fuse3",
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
echo "  $OUT/${TAR_NAME}.sig (Ed25519)"
echo "  $OUT/$OFFLINE_NAME (offline double-click update)"

if [[ "${3:-}" == "--publish" ]]; then
    REPO="Spidermonkey1234/gleam-os"
    ISO_DIR="/mnt/d/cutefish-flow/out"
    ASSETS=("$OUT/manifest.json" "$OUT/$TAR_NAME" "$OUT/${TAR_NAME}.sig")
    if [[ -f "$ISO_DIR/gleam-os-${VER}-amd64.iso" ]]; then
        ASSETS+=("$ISO_DIR/gleam-os-${VER}-amd64.iso")
        [[ -f "$ISO_DIR/gleam-os-${VER}-amd64.iso.sha256" ]] && ASSETS+=("$ISO_DIR/gleam-os-${VER}-amd64.iso.sha256")
    fi
    echo "=== Publishing v${VER} to GitHub Releases (${REPO}) ==="
    gh release delete "v${VER}" --repo "$REPO" --yes 2>/dev/null || true
    gh release create "v${VER}" \
        "${ASSETS[@]}" \
        --repo "$REPO" \
        --title "GleamOS ${VER} — Rock-Solid Edition" \
        --notes "$NOTES" \
        --latest
    echo "PUBLISHED_TO_GITHUB_OK"
fi
echo "OTA_PACKAGE_OK"
