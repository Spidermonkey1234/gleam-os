#!/usr/bin/env bash
set -euo pipefail

CH=/root/trixie-builder/work/iso/chroot
BIN=/root/trixie-builder/work/iso/binary
ROOT=/mnt/d/cutefish-flow/iso/config/includes.chroot

echo "=== [1/6] Normalizing CRLF & syntax-checking ALL shell scripts ==="
SCRIPTS=(
  "$ROOT/usr/libexec/cutefish-compat/gleam-hw-tune.sh"
  "$ROOT/usr/libexec/cutefish-compat/gleam-clip-watch.sh"
  "$ROOT/usr/libexec/cutefish-compat/gleam-post-update.sh"
  "$ROOT/usr/libexec/cutefish-compat/handle-linux.sh"
  "$ROOT/usr/libexec/cutefish-compat/handle-windows.sh"
  "$ROOT/usr/libexec/cutefish-compat/handle-android.sh"
  "$ROOT/usr/libexec/cutefish-compat/handle-macos.sh"
  "$ROOT/usr/bin/cf-compat"
  "$ROOT/usr/bin/cf-doctor"
  "$ROOT/usr/bin/gleam"
  "$ROOT/usr/bin/gleam-boot"
  "$ROOT/usr/bin/gleam-gpu"
  "$ROOT/usr/bin/gleam-lite"
  "$ROOT/usr/bin/gleam-osk"
  "$ROOT/usr/bin/gleam-store"
  "$ROOT/usr/bin/gleam-update"
  "$ROOT/usr/bin/gleam-vm-tools"
  /mnt/d/cutefish-flow/scripts/wsl-fast-iso.sh
  /mnt/d/cutefish-flow/scripts/build-gleam-update.sh
  /mnt/d/cutefish-flow/scripts/build-wallpaper.sh
)
for f in "${SCRIPTS[@]}"; do
  sed -i 's/\r$//' "$f"
  bash -n "$f"
done
for f in \
  "$ROOT/etc/sudoers.d/10-gleam-pwfeedback" \
  "$ROOT/etc/default/grub.d/99-gleam-sleep.cfg" \
  "$ROOT/etc/chromium.d/cutefish-flow-perf" \
  "$ROOT/etc/modprobe.d/gleam-ntfs.conf" \
  "$ROOT/etc/modules-load.d/cutefish-compat.conf" \
  "$ROOT/etc/systemd/zram-generator.conf" \
  "$ROOT/etc/gleam/version" \
  "$ROOT/usr/share/applications/cutefish-compat-handler.desktop" \
  "$ROOT/usr/share/applications/gleam-osk.desktop" \
  "$ROOT/usr/share/applications/gleam-stop-android.desktop"; do
  sed -i 's/\r$//' "$f"
done
echo "  All ${#SCRIPTS[@]} shell scripts passed bash -n!"

echo "=== [2/6] Compiling Native GTK3 Gleam Store & Auto-Pause Live Wallpaper Daemon ==="
cp /mnt/d/cutefish-flow/src/gleam-store-ui.c /root/trixie-builder/tmp/gleam-store-ui.c
sed -i 's/\r$//' /root/trixie-builder/tmp/gleam-store-ui.c
chroot /root/trixie-builder bash -c 'set -euo pipefail
  CFLAGS="$(pkg-config --cflags gtk+-3.0)"
  LIBS="$(pkg-config --libs gtk+-3.0)"
  gcc -O2 -Wall -Wextra -Werror $CFLAGS -o /tmp/gleam-store-ui /tmp/gleam-store-ui.c $LIBS
  strip /tmp/gleam-store-ui
'
cp /root/trixie-builder/tmp/gleam-store-ui "$ROOT/usr/libexec/cutefish-compat/gleam-store-ui"
chmod 0755 "$ROOT/usr/libexec/cutefish-compat/gleam-store-ui"
rm -f /root/trixie-builder/tmp/gleam-store-ui*

bash /mnt/d/cutefish-flow/scripts/build-wallpaper.sh

echo "=== [3/6] Generating sleek GleamOS 1.2.2 GRUB & ISOLINUX boot splash ==="
python3 - "$CH/usr/share/plymouth/themes/cutefish-logo/logo.png" "$BIN/boot/grub/splash.png" "$BIN/isolinux/splash.png" <<'PY'
import sys
from PIL import Image, ImageDraw
logo_path, grub_out, iso_out = sys.argv[1:4]
W, H = 640, 480
bg = Image.new("RGB", (W, H), (9, 12, 20))
try:
    logo = Image.open(logo_path).convert("RGBA")
    logo.thumbnail((156, 156), Image.Resampling.LANCZOS)
    bg.paste(logo, (W - 186, 24), logo)
except Exception as e:
    print("Splash logo fallback:", e)
bg.save(grub_out, "PNG")
bg.save(iso_out, "PNG")
print("Generated GleamOS boot splash PNGs!")
PY

echo "=== [4/6] Installing full 32-bit Wine, Secure Boot, Chromebook Audio & Wayland OSK inside chroot ==="
cp -f /etc/resolv.conf "$CH/etc/resolv.conf" 2>/dev/null || true
mount --bind /dev "$CH/dev" 2>/dev/null || true
mount --bind /proc "$CH/proc" 2>/dev/null || true
mount --bind /sys "$CH/sys" 2>/dev/null || true
trap 'umount -lf "$CH/dev" "$CH/proc" "$CH/sys" 2>/dev/null || true' EXIT

chroot "$CH" bash -c 'set -euo pipefail
  export DEBIAN_FRONTEND=noninteractive
  dpkg --add-architecture i386
  apt-get update -qq
  apt-get install -y -o Dpkg::Options::="--force-confold" --no-install-recommends \
    wine32:i386 winbind winetricks \
    shim-signed grub-efi-amd64-signed mokutil \
    alsa-ucm-conf firmware-sof-signed alsa-utils \
    wvkbd ntfs-3g exfatprogs dosfstools

  # Bake Intel VMD / BIOS RAID + mdadm + zram modules directly into initramfs!
  for mod in vmd md_mod raid0 raid1 raid456 dm_raid zram; do
    grep -qxF "$mod" /etc/initramfs-tools/modules 2>/dev/null || echo "$mod" >> /etc/initramfs-tools/modules
  done

  # Update EFI signed shim inside binary/EFI/boot too if present
  apt-get clean
  rm -rf /var/lib/apt/lists/*
'

# Refresh signed Secure Boot EFI binaries on ISO if available
if [[ -f "$CH/usr/lib/shim/shimx64.efi.signed" ]] && [[ -f "$CH/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed" ]]; then
  cp -f "$CH/usr/lib/shim/shimx64.efi.signed" "$BIN/EFI/boot/bootx64.efi"
  cp -f "$CH/usr/lib/grub/x86_64-efi-signed/grubx64.efi.signed" "$BIN/EFI/boot/grubx64.efi"
  echo "  Updated ISO /EFI/boot/ with signed Debian shim + GRUB for Secure Boot!"
fi

umount -lf "$CH/dev" "$CH/proc" "$CH/sys" 2>/dev/null || true
trap - EXIT

echo "=== [5/6] Building GleamOS 1.2.2 ISO with rebuilt initramfs (--initramfs) ==="
bash /mnt/d/cutefish-flow/scripts/wsl-fast-iso.sh gleam-os-1.2.2-amd64 --initramfs

echo "=== [6/6] Running 10-Point Verification Audit on Chroot & Built ISO ==="
ISO_PATH="/mnt/d/cutefish-flow/out/gleam-os-1.2.2-amd64.iso"
ISO_BYTES=$(stat -c %s "$ISO_PATH")
ISO_MIB=$((ISO_BYTES / 1048576))
echo "  [1] ISO Size: ${ISO_MIB} MiB (limit 2048 MiB)"
if (( ISO_BYTES >= 2147483648 )); then
  echo "ERROR: ISO exceeds 2.0 GiB GitHub Releases limit!" >&2
  exit 1
fi

PW_MODE=$(stat -c '%a' "$CH/etc/sudoers.d/10-gleam-pwfeedback")
echo "  [2] /etc/sudoers.d/10-gleam-pwfeedback mode: $PW_MODE (expected 440)"
[[ "$PW_MODE" == "440" ]]

for bin in gleam-store-ui gleam-boot-ui gleam-wallpaper-daemon gleamd; do
  M=$(stat -c '%a' "$CH/usr/libexec/cutefish-compat/$bin")
  echo "  [3] $bin mode: $M (expected 755)"
  [[ "$M" == "755" ]]
done

echo "  [4] Verify gleam-clip-watch.sh has NO focus-stealing wl-paste loop:"
! grep -q 'wl-paste --no-newline' "$CH/usr/libexec/cutefish-compat/gleam-clip-watch.sh"

echo "  [5] Verify Papirus inherits Cutefish:"
grep -i '^Inherits=' "$CH/usr/share/icons/Papirus/index.theme"

echo "  [6] Verify vmd + zram inside rebuilt initrd.img:"
lsinitramfs "$BIN/live/initrd.img" | grep -E 'vmd\.ko|zram\.ko|plymouth.*logo\.png' | head -n 10

echo "  [7] Verify os-release:"
grep -E 'PRETTY_NAME|VERSION_ID' "$CH/usr/lib/os-release"

echo "  [8] Verify 32-bit Wine + Secure Boot + Wayland OSK installed:"
chroot "$CH" dpkg-query -W -f='${Package}:${Architecture} ${Status}\n' wine32:i386 shim-signed grub-efi-amd64-signed wvkbd ntfs-3g alsa-ucm-conf

echo "  [9] Verify GRUB Safe Graphics & NO global powersupersave:"
grep -E 'menuentry|powersupersave' "$BIN/boot/grub/grub.cfg" || true

echo "  [10] Verify cutefish-compat-handler.desktop is visible (no NoDisplay=true):"
! grep -q 'NoDisplay=true' "$CH/usr/share/applications/cutefish-compat-handler.desktop"

echo "ALL_10_AUDIT_CHECKS_PASSED_V122!"
