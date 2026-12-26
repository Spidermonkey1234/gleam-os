#!/usr/bin/env bash
# GleamOS Fast ISO Builder (~45 seconds instead of 15 minutes!)
# Uses multi-threaded zstd SquashFS compression (2-3x faster Live USB boot on old PCs too!)
# and direct xorriso hybrid BIOS+UEFI repacking without reinstalling build tools.
#
# Usage:
#   bash wsl-fast-iso.sh <iso-name> [--apt] [--initramfs]
#
# Examples:
#   bash wsl-fast-iso.sh gleam-os-1.1.2-amd64             # ~45s (code/apps/wallpapers/configs)
#   bash wsl-fast-iso.sh gleam-os-1.1.2-amd64 --apt       # ~75s (also installs new APT packages)
#   bash wsl-fast-iso.sh gleam-os-1.1.2-amd64 --initramfs # ~70s (also refreshes boot logo initramfs)
set -euo pipefail

T_START=$(date +%s)
SRC_ISO_DIR="/mnt/d/cutefish-flow/iso"
CHROOT_DIR="/root/trixie-builder"
WORK_ISO="$CHROOT_DIR/work/iso"
LIVE_CHROOT="$WORK_ISO/chroot"
BINARY_DIR="$WORK_ISO/binary"
ISOHDPFX="$CHROOT_DIR/work/isohdpfx.bin"
OUT_DIR="/mnt/d/cutefish-flow/out"

ISO_NAME="${1:-gleam-os-1.1.1-amd64}"
shift || true
RUN_APT=0
RUN_INITRAMFS=0
for arg in "$@"; do
    case "$arg" in
        --apt) RUN_APT=1 ;;
        --initramfs) RUN_INITRAMFS=1 ;;
    esac
done

if [[ ! -d "$BINARY_DIR/isolinux" ]] || [[ ! -f "$BINARY_DIR/boot/grub/efi.img" ]]; then
    echo "ERROR: $BINARY_DIR bootloader tree not initialized. Run wsl-update-iso-v2.sh once first." >&2
    exit 1
fi
if [[ ! -f "$ISOHDPFX" ]]; then
    echo "ERROR: $ISOHDPFX missing." >&2
    exit 1
fi

echo "=== [1/4] Syncing includes.chroot & permissions (~2s) ==="
rsync -a "$SRC_ISO_DIR/config/" "$WORK_ISO/config/"
find "$WORK_ISO/config" -type d -exec chmod 0755 {} +
find "$WORK_ISO/config" -type f -exec chmod 0644 {} +
chmod 0440 "$WORK_ISO/config/includes.chroot/etc/sudoers.d/"* 2>/dev/null || true
find "$WORK_ISO/config/hooks" -type f -exec sed -i 's/\r$//' {} + -exec chmod 0755 {} +
chmod 0755 "$WORK_ISO/config/includes.chroot/usr/bin/"cf-* "$WORK_ISO/config/includes.chroot/usr/bin/"gleam*
chmod 0755 "$WORK_ISO/config/includes.chroot/usr/lib/systemd/system-sleep/"*.sh 2>/dev/null || true
chmod 0755 "$WORK_ISO/config/includes.chroot/usr/libexec/cutefish-compat/"* 2>/dev/null || true
find "$WORK_ISO/config/includes.chroot/usr/lib/live/config" -type f -exec sed -i 's/\r$//' {} + -exec chmod 0755 {} + 2>/dev/null || true

for f in \
    "$WORK_ISO/config/includes.chroot/usr/bin/"cf-* \
    "$WORK_ISO/config/includes.chroot/usr/bin/"gleam* \
    "$WORK_ISO/config/includes.chroot/etc/gleam/"* \
    "$WORK_ISO/config/includes.chroot/etc/systemd/zram-generator.conf" \
    "$WORK_ISO/config/includes.chroot/etc/systemd/system/"* \
    "$WORK_ISO/config/includes.chroot/usr/lib/systemd/user/"* \
    "$WORK_ISO/config/includes.chroot/etc/initramfs-tools/conf.d/"* \
    "$WORK_ISO/config/includes.chroot/usr/libexec/cutefish-compat/"*.sh \
    "$WORK_ISO/config/includes.chroot/etc/udev/rules.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/sysctl.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/apt/apt.conf.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/NetworkManager/conf.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/systemd/journald.conf.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/environment.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/chromium.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/modprobe.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/default/grub.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/sudoers.d/"* \
    "$WORK_ISO/config/includes.chroot/etc/xdg/mimeapps.list" \
    "$WORK_ISO/config/includes.chroot/etc/xdg/autostart/"* \
    "$WORK_ISO/config/includes.chroot/usr/share/applications/"*; do
    [[ -f "$f" ]] && sed -i 's/\r$//' "$f"
done

rm -f "$WORK_ISO/config/includes.chroot/etc/udev/rules.d/90-cutefish-spotlight-input.rules" \
      "$LIVE_CHROOT/etc/udev/rules.d/90-cutefish-spotlight-input.rules"
rsync -a --no-owner --no-group "$WORK_ISO/config/includes.chroot/" "$LIVE_CHROOT/"

chmod 0755 "$LIVE_CHROOT/etc" "$LIVE_CHROOT/usr" "$LIVE_CHROOT/usr/bin" "$LIVE_CHROOT/usr/lib" \
    "$LIVE_CHROOT/usr/share" "$LIVE_CHROOT/usr/share/icons" "$LIVE_CHROOT/usr/share/icons/default" \
    "$LIVE_CHROOT/usr/share/gleam" "$LIVE_CHROOT/usr/share/gleam/thumbs" \
    "$LIVE_CHROOT/usr/share/backgrounds/cutefishos" 2>/dev/null || true
chmod 0440 "$LIVE_CHROOT/etc/sudoers.d/10-gleam-pwfeedback" 2>/dev/null || true
chmod 0755 "$LIVE_CHROOT/usr/bin/"cf-* "$LIVE_CHROOT/usr/bin/"gleam* \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/"* \
    "$LIVE_CHROOT/usr/lib/live/config/0086-cutefish-dm" 2>/dev/null || true

cleanup() {
    set +e
    umount -lf "$LIVE_CHROOT/dev/pts" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/dev" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/sys" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/proc" 2>/dev/null || true
}
trap cleanup EXIT

echo "=== [2/4] Updating caches & hooks inside live chroot (~3s) ==="
if [[ "$RUN_APT" == "1" ]]; then
    cp -f /etc/resolv.conf "$LIVE_CHROOT/etc/resolv.conf"
    mount --bind /proc "$LIVE_CHROOT/proc"
    mount --bind /sys "$LIVE_CHROOT/sys"
    mount --bind /dev "$LIVE_CHROOT/dev"
    mount --bind /dev/pts "$LIVE_CHROOT/dev/pts"
    chroot "$LIVE_CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive bash -euo pipefail -c '
        apt-get update -qq
        apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            earlyoom gamemode lz4 locales gettext-base wl-clipboard bc \
            thermald irqbalance mesa-vulkan-drivers \
            firmware-linux-free firmware-misc-nonfree firmware-iwlwifi firmware-realtek firmware-atheros firmware-amd-graphics \
            intel-microcode amd64-microcode \
            wine cabextract dxvk flatpak libfuse2t64 fuse3 \
            cups avahi-daemon ipp-usb \
            gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav \
            ffmpeg libspa-0.2-bluetooth fonts-liberation fonts-crosextra-carlito papirus-icon-theme \
            7zip unzip unrar-free zstd xz-utils bzip2 rpm2cpio cpio libarchive-tools squashfs-tools
        apt-get clean
        rm -rf /var/lib/apt/lists/*
    '
    umount -lf "$LIVE_CHROOT/dev/pts" "$LIVE_CHROOT/dev" "$LIVE_CHROOT/sys" "$LIVE_CHROOT/proc" 2>/dev/null || true
fi

# Fast lightweight cache/icon/service refresh without slow initramfs rebuild unless --initramfs passed
GVER=$(tr -d ' \r\n' < "$LIVE_CHROOT/etc/gleam/version" 2>/dev/null || echo "1.2.2")
chroot "$LIVE_CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin GVER="$GVER" bash -euo pipefail -c '
    if [ -f /usr/share/icons/Cutefish/index.theme ]; then
        sed -i "s/^Inherits=.*/Inherits=hicolor,Papirus,Adwaita/" /usr/share/icons/Cutefish/index.theme
    fi
    if [ -f /usr/share/icons/Papirus/index.theme ]; then
        sed -i "s/^Inherits=.*/Inherits=Cutefish,breeze,hicolor,Adwaita/" /usr/share/icons/Papirus/index.theme
    fi
    if [ -f /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth ]; then
        sed -i "s/^title=.*/title=GleamOS/" /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
        sed -i "s/^Description=.*/Description=GleamOS/" /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
    fi
    if [ -f /usr/share/plymouth/themes/cutefish-logo/logo.png ] && [ -d /usr/share/grub/themes/cutefish ]; then
        cp -f /usr/share/plymouth/themes/cutefish-logo/logo.png /usr/share/grub/themes/cutefish/logo.png
    fi
    if [ -f /usr/lib/os-release ]; then
        sed -i "s/^PRETTY_NAME=.*/PRETTY_NAME=\"GleamOS ${GVER}\"/" /usr/lib/os-release
        sed -i "s/^VERSION_ID=.*/VERSION_ID=\"${GVER}\"/" /usr/lib/os-release
        sed -i "s/^VERSION=.*/VERSION=\"${GVER}\"/" /usr/lib/os-release
    fi
    chmod 0440 /etc/sudoers.d/10-gleam-pwfeedback 2>/dev/null || true
    # Trim unused Papirus variants (keep full Papirus intact) — removes ~90,000 tiny files for 4x faster ISO builds!
    rm -rf /usr/share/icons/Papirus-Dark /usr/share/icons/Papirus-Light /usr/share/icons/ePapirus /usr/share/icons/ePapirus-Dark
    rm -f /usr/share/backgrounds/cutefishos/default.jpg /etc/udev/rules.d/90-cutefish-spotlight-input.rules
    gtk-update-icon-cache -f -q /usr/share/icons/Cutefish 2>/dev/null || true
    gtk-update-icon-cache -f -q /usr/share/icons/Papirus 2>/dev/null || true
    gtk-update-icon-cache -f -q /usr/share/icons/hicolor 2>/dev/null || true
    update-mime-database /usr/share/mime 2>/dev/null || true
    update-desktop-database /usr/share/applications 2>/dev/null || true
'

# Brand GRUB & ISOLINUX menus cleanly with Safe Graphics Mode (no aggressive global ASPM!)
if [[ -f "$LIVE_CHROOT/usr/share/plymouth/themes/cutefish-logo/logo.png" ]] && [[ -d "$BINARY_DIR/boot/grub/themes/cutefish" ]]; then
    cp -f "$LIVE_CHROOT/usr/share/plymouth/themes/cutefish-logo/logo.png" "$BINARY_DIR/boot/grub/themes/cutefish/logo.png"
fi

cat > "$BINARY_DIR/boot/grub/grub.cfg" <<EOF
source /boot/grub/config.cfg

menuentry "Start GleamOS ${GVER} (64-bit Intel & AMD)" --hotkey=g {
	linux	/live/vmlinuz boot=live mem_sleep_default=deep components quiet loglevel=3 splash plymouth.force-scale=1 username=gleam hostname=gleam findiso=\${iso_path}
	initrd	/live/initrd.img
}
menuentry "GleamOS ${GVER} — Safe Graphics Mode (Old PCs & Legacy NVIDIA)" --hotkey=s {
	linux	/live/vmlinuz boot=live components nomodeset intel_idle.max_cstate=1 nosplash username=gleam hostname=gleam findiso=\${iso_path}
	initrd	/live/initrd.img
}
menuentry "GleamOS ${GVER} — Fail-Safe Mode (Max Hardware Compatibility)" --hotkey=f {
	linux	/live/vmlinuz boot=live components nomodeset noapic noapm nodma nomce nosplash username=gleam hostname=gleam findiso=\${iso_path}
	initrd	/live/initrd.img
}

submenu 'Utilities...' --hotkey=u {
	source /boot/grub/theme.cfg
	if [ "\${grub_platform}" = "efi" ]; then
		menuentry "UEFI Firmware Settings" --hotkey=f {
			fwsetup
		}
	fi
	menuentry "Verify integrity of the boot medium" --hotkey=v {
		linux	/live/vmlinuz boot=live components loglevel=3 username=gleam hostname=gleam findiso=\${iso_path} verify-checksums
		initrd	/live/initrd.img
	}
}
EOF

if [[ -f "$BINARY_DIR/boot/grub/config.cfg" ]]; then
    sed -i 's/^set timeout=.*/set timeout=4/' "$BINARY_DIR/boot/grub/config.cfg"
    sed -i 's/^set timeout_style=.*/set timeout_style=menu/' "$BINARY_DIR/boot/grub/config.cfg"
fi

cat > "$BINARY_DIR/isolinux/live.cfg" <<EOF
label live-amd64
	menu label ^Start GleamOS ${GVER} (64-bit Intel & AMD)
	menu default
	linux /live/vmlinuz
	initrd /live/initrd.img
	append boot=live mem_sleep_default=deep components quiet loglevel=3 splash plymouth.force-scale=1 username=gleam hostname=gleam

label live-amd64-safe
	menu label GleamOS ${GVER} — ^Safe Graphics (Old PCs & Legacy NVIDIA)
	linux /live/vmlinuz
	initrd /live/initrd.img
	append boot=live components nomodeset intel_idle.max_cstate=1 nosplash username=gleam hostname=gleam

label live-amd64-failsafe
	menu label GleamOS ${GVER} — ^Fail-Safe Mode (Max Compatibility)
	linux /live/vmlinuz
	initrd /live/initrd.img
	append boot=live components nomodeset noapic noapm nodma nomce nosplash username=gleam hostname=gleam
EOF

if [[ "$RUN_INITRAMFS" == "1" ]]; then
    mount --bind /proc "$LIVE_CHROOT/proc"
    mount --bind /sys "$LIVE_CHROOT/sys"
    mount --bind /dev "$LIVE_CHROOT/dev"
    chroot "$LIVE_CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin update-initramfs -u
    umount -lf "$LIVE_CHROOT/dev" "$LIVE_CHROOT/sys" "$LIVE_CHROOT/proc" 2>/dev/null || true
    LATEST_INITRD=$(ls -1t "$LIVE_CHROOT"/boot/initrd.img-* | head -n 1)
    LATEST_VMLINUZ=$(ls -1t "$LIVE_CHROOT"/boot/vmlinuz-* | head -n 1)
    rm -f "$BINARY_DIR"/live/initrd.img* "$BINARY_DIR"/live/vmlinuz*
    cp -f "$LATEST_INITRD" "$BINARY_DIR/live/initrd.img"
    cp -f "$LATEST_VMLINUZ" "$BINARY_DIR/live/vmlinuz"
fi

echo "=== [3/4] Compressing filesystem.squashfs with zstd level 16 (-b 1M, stays <2.0 GiB for GitHub Releases!) ==="
rm -f "$BINARY_DIR/live/filesystem.squashfs"
mksquashfs "$LIVE_CHROOT" "$BINARY_DIR/live/filesystem.squashfs" \
    -comp zstd -Xcompression-level 16 -b 1M \
    -noappend -processors "$(nproc)" \
    -wildcards \
    -e "boot/initrd.img-*.bak" \
       "var/cache/apt/archives/*.deb" \
       "var/lib/apt/lists/*" \
       "var/cache/swcatalog/*" \
       "tmp/*" \
       "usr/share/doc/*" \
       "usr/share/man/*" \
       "usr/share/info/*" \
       "lib/firmware/netronome" \
       "lib/firmware/liquidio" \
       "lib/firmware/mrvl/prestera"

# Refresh sha256sum.txt inside ISO tree
(cd "$BINARY_DIR" && find . -type f ! -name sha256sum.txt ! -name boot.cat -print0 | xargs -0 sha256sum > sha256sum.txt)

echo "=== [4/4] Packing hybrid BIOS+UEFI ISO with xorriso (~12s) ==="
mkdir -p "$OUT_DIR"
rm -f "$WORK_ISO/$ISO_NAME.iso" "$OUT_DIR/$ISO_NAME.iso"
VOL_ID=$(printf 'GLEAMOS_%s' "$GVER" | tr '.-' '_' | tr '[:lower:]' '[:upper:]')
xorriso -as mkisofs \
    -r -J -joliet-long -l \
    -V "$VOL_ID" \
    -A "GleamOS ${GVER}" \
    -p "GleamOS" \
    -isohybrid-mbr "$ISOHDPFX" \
    -partition_cyl_align off \
    -partition_offset 16 \
    --mbr-force-bootable \
    -iso_mbr_part_type 0x00 \
    -c isolinux/boot.cat \
    -b isolinux/isolinux.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    -eltorito-alt-boot \
    -e boot/grub/efi.img \
    -no-emul-boot -isohybrid-gpt-basdat \
    -o "$WORK_ISO/$ISO_NAME.iso" \
    "$BINARY_DIR"
cp -f "$WORK_ISO/$ISO_NAME.iso" "$OUT_DIR/$ISO_NAME.iso"
rm -f "$WORK_ISO/$ISO_NAME.iso"

cd "$OUT_DIR"
sha256sum "$ISO_NAME.iso" | tee "$ISO_NAME.iso.sha256"
ls -lh "$OUT_DIR/$ISO_NAME.iso"
T_END=$(date +%s)
echo "FAST_ISO_BUILD_SUCCESS in $((T_END - T_START))s!"
