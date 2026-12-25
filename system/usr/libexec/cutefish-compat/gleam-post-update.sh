#!/usr/bin/env bash
# GleamOS 1.1.5 — Post-Update System Finalizer (runs cleanly as root after every OTA extract)
set -euo pipefail

# 1. Fix drop-in permissions (strictly 0644/0440, never 0777)
chmod 0755 /etc/systemd/sleep.conf.d /etc/systemd/logind.conf.d /etc/default/grub.d /etc/sddm.conf.d 2>/dev/null || true
chmod 0644 /etc/systemd/sleep.conf.d/* /etc/systemd/logind.conf.d/* /etc/systemd/zram-generator.conf /etc/default/grub.d/* /etc/sddm.conf.d/* 2>/dev/null || true
chmod 0440 /etc/sudoers.d/10-gleam-pwfeedback 2>/dev/null || true
chmod 0755 /usr/lib/systemd/system-sleep/99-gleam-sleep.sh /usr/bin/gleam-boot /usr/bin/gleam-gpu /usr/bin/gleam-wine-sandbox /usr/bin/gleam-bug-report 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true

# 2. On AMD Renoir/Cezanne s2idle-only laptops (e.g. Dell Inspiron 7405 2-in-1 with AMD0005),
# add nvme.noacpi=1 so NVMe enters full D3cold instead of blocking AMD S0i3 hardware sleep.
if [ -d /sys/bus/acpi/devices/AMD0005:00 ] || [ -d /sys/bus/acpi/devices/AMDI0005:00 ]; then
    if [ -f /etc/default/grub.d/99-gleam-sleep.cfg ] && ! grep -q "nvme.noacpi=1" /etc/default/grub.d/99-gleam-sleep.cfg; then
        printf 'GRUB_CMDLINE_LINUX_DEFAULT="$GRUB_CMDLINE_LINUX_DEFAULT nvme.noacpi=1"\n' >> /etc/default/grub.d/99-gleam-sleep.cfg
    fi
fi

# 3. Refresh GRUB cleanly if installed on disk
if command -v update-grub >/dev/null 2>&1 && [ -f /etc/default/grub ]; then
    update-grub >/dev/null 2>&1 || true
fi

# 4. Activate deep S3 sleep immediately if hardware supports it
if [ -w /sys/power/mem_sleep ] && grep -qw deep /sys/power/mem_sleep 2>/dev/null; then
    echo deep > /sys/power/mem_sleep 2>/dev/null || true
fi
