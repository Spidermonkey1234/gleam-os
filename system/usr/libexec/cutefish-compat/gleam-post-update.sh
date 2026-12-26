#!/usr/bin/env bash
# GleamOS 1.2.3 — Post-Update System Finalizer (runs cleanly as root after every OTA extract)
set -euo pipefail

export PATH="/usr/sbin:/sbin:/usr/bin:/bin:${PATH:-}"

# 1. Fix directory, drop-in & binary permissions strictly (sudoers MUST be 0440 inside 0750 dir!)
chmod 0755 /etc/systemd/sleep.conf.d /etc/systemd/logind.conf.d /etc/default/grub.d \
           /etc/udisks2 /etc/apt/preferences.d /etc/initramfs-tools/hooks /usr/share/gleam 2>/dev/null || true
chmod 0750 /etc/sudoers.d 2>/dev/null || true
chmod 0644 /etc/systemd/sleep.conf.d/* /etc/systemd/logind.conf.d/* /etc/systemd/zram-generator.conf \
           /etc/default/grub.d/* /etc/udisks2/* /etc/modprobe.d/gleam-*.conf \
           /etc/apt/preferences.d/99-gleam-pin-cutefish /etc/gleam/release-signing.pub \
           /etc/chromium.d/cutefish-flow-perf /etc/profile.d/99-gleam-vm.sh \
           /etc/udev/rules.d/65-cutefish-spotlight-input.rules \
           /etc/sysctl.d/99-cutefish-flow-lightweight.conf \
           /etc/modules-load.d/cutefish-compat.conf 2>/dev/null || true
chmod 0440 /etc/sudoers.d/10-gleam-pwfeedback 2>/dev/null || true
chmod 0755 /usr/lib/systemd/system-sleep/99-gleam-sleep.sh \
           /etc/initramfs-tools/hooks/zz-gleam-slim-initrd \
           /usr/bin/gleam* /usr/bin/cf-* /usr/libexec/cutefish-compat/* 2>/dev/null || true

# 2. Stop & clean up legacy/retired services and files from 1.2.0–1.2.2
pkill -f 'wl-paste.*--no-newline' 2>/dev/null || true
pkill -f 'gleam-clip-watch\.sh' 2>/dev/null || true
pkill -f 'spotlight-hotkey-daemon\.py' 2>/dev/null || true

rm -rf /etc/sddm.conf.d/10-gleam-numlock.conf \
       /etc/initramfs-tools/hooks/99-gleam-slim-initrd \
       /etc/skel/.config/kcminputrc \
       /etc/xdg/autostart/gleamd.desktop \
       /etc/xdg/autostart/gleam-clip-watch.desktop \
       /usr/lib/systemd/user/gleam-clipboard.service \
       /usr/libexec/cutefish-compat/gleam-clip-watch.sh \
       /usr/libexec/cutefish-compat/gleam-clip-save.sh \
       /usr/libexec/cutefish-compat/gleam-clip-ui \
       /usr/libexec/cutefish-compat/spotlight-hotkey-daemon.py \
       /usr/libexec/cutefish-compat/__pycache__ \
       /usr/share/applications/gleam-clip.desktop \
       /usr/share/applications/vim.desktop 2>/dev/null || true

systemctl disable --now winbind.service 2>/dev/null || true
systemctl daemon-reload 2>/dev/null || true

# 3. On installed disks (non-live), purge any stray Live ISO installer/chroot artifacts
if [[ ! -d /run/live/medium ]]; then
    rm -f /etc/debian_chroot \
          /usr/share/applications/cutefish-installer.desktop \
          /etc/xdg/autostart/cutefish-installer.desktop \
          /usr/share/polkit-1/actions/org.cutefish.installer.policy \
          /etc/systemd/timesyncd.conf.d/99-cutefish-live-clock.conf 2>/dev/null || true
fi

# 4. Acyclic Papirus & Cutefish icon theme inheritance (zero missing icons, zero lookup cycles!)
if [[ -f /usr/share/icons/Cutefish/index.theme ]]; then
    sed -i 's/^Inherits=.*/Inherits=hicolor,Papirus,Adwaita/' /usr/share/icons/Cutefish/index.theme
fi
if [[ -f /usr/share/icons/Papirus/index.theme ]]; then
    sed -i 's/^Inherits=.*/Inherits=hicolor,Adwaita/' /usr/share/icons/Papirus/index.theme
fi
gtk-update-icon-cache -f -q /usr/share/icons/Cutefish 2>/dev/null || true
gtk-update-icon-cache -f -q /usr/share/icons/Papirus 2>/dev/null || true
gtk-update-icon-cache -f -q /usr/share/icons/hicolor 2>/dev/null || true

# 5. Ensure GTK3 window controls (close/minimize/maximize) work in native & Flatpak GTK3 apps (e.g. GIMP)
for uhome in /home/*; do
    [[ -d "$uhome" ]] || continue
    uname=$(basename "$uhome")
    id "$uname" >/dev/null 2>&1 || continue
    g3="$uhome/.config/gtk-3.0/settings.ini"
    if [[ ! -f "$g3" ]]; then
        runuser -u "$uname" -- mkdir -p "$uhome/.config/gtk-3.0" 2>/dev/null || true
        runuser -u "$uname" -- cp /etc/skel/.config/gtk-3.0/settings.ini "$g3" 2>/dev/null || true
    elif ! grep -q 'gtk-decoration-layout' "$g3" 2>/dev/null; then
        printf 'gtk-decoration-layout=close,minimize,maximize:\n' >> "$g3"
    fi
done
if command -v flatpak >/dev/null 2>&1; then
    flatpak override --system --filesystem=xdg-config/gtk-3.0:ro 2>/dev/null || true
fi

# 6. Restore GleamOS Plymouth logo/text & desktop/MIME caches
if [[ -f /usr/share/gleam/gleam-logo.png && -d /usr/share/plymouth/themes/cutefish-logo ]]; then
    cp -f /usr/share/gleam/gleam-logo.png /usr/share/plymouth/themes/cutefish-logo/logo.png 2>/dev/null || true
fi
if [[ -f /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth ]]; then
    sed -i 's/^title=.*/title=GleamOS/' /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
    sed -i 's/^Description=.*/Description=GleamOS/' /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
fi
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true

# 7. Enforce complete /usr/lib/os-release branding matching /etc/gleam/version
if [[ -f /etc/gleam/version && -f /usr/lib/os-release ]]; then
    GVER=$(tr -d ' \r\n' < /etc/gleam/version)
    sed -i "s/^PRETTY_NAME=.*/PRETTY_NAME=\"GleamOS ${GVER}\"/" /usr/lib/os-release
    sed -i "s/^NAME=.*/NAME=\"GleamOS\"/" /usr/lib/os-release
    sed -i "s/^ID=.*/ID=gleam/" /usr/lib/os-release
    sed -i "s/^VERSION_ID=.*/VERSION_ID=\"${GVER}\"/" /usr/lib/os-release
    sed -i "s/^VERSION=.*/VERSION=\"${GVER}\"/" /usr/lib/os-release
fi

# 8. On AMD Renoir/Cezanne s2idle-only laptops (e.g. Dell Inspiron 7405 with AMD0005),
# apply AMD S0i3 sleep flags strictly on that hardware (never globally!).
if [[ -d /sys/bus/acpi/devices/AMD0005:00 || -d /sys/bus/acpi/devices/AMDI0005:00 ]]; then
    if [[ -f /etc/default/grub.d/99-gleam-sleep.cfg ]] && ! grep -q "nvme.noacpi=1" /etc/default/grub.d/99-gleam-sleep.cfg; then
        printf 'GRUB_CMDLINE_LINUX_DEFAULT="$GRUB_CMDLINE_LINUX_DEFAULT acpi.ec_no_wakeup=1 pcie_aspm.policy=powersupersave rtc_cmos.use_acpi_alarm=1 nvme.noacpi=1"\n' \
            >> /etc/default/grub.d/99-gleam-sleep.cfg
    fi
fi

# 9. Ensure Intel VMD / RAID modules are listed for initramfs and rebuild initramfs if changed
MODS_ADDED=0
if [[ -f /etc/initramfs-tools/modules ]]; then
    for mod in vmd md_mod raid0 raid1 raid456 dm_raid; do
        if ! grep -qxF "$mod" /etc/initramfs-tools/modules 2>/dev/null; then
            echo "$mod" >> /etc/initramfs-tools/modules
            MODS_ADDED=1
        fi
    done
fi
if [[ "$MODS_ADDED" == "1" && ! -d /run/live/medium ]] && command -v update-initramfs >/dev/null 2>&1; then
    update-initramfs -u >/dev/null 2>&1 || true
fi

# 10. Reload udev rules (for tightened 0660 input rule) & refresh GRUB on installed disks
udevadm control --reload-rules 2>/dev/null || true
if command -v update-grub >/dev/null 2>&1 && [[ -f /etc/default/grub && ! -d /run/live/medium ]]; then
    update-grub >/dev/null 2>&1 || true
fi
