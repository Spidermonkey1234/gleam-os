#!/usr/bin/env bash
# GleamOS 1.2.3 Fast Verified ISO Builder (~45-90s)
# - Syncs includes.chroot with clean LF endings & strict permissions (0440 sudoers, 0755 bins)
# - Strips obsolete files, /etc/debian_chroot (fixes "(live)" prompt on disk installs), winbind.service
# - Unhides BIOS ISOLINUX 4s boot menu (fixes Safe Graphics visibility on Legacy BIOS)
# - Rebuilds boot/grub/efi.img from signed EFI/boot/* so El Torito matches UEFI boot files
# - Rebuilds compact <60 MB initrd.img (strips 62 MB RTX GSP fw from initrd, fixing BIOS 4.6.5 panic!)
# - Excludes isolinux.bin from sha256sum.txt so verify-checksums passes after xorriso boot-info-table patch
set -euo pipefail

T_START=$(date +%s)
SRC_ISO_DIR="/mnt/d/cutefish-flow/iso"
CHROOT_DIR="/root/trixie-builder"
WORK_ISO="$CHROOT_DIR/work/iso"
LIVE_CHROOT="$WORK_ISO/chroot"
BINARY_DIR="$WORK_ISO/binary"
ISOHDPFX="$CHROOT_DIR/work/isohdpfx.bin"
OUT_DIR="/mnt/d/cutefish-flow/out"

ISO_NAME="${1:-gleam-os-1.2.3-amd64}"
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
    echo "ERROR: $BINARY_DIR bootloader tree not initialized." >&2
    exit 1
fi
if [[ ! -f "$ISOHDPFX" ]]; then
    echo "ERROR: $ISOHDPFX missing." >&2
    exit 1
fi

echo "=== [1/5] Syncing includes.chroot & permissions (~2s) ==="
rsync -a --delete "$SRC_ISO_DIR/config/" "$WORK_ISO/config/"

# Strip CRLF on all text configs & scripts FIRST (before chmod 0440!)
for dir in \
    "$WORK_ISO/config/hooks" \
    "$WORK_ISO/config/includes.chroot/etc" \
    "$WORK_ISO/config/includes.chroot/usr/bin" \
    "$WORK_ISO/config/includes.chroot/usr/lib/live/config" \
    "$WORK_ISO/config/includes.chroot/usr/lib/systemd" \
    "$WORK_ISO/config/includes.chroot/usr/share/applications" \
    "$WORK_ISO/config/includes.chroot/usr/share/polkit-1" \
    "$WORK_ISO/config/includes.chroot/usr/share/mime"; do
    [[ -d "$dir" ]] && find "$dir" -type f -exec sed -i 's/\r$//' {} + 2>/dev/null || true
done
find "$WORK_ISO/config/includes.chroot/usr/libexec/cutefish-compat" -type f -name '*.sh' -exec sed -i 's/\r$//' {} + 2>/dev/null || true

find "$WORK_ISO/config" -type d -exec chmod 0755 {} +
find "$WORK_ISO/config" -type f -exec chmod 0644 {} +
if [[ -d "$WORK_ISO/config/includes.chroot/etc/sudoers.d" ]]; then
    chmod 0750 "$WORK_ISO/config/includes.chroot/etc/sudoers.d"
    chmod 0440 "$WORK_ISO/config/includes.chroot/etc/sudoers.d/"* 2>/dev/null || true
fi
find "$WORK_ISO/config/hooks" -type f -exec chmod 0755 {} +
chmod 0755 "$WORK_ISO/config/includes.chroot/usr/bin/"cf-* \
    "$WORK_ISO/config/includes.chroot/usr/bin/"gleam* \
    "$WORK_ISO/config/includes.chroot/usr/lib/systemd/system-sleep/"*.sh \
    "$WORK_ISO/config/includes.chroot/etc/initramfs-tools/hooks/"* \
    "$WORK_ISO/config/includes.chroot/usr/lib/live/config/"* 2>/dev/null || true
for f in "$WORK_ISO/config/includes.chroot/usr/libexec/cutefish-compat/"*; do
    [[ -f "$f" ]] || continue
    case "$(basename "$f")" in
        common.sh) chmod 0644 "$f" ;;
        *) chmod 0755 "$f" ;;
    esac
done

# Remove obsolete / wrong-stack / duplicate files from live chroot before syncing
rm -rf \
    "$LIVE_CHROOT/etc/initramfs-tools/hooks/99-gleam-slim-initrd" \
    "$LIVE_CHROOT/etc/debian_chroot" \
    "$LIVE_CHROOT/etc/udev/rules.d/90-cutefish-spotlight-input.rules" \
    "$LIVE_CHROOT/etc/sddm.conf.d/10-gleam-numlock.conf" \
    "$LIVE_CHROOT/etc/skel/.config/kcminputrc" \
    "$LIVE_CHROOT/etc/xdg/autostart/gleamd.desktop" \
    "$LIVE_CHROOT/etc/xdg/autostart/gleam-clip-watch.desktop" \
    "$LIVE_CHROOT/usr/lib/systemd/user/gleam-clipboard.service" \
    "$LIVE_CHROOT/etc/systemd/user/default.target.wants/gleam-clipboard.service" \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/gleam-clip-watch.sh" \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/gleam-clip-save.sh" \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/gleam-clip-ui" \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/spotlight-hotkey-daemon.py" \
    "$LIVE_CHROOT/usr/libexec/cutefish-compat/__pycache__" \
    "$LIVE_CHROOT/usr/share/applications/gleam-clip.desktop"

rsync -a --no-owner --no-group "$WORK_ISO/config/includes.chroot/" "$LIVE_CHROOT/"

chmod 0755 "$LIVE_CHROOT/etc" "$LIVE_CHROOT/usr" "$LIVE_CHROOT/usr/bin" "$LIVE_CHROOT/usr/lib" \
    "$LIVE_CHROOT/usr/share" "$LIVE_CHROOT/usr/share/icons" "$LIVE_CHROOT/usr/share/icons/default" \
    "$LIVE_CHROOT/usr/share/gleam" "$LIVE_CHROOT/usr/share/gleam/thumbs" \
    "$LIVE_CHROOT/usr/share/backgrounds/cutefishos" \
    "$LIVE_CHROOT/etc/initramfs-tools/hooks/zz-gleam-slim-initrd" \
    "$LIVE_CHROOT/usr/lib/systemd/system-sleep/99-gleam-sleep.sh" \
    "$LIVE_CHROOT/usr/lib/live/config/0086-cutefish-dm" 2>/dev/null || true
chmod 0750 "$LIVE_CHROOT/etc/sudoers.d" 2>/dev/null || true
chmod 0440 "$LIVE_CHROOT/etc/sudoers.d/10-gleam-pwfeedback" 2>/dev/null || true
chmod 0755 "$LIVE_CHROOT/usr/bin/"cf-* "$LIVE_CHROOT/usr/bin/"gleam* 2>/dev/null || true
for f in "$LIVE_CHROOT/usr/libexec/cutefish-compat/"*; do
    [[ -f "$f" ]] || continue
    case "$(basename "$f")" in
        common.sh) chmod 0644 "$f" ;;
        *) chmod 0755 "$f" ;;
    esac
done

cleanup() {
    set +e
    umount -lf "$LIVE_CHROOT/dev/pts" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/dev" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/sys" 2>/dev/null || true
    umount -lf "$LIVE_CHROOT/proc" 2>/dev/null || true
}
trap cleanup EXIT

echo "=== [2/5] Updating packages, caches & hooks inside live chroot ==="
if [[ "$RUN_APT" == "1" ]]; then
    RESOLV_BAK=$(mktemp /tmp/gleam-resolv.XXXXXX)
    if [[ -L "$LIVE_CHROOT/etc/resolv.conf" ]]; then
        readlink "$LIVE_CHROOT/etc/resolv.conf" > "$RESOLV_BAK.link"
    elif [[ -f "$LIVE_CHROOT/etc/resolv.conf" ]]; then
        cp -a "$LIVE_CHROOT/etc/resolv.conf" "$RESOLV_BAK"
    fi
    rm -f "$LIVE_CHROOT/etc/resolv.conf"
    cp -f /etc/resolv.conf "$LIVE_CHROOT/etc/resolv.conf"
    mount --bind /proc "$LIVE_CHROOT/proc"
    mount --bind /sys "$LIVE_CHROOT/sys"
    mount --bind /dev "$LIVE_CHROOT/dev"
    mount --bind /dev/pts "$LIVE_CHROOT/dev/pts"
    chroot "$LIVE_CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive bash -euo pipefail -c '
        # Ensure Debian non-free component is enabled so NVIDIA drivers install seamlessly
        if [ -f /etc/apt/sources.list ] && ! grep -q " non-free " /etc/apt/sources.list; then
            sed -i -E "s/contrib non-free-firmware/contrib non-free non-free-firmware/g" /etc/apt/sources.list
        fi
        apt-get update -qq
        apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
            earlyoom gamemode lz4 locales gettext-base wl-clipboard bc \
            pciutils iptables mokutil wayland-utils xclip wvkbd \
            thermald irqbalance mesa-vulkan-drivers \
            firmware-linux-free firmware-misc-nonfree firmware-iwlwifi firmware-realtek firmware-atheros firmware-amd-graphics \
            intel-microcode amd64-microcode \
            wine wine64 wine32:i386 cabextract dxvk winbind flatpak libfuse2t64 fuse3 \
            ntfs-3g exfatprogs alsa-ucm-conf firmware-sof-signed \
            spice-vdagent qemu-guest-agent open-vm-tools mdadm \
            cups avahi-daemon ipp-usb \
            gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav \
            ffmpeg libspa-0.2-bluetooth fonts-liberation fonts-crosextra-carlito papirus-icon-theme \
            7zip unzip unrar-free zstd xz-utils bzip2 rpm2cpio cpio libarchive-tools squashfs-tools
        # Populate offline Secure Boot .deb packages into /tmp/gleam-sb-pool for the ISO pool
        rm -rf /tmp/gleam-sb-pool && mkdir -p /tmp/gleam-sb-pool
        (cd /tmp/gleam-sb-pool && apt-get download shim-signed shim-signed-common shim-helpers-amd64-signed grub-efi-amd64-signed mokutil >/dev/null 2>&1 || true)
        apt-get clean
        rm -rf /var/lib/apt/lists/*
    '
    # Copy downloaded Secure Boot .debs into offline ISO /pool/ and regenerate Packages + Release
    if [[ -d "$LIVE_CHROOT/tmp/gleam-sb-pool" ]] && ls "$LIVE_CHROOT/tmp/gleam-sb-pool"/*.deb >/dev/null 2>&1; then
        mkdir -p "$BINARY_DIR/pool/main/s/shim-signed"
        cp -f "$LIVE_CHROOT/tmp/gleam-sb-pool"/*.deb "$BINARY_DIR/pool/main/s/shim-signed/"
        rm -rf "$LIVE_CHROOT/tmp/gleam-sb-pool"
        if command -v apt-ftparchive >/dev/null 2>&1; then
            (
                cd "$BINARY_DIR"
                apt-ftparchive packages pool/main > dists/trixie/main/binary-amd64/Packages
                gzip -9kf dists/trixie/main/binary-amd64/Packages
                apt-ftparchive \
                    -o APT::FTPArchive::Release::Origin="Debian" \
                    -o APT::FTPArchive::Release::Label="Debian" \
                    -o APT::FTPArchive::Release::Suite="trixie" \
                    -o APT::FTPArchive::Release::Codename="trixie" \
                    -o APT::FTPArchive::Release::Architectures="amd64" \
                    -o APT::FTPArchive::Release::Components="main contrib non-free-firmware" \
                    release dists/trixie > dists/trixie/Release
            )
            echo "  Updated offline ISO /pool/ with signed UEFI Secure Boot packages."
        fi
    fi
    umount -lf "$LIVE_CHROOT/dev/pts" "$LIVE_CHROOT/dev" "$LIVE_CHROOT/sys" "$LIVE_CHROOT/proc" 2>/dev/null || true
    # Restore original chroot /etc/resolv.conf (never leak WSL host resolv.conf into ISO!)
    rm -f "$LIVE_CHROOT/etc/resolv.conf"
    if [[ -f "$RESOLV_BAK.link" ]]; then
        ln -s "$(cat "$RESOLV_BAK.link")" "$LIVE_CHROOT/etc/resolv.conf"
    elif [[ -s "$RESOLV_BAK" ]]; then
        cp -a "$RESOLV_BAK" "$LIVE_CHROOT/etc/resolv.conf"
    fi
    rm -f "$RESOLV_BAK" "$RESOLV_BAK.link"
fi

GVER=$(tr -d ' \r\n' < "$LIVE_CHROOT/etc/gleam/version" 2>/dev/null || echo "1.2.3")
chroot "$LIVE_CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin GVER="$GVER" bash -euo pipefail -c '
    # Acyclic icon inheritance: Cutefish -> hicolor,Papirus,Adwaita (NEVER Papirus -> Cutefish!)
    if [ -f /usr/share/icons/Cutefish/index.theme ]; then
        sed -i "s/^Inherits=.*/Inherits=hicolor,Papirus,Adwaita/" /usr/share/icons/Cutefish/index.theme
    fi
    if [ -f /usr/share/icons/Papirus/index.theme ]; then
        sed -i "s/^Inherits=.*/Inherits=hicolor,Adwaita/" /usr/share/icons/Papirus/index.theme
    fi
    if [ -f /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth ]; then
        sed -i "s/^title=.*/title=GleamOS/" /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
        sed -i "s/^Description=.*/Description=GleamOS/" /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
    fi
    if [ -f /usr/share/plymouth/themes/cutefish-logo/logo.png ] && [ -d /usr/share/grub/themes/cutefish ]; then
        cp -f /usr/share/plymouth/themes/cutefish-logo/logo.png /usr/share/grub/themes/cutefish/logo.png
    fi
    cat > /usr/lib/os-release <<EOF
PRETTY_NAME="GleamOS ${GVER}"
NAME="GleamOS"
VERSION_ID="${GVER}"
VERSION="${GVER}"
VERSION_CODENAME=trixie
ID=gleam
ID_LIKE=debian
ANSI_COLOR="1;36"
HOME_URL="https://github.com/Spidermonkey1234/gleam-os"
EOF
    ln -sf ../usr/lib/os-release /etc/os-release

    # Hide broken vim.desktop if vim binary is not installed
    if [ -f /usr/share/applications/vim.desktop ] && ! command -v vim >/dev/null 2>&1; then
        rm -f /usr/share/applications/vim.desktop
    fi
    # Hide stock GNOME Software cleanly under [Desktop Entry]
    if [ -f /usr/share/applications/org.gnome.Software.desktop ] && ! grep -q "^NoDisplay=true" /usr/share/applications/org.gnome.Software.desktop; then
        sed -i "/^\[Desktop Entry\]/a NoDisplay=true" /usr/share/applications/org.gnome.Software.desktop
    fi

    # Disable winbind daemon (only ntlm_auth binary is needed by Wine; daemon wastes boot/RAM)
    systemctl disable winbind.service 2>/dev/null || true
    rm -f /etc/systemd/system/multi-user.target.wants/winbind.service
    # Ensure core services & timers are enabled cleanly
    systemctl enable earlyoom.service gleam-hw-tune.service 2>/dev/null || true
    systemctl --global enable cutefish-spotlight-hotkey.service cutefish-compat-reaper.timer gleam-update-notify.timer 2>/dev/null || true
    systemctl --global disable gleam-clipboard.service 2>/dev/null || true

    # Ensure critical early-boot storage & ZRAM modules are in initramfs
    for mod in zram vmd md_mod raid0 raid1 raid456 dm_raid; do
        grep -qx "$mod" /etc/initramfs-tools/modules 2>/dev/null || echo "$mod" >> /etc/initramfs-tools/modules
    done

    chmod 0750 /etc/sudoers.d 2>/dev/null || true
    chmod 0440 /etc/sudoers.d/10-gleam-pwfeedback 2>/dev/null || true
    visudo -c -q

    # Trim unused Papirus variants (keep full Papirus intact)
    rm -rf /usr/share/icons/Papirus-Dark /usr/share/icons/Papirus-Light /usr/share/icons/ePapirus /usr/share/icons/ePapirus-Dark
    rm -f /usr/share/backgrounds/cutefishos/default.jpg /etc/debian_chroot
    gtk-update-icon-cache -f -q /usr/share/icons/Cutefish 2>/dev/null || true
    gtk-update-icon-cache -f -q /usr/share/icons/Papirus 2>/dev/null || true
    gtk-update-icon-cache -f -q /usr/share/icons/hicolor 2>/dev/null || true
    update-mime-database /usr/share/mime 2>/dev/null || true
    update-desktop-database /usr/share/applications 2>/dev/null || true
'

echo "=== [3/5] Updating GRUB, ISOLINUX (visible 4s menu!), EFI image & initrd ==="
if [[ -f "$LIVE_CHROOT/usr/share/plymouth/themes/cutefish-logo/logo.png" ]] && [[ -d "$BINARY_DIR/boot/grub/themes/cutefish" ]]; then
    cp -f "$LIVE_CHROOT/usr/share/plymouth/themes/cutefish-logo/logo.png" "$BINARY_DIR/boot/grub/themes/cutefish/logo.png"
fi

# Refresh signed UEFI Secure Boot binaries AND rebuild El Torito boot/grub/efi.img so they ALWAYS match!
if [[ -f "$LIVE_CHROOT/usr/lib/shim/shimx64.efi.signed" ]] && [[ -f "$LIVE_CHROOT/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed" ]]; then
    mkdir -p "$BINARY_DIR/EFI/boot"
    cp -f "$LIVE_CHROOT/usr/lib/shim/shimx64.efi.signed" "$BINARY_DIR/EFI/boot/bootx64.efi"
    cp -f "$LIVE_CHROOT/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed" "$BINARY_DIR/EFI/boot/grubx64.efi"
    [[ -f "$LIVE_CHROOT/usr/lib/shim/mmx64.efi.signed" ]] && cp -f "$LIVE_CHROOT/usr/lib/shim/mmx64.efi.signed" "$BINARY_DIR/EFI/boot/mmx64.efi"
    if command -v mkfs.vfat >/dev/null 2>&1 && command -v mcopy >/dev/null 2>&1; then
        EFI_TMP=$(mktemp /tmp/gleam-efi.XXXXXX.img)
        dd if=/dev/zero of="$EFI_TMP" bs=1M count=8 status=none
        mkfs.vfat -n "GLEAMEFI" "$EFI_TMP" >/dev/null
        mmd -i "$EFI_TMP" ::/EFI ::/EFI/boot
        mcopy -i "$EFI_TMP" "$BINARY_DIR/EFI/boot/bootx64.efi" ::/EFI/boot/bootx64.efi
        mcopy -i "$EFI_TMP" "$BINARY_DIR/EFI/boot/grubx64.efi" ::/EFI/boot/grubx64.efi
        [[ -f "$BINARY_DIR/EFI/boot/mmx64.efi" ]] && mcopy -i "$EFI_TMP" "$BINARY_DIR/EFI/boot/mmx64.efi" ::/EFI/boot/mmx64.efi
        mv -f "$EFI_TMP" "$BINARY_DIR/boot/grub/efi.img"
        echo "  Rebuilt 8 MB boot/grub/efi.img cleanly from signed shimx64 + grubx64 + mmx64."
    fi
fi

# Note: do NOT force mem_sleep_default=deep globally (breaks lid-wake on Modern Standby laptops!)
cat > "$BINARY_DIR/boot/grub/grub.cfg" <<EOF
source /boot/grub/config.cfg

menuentry "Start GleamOS ${GVER} (64-bit Intel & AMD)" --hotkey=g {
	linux	/live/vmlinuz boot=live components quiet loglevel=3 splash plymouth.force-scale=1 username=gleam hostname=gleam findiso=\${iso_path}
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

# Make BIOS ISOLINUX menu visible for 4 seconds (removes hidden 1s timeout so Safe Graphics is reachable!)
cat > "$BINARY_DIR/isolinux/isolinux.cfg" <<'EOF'
include menu.cfg
default vesamenu.c32
prompt 0
timeout 40
EOF

cat > "$BINARY_DIR/isolinux/live.cfg" <<EOF
label live-amd64
	menu label ^Start GleamOS ${GVER} (64-bit Intel & AMD)
	menu default
	linux /live/vmlinuz
	initrd /live/initrd.img
	append boot=live components quiet loglevel=3 splash plymouth.force-scale=1 username=gleam hostname=gleam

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
    INITRD_MB=$(du -m "$BINARY_DIR/live/initrd.img" | awk '{print $1}')
    echo "  Rebuilt initrd.img: ${INITRD_MB} MB"
fi

echo "=== [4/5] Compressing filesystem.squashfs with zstd level 16 (-b 1M) ==="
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

# Refresh sha256sum.txt (exclude isolinux.bin which xorriso patches with -boot-info-table!)
(cd "$BINARY_DIR" && find . -type f ! -name sha256sum.txt ! -name boot.cat ! -path './isolinux/isolinux.bin' -print0 | xargs -0 sha256sum > sha256sum.txt)

echo "=== [5/5] Packing hybrid BIOS+UEFI ISO with xorriso (~12s) ==="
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
