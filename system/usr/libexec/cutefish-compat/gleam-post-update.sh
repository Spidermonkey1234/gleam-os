#!/usr/bin/env bash
# GleamOS 1.2.2 — Post-Update System Finalizer (runs cleanly as root after every OTA extract)
set -euo pipefail

# 1. Fix drop-in & binary permissions strictly (sudoers MUST be 0440 or sudo ignores pwfeedback!)
chmod 0755 /etc/systemd/sleep.conf.d /etc/systemd/logind.conf.d /etc/default/grub.d /etc/sddm.conf.d /etc/udisks2 2>/dev/null || true
chmod 0644 /etc/systemd/sleep.conf.d/* /etc/systemd/logind.conf.d/* /etc/systemd/zram-generator.conf /etc/default/grub.d/* /etc/sddm.conf.d/* /etc/udisks2/* /etc/modprobe.d/gleam-*.conf 2>/dev/null || true
chmod 0440 /etc/sudoers.d/10-gleam-pwfeedback 2>/dev/null || true
chmod 0755 /usr/lib/systemd/system-sleep/99-gleam-sleep.sh /usr/bin/gleam* /usr/bin/cf-* /usr/libexec/cutefish-compat/* 2>/dev/null || true

# 2. Immediately stop any legacy 1.2.1 focus-stealing wl-paste clipboard poller
pkill -f 'wl-paste.*--no-newline' 2>/dev/null || true
pkill -f 'gleam-clip-watch\.sh' 2>/dev/null || true

# 3. Ensure Papirus & Cutefish icon themes inherit cleanly (zero missing dock/app icons!)
if [ -f /usr/share/icons/Cutefish/index.theme ]; then
    sed -i 's/^Inherits=.*/Inherits=hicolor,Papirus,Adwaita/' /usr/share/icons/Cutefish/index.theme
fi
if [ -f /usr/share/icons/Papirus/index.theme ]; then
    sed -i 's/^Inherits=.*/Inherits=Cutefish,breeze,hicolor,Adwaita/' /usr/share/icons/Papirus/index.theme
fi
gtk-update-icon-cache -f -q /usr/share/icons/Cutefish 2>/dev/null || true
gtk-update-icon-cache -f -q /usr/share/icons/Papirus 2>/dev/null || true
gtk-update-icon-cache -f -q /usr/share/icons/hicolor 2>/dev/null || true

# 4. Refresh desktop & MIME databases + Plymouth text branding
if [ -f /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth ]; then
    sed -i 's/^title=.*/title=GleamOS/' /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
    sed -i 's/^Description=.*/Description=GleamOS/' /usr/share/plymouth/themes/cutefish-text/cutefish-text.plymouth
fi
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true

# 5. Update /usr/lib/os-release cleanly to match /etc/gleam/version
if [ -f /etc/gleam/version ] && [ -f /usr/lib/os-release ]; then
    GVER=$(tr -d ' \r\n' < /etc/gleam/version)
    sed -i "s/^PRETTY_NAME=.*/PRETTY_NAME=\"GleamOS ${GVER}\"/" /usr/lib/os-release
    sed -i "s/^VERSION_ID=.*/VERSION_ID=\"${GVER}\"/" /usr/lib/os-release
    sed -i "s/^VERSION=.*/VERSION=\"${GVER}\"/" /usr/lib/os-release
fi

# 6. On AMD Renoir/Cezanne s2idle-only laptops (e.g. Dell Inspiron 7405 2-in-1 with AMD0005),
# apply AMD S0i3 sleep flags safely ONLY on that hardware (never globally on old PCs!).
if [ -d /sys/bus/acpi/devices/AMD0005:00 ] || [ -d /sys/bus/acpi/devices/AMDI0005:00 ]; then
    if [ -f /etc/default/grub.d/99-gleam-sleep.cfg ] && ! grep -q "nvme.noacpi=1" /etc/default/grub.d/99-gleam-sleep.cfg; then
        printf 'GRUB_CMDLINE_LINUX_DEFAULT="$GRUB_CMDLINE_LINUX_DEFAULT acpi.ec_no_wakeup=1 pcie_aspm.policy=powersupersave rtc_cmos.use_acpi_alarm=1 nvme.noacpi=1"\n' >> /etc/default/grub.d/99-gleam-sleep.cfg
    fi
fi

# 7. Ensure Intel VMD / RAID modules are listed for initramfs
if [ -f /etc/initramfs-tools/modules ]; then
    for mod in vmd md_mod raid0 raid1 raid456 dm_raid; do
        grep -qxF "$mod" /etc/initramfs-tools/modules 2>/dev/null || echo "$mod" >> /etc/initramfs-tools/modules
    done
fi

# 8. Refresh GRUB cleanly if installed on disk
if command -v update-grub >/dev/null 2>&1 && [ -f /etc/default/grub ]; then
    update-grub >/dev/null 2>&1 || true
fi

# 9. Activate deep S3 sleep immediately if hardware supports it
if [ -w /sys/power/mem_sleep ] && grep -qw deep /sys/power/mem_sleep 2>/dev/null; then
    echo deep > /sys/power/mem_sleep 2>/dev/null || true
fi
