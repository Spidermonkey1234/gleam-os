#!/usr/bin/env bash
# GleamOS 1.2.3 — Safe System Sleep Pre/Post Hook
# - Pauses 4K live video wallpaper GPU decoding cleanly before suspend (resumes on wake)
# - Drops ACPI platform_profile to low-power/quiet during suspend so fans drop to 0 RPM
# - Never overrides firmware mem_sleep mode (prevents black-screen wake hangs on Modern Standby laptops!)
# - Runs gleam-hw-tune.sh --resume (wake-only path; never re-triggers udev/usermod on wake!)
set -u

ACTION="${1:-}"
PROF_FILE="/sys/firmware/acpi/platform_profile"
PROF_AVAIL="/sys/firmware/acpi/platform_profile_choices"
PROF_SAVE="/run/gleam-prev-platform-profile"

case "$ACTION" in
    pre)
        pkill -STOP -f '[/]usr/libexec/cutefish-compat/gleam-wallpaper-daemon' 2>/dev/null || true

        if [ -r "$PROF_FILE" ] && [ -w "$PROF_FILE" ] && [ -r "$PROF_AVAIL" ]; then
            cat "$PROF_FILE" > "$PROF_SAVE" 2>/dev/null || true
            if grep -qw low-power "$PROF_AVAIL" 2>/dev/null; then
                echo low-power > "$PROF_FILE" 2>/dev/null || true
            elif grep -qw quiet "$PROF_AVAIL" 2>/dev/null; then
                echo quiet > "$PROF_FILE" 2>/dev/null || true
            fi
        fi

        sync || true
        ;;
    post)
        if [ -f "$PROF_SAVE" ] && [ -w "$PROF_FILE" ]; then
            PREV=$(cat "$PROF_SAVE" 2>/dev/null || true)
            [ -n "$PREV" ] && echo "$PREV" > "$PROF_FILE" 2>/dev/null || true
            rm -f "$PROF_SAVE"
        fi

        pkill -CONT -f '[/]usr/libexec/cutefish-compat/gleam-wallpaper-daemon' 2>/dev/null || true

        if [ -w /sys/bus/i2c/devices/i2c-ELAN0000:00/power/control ]; then
            echo on > /sys/bus/i2c/devices/i2c-ELAN0000:00/power/control 2>/dev/null || true
            echo 1 > /sys/bus/i2c/devices/i2c-ELAN0000:00/calibrate 2>/dev/null || true
        fi

        /usr/libexec/cutefish-compat/gleam-hw-tune.sh --resume >/dev/null 2>&1 || true

        pkill -HUP -x gleamd 2>/dev/null || true
        ;;
esac
exit 0
