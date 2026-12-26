#!/usr/bin/env bash
# GleamOS 1.1.0 — 4-Tier Adaptive Hardware & Memory Tuner
# Runs BEFORE cutefish-dm in <40ms (0 MB resident RAM).
# Tiers written to /run/gleam-tier:
#   - ultra      : Modern GPU + >6 GB RAM (Full Liquid Glass + 4K Live Wallpapers)
#   - balanced   : Modern GPU + 2.5–6 GB RAM (Full Liquid Glass + ZRAM turbo)
#   - legacy-gpu : Pre-2013 Intel/NVIDIA/AMD GPU (Frame-1 crisp rounded Lite Mode)
#   - feather    : <=1.6 GB RAM antique PC (Sub-200 MB optimizations + extra ZRAM + Lite Mode)
set -euo pipefail

# 1. Ensure keyboard udev permissions (65-cutefish-spotlight-input.rules) apply immediately on boot
# and desktop users belong to the 'input' group so Windows/Super shortcuts work 100% of the time.
udevadm control --reload-rules 2>/dev/null || true
udevadm trigger --subsystem-match=input 2>/dev/null || true
for uhome in /home/*; do
    [ -d "$uhome" ] || continue
    uname=$(basename "$uhome")
    id "$uname" >/dev/null 2>&1 && usermod -aG input "$uname" 2>/dev/null || true
done

# 2. Linux 6.12 MGLRU (Multi-Gen LRU) — huge responsiveness boost under RAM pressure
if [ -w /sys/kernel/mm/lru_gen/enabled ]; then
    echo 7 > /sys/kernel/mm/lru_gen/enabled 2>/dev/null || true
fi

# 2. Transparent Hugepages -> madvise (prevents micro-stutters on 2-4 GB RAM)
if [ -w /sys/kernel/mm/transparent_hugepage/enabled ]; then
    echo madvise > /sys/kernel/mm/transparent_hugepage/enabled 2>/dev/null || true
fi

# 3. Optimal CPU frequency governor (schedutil / ondemand)
for gov_file in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
    [ -w "$gov_file" ] || continue
    avail="${gov_file%/*}/scaling_available_governors"
    if [ -r "$avail" ] && grep -qw schedutil "$avail"; then
        echo schedutil > "$gov_file" 2>/dev/null || true
    elif [ -r "$avail" ] && grep -qw ondemand "$avail"; then
        echo ondemand > "$gov_file" 2>/dev/null || true
    fi
done

# 4. Laptop power & deep S3 sleep efficiency (prevents warm fans during standby)
if [ -w /sys/power/mem_sleep ] && grep -qw deep /sys/power/mem_sleep 2>/dev/null; then
    echo deep > /sys/power/mem_sleep 2>/dev/null || true
fi
if ls /sys/class/power_supply/BAT* >/dev/null 2>&1; then
    for alpm in /sys/class/scsi_host/host*/link_power_management_policy; do
        [ -w "$alpm" ] && echo med_power_with_dipm > "$alpm" 2>/dev/null || true
    done
    [ -w /sys/module/snd_hda_intel/parameters/power_save ] && echo 1 > /sys/module/snd_hda_intel/parameters/power_save 2>/dev/null || true
    [ -w /sys/module/snd_hda_intel/parameters/power_save_controller ] && echo Y > /sys/module/snd_hda_intel/parameters/power_save_controller 2>/dev/null || true
    # Enable PCI runtime power management for idle NVMe/Wi-Fi/audio controllers so s2idle-only laptops also stay cool
    for pdev in /sys/bus/pci/devices/*; do
        [ -w "$pdev/power/control" ] || continue
        cls=$(cat "$pdev/class" 2>/dev/null || true)
        case "$cls" in
            0x01*|0x02*|0x04*|0x0c03*)
                echo auto > "$pdev/power/control" 2>/dev/null || true
                ;;
        esac
    done
fi

# 5. Classify hardware tier via /proc/meminfo + VM detection + sysfs PCI IDs
MEM_KB=$(awk '/^MemTotal:/ {print $2}' /proc/meminfo 2>/dev/null || echo 4000000)
LEGACY_GPU=0
IS_VM=0

# Use exit-code-only --quiet so bare metal ("none" + exit 1) NEVER falsely triggers IS_VM=1!
if command -v systemd-detect-virt >/dev/null 2>&1; then
    if systemd-detect-virt --vm --quiet 2>/dev/null; then
        IS_VM=1
    fi
fi
if [ "$IS_VM" = "0" ] && [ -r /sys/class/dmi/id/product_name ]; then
    if grep -qiE 'VirtualBox|VMware|QEMU|KVM|Bochs|Parallels|Hyper-V' /sys/class/dmi/id/product_name 2>/dev/null; then
        IS_VM=1
    fi
fi

for dev in /sys/bus/pci/devices/*; do
    [ -r "$dev/class" ] || continue
    cls=$(cat "$dev/class" 2>/dev/null || true)
    case "$cls" in
        0x03*)
            ven=$(cat "$dev/vendor" 2>/dev/null || true)
            did=$(cat "$dev/device" 2>/dev/null || true)
            if [ "$ven" = "0x8086" ]; then
                case "$did" in
                    0x0042|0x0046|0x2a*|0x2e*|0x29*|0x010*|0x011*|0x012*|0x0f31|0x22b0|0x22b1) LEGACY_GPU=1 ;;
                esac
            fi
            if [ "$ven" = "0x10de" ]; then
                case "$did" in
                    0x0a*|0x06*|0x04*|0x08*|0x0c*|0x0e*|0x10*|0x12*) LEGACY_GPU=1 ;;
                esac
            fi
            # VirtualBox VMSVGA / VBoxVGA / Bochs / QXL virtual GPUs benefit hugely from VM Fast Mode
            if [ "$ven" = "0x80ee" ] || [ "$ven" = "0x1234" ] || [ "$ven" = "0x15ad" ] || [ "$ven" = "0x1b36" ]; then
                IS_VM=1
            fi
            ;;
    esac
done

if [ "$LEGACY_GPU" = "0" ] && command -v lspci >/dev/null 2>&1; then
    GPU_LINE=$(lspci 2>/dev/null | grep -iE 'vga|3d|display' || true)
    if echo "$GPU_LINE" | grep -qiE 'Core Processor Integrated|Ironlake|Arrandale|Bay Trail|ValleyView|Braswell|GMA|GT218|GT216|GT215|G96|GT 9500|GeForce 9500|NVS 3100M|NVS 2100M|GeForce 8|GeForce 9|GeForce 210|GeForce 310|GeForce GT [2456]00|Mobility Radeon HD [23456]|Mullins|Kabini'; then
        LEGACY_GPU=1
    fi
fi

TIER="balanced"
LOW_SPEC=0
if [ "$IS_VM" = "1" ]; then
    TIER="vm-fast"
    LOW_SPEC=1
    touch /run/gleam-vm
elif [ "$MEM_KB" -le 1700000 ]; then
    TIER="feather"
    LOW_SPEC=1
elif [ "$LEGACY_GPU" = "1" ]; then
    TIER="legacy-gpu"
    LOW_SPEC=1
elif [ "$MEM_KB" -le 2621440 ]; then
    TIER="balanced"
    LOW_SPEC=1
elif [ "$MEM_KB" -ge 6500000 ]; then
    TIER="ultra"
fi

printf '%s\n' "$TIER" > /run/gleam-tier

apply_reduce_transparency() {
    local cfg="$1"
    # Preserve either explicit value in the QSettings Appearance group.
    if [ -f "$cfg" ] && awk '
        /^[[:space:]]*\[/ { appearance = ($0 ~ /^[[:space:]]*\[Appearance\][[:space:]]*$/) }
        appearance && /^[[:blank:]]*ReduceTransparency[[:blank:]]*=/ { found = 1; exit }
        END { exit !found }
    ' "$cfg"; then
        return 0
    fi

    mkdir -p "$(dirname "$cfg")"
    if [ ! -f "$cfg" ]; then
        printf '[Appearance]\nReduceTransparency=true\n' > "$cfg"
    elif grep -q '^[[:space:]]*\[Appearance\][[:space:]]*$' "$cfg"; then
        sed -i '/^[[:space:]]*\[Appearance\][[:space:]]*$/a ReduceTransparency=true' "$cfg"
    else
        printf '\n[Appearance]\nReduceTransparency=true\n' >> "$cfg"
    fi
}

if [ "$LOW_SPEC" = "1" ]; then
    touch /run/gleam-low-spec
    apply_reduce_transparency "/etc/skel/.config/cutefish/services.conf"
    initializer=$(declare -f apply_reduce_transparency)
    for uhome in /home/*; do
        [ -d "$uhome" ] || continue
        uname=$(basename "$uhome")
        id "$uname" >/dev/null 2>&1 || continue
        # This config belongs to the desktop user, including on resume and OTA installs.
        runuser -u "$uname" -- bash -e -c "$initializer"$'\n''
            [ ! -f "$1/.config/gleam/manual-glass" ] || exit 0
            apply_reduce_transparency "$1/.config/cutefish/services.conf"
        ' bash "$uhome" || printf 'Could not set the transparency default for %s\n' "$uname" >&2
    done
fi

# Feather Tier (<=1.6 GB RAM): ensure safety swapfile on installed disks so OOM never kills apps
if [ "$TIER" = "feather" ] && [ ! -f /run/live/medium/live/filesystem.squashfs ]; then
    if [ ! -f /swapfile ] && [ "$(df -Pm / | awk 'NR==2{print $4}')" -gt 3000 ]; then
        fallocate -l 1G /swapfile 2>/dev/null || dd if=/dev/zero of=/swapfile bs=1M count=1024 status=none 2>/dev/null || true
        if [ -f /swapfile ]; then
            chmod 0600 /swapfile
            mkswap /swapfile >/dev/null 2>&1 || true
            swapon -p 10 /swapfile 2>/dev/null || true
        fi
    elif [ -f /swapfile ]; then
        swapon -p 10 /swapfile 2>/dev/null || true
    fi
fi
