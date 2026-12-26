#!/usr/bin/env bash
# Compiles gleam-wallpaper-daemon (Wayland+EGL+libmpv) and gleam-wallpaper-ui (GTK3 Liquid Glass)
# inside the genuine Debian 13 trixie chroot (/root/trixie-builder).
set -euo pipefail

mkdir -p /root/trixie-builder/tmp/wp-build
cp /mnt/d/cutefish-flow/src/gleam-wallpaper-daemon.c /root/trixie-builder/tmp/wp-build/
cp /mnt/d/cutefish-flow/src/gleam-wallpaper-ui.c /root/trixie-builder/tmp/wp-build/
cp /mnt/d/cutefish-flow/protocols/cutefish-shell-v1.xml /root/trixie-builder/tmp/wp-build/
cp /mnt/d/cutefish-flow/protocols/cutefish-surface-blur-v1.xml /root/trixie-builder/tmp/wp-build/
cp /mnt/d/cutefish-flow/protocols/cutefish-window-hints-v1.xml /root/trixie-builder/tmp/wp-build/
sed -i 's/\r$//' /root/trixie-builder/tmp/wp-build/*.c /root/trixie-builder/tmp/wp-build/*.xml

chroot /root/trixie-builder /bin/bash -e <<'CHROOT_EOF'
cd /tmp/wp-build

# Generate Wayland client protocol headers & glue
wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client-protocol.h
wayland-scanner private-code  /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client-protocol.c

wayland-scanner client-header cutefish-shell-v1.xml cutefish-shell-v1-client-protocol.h
wayland-scanner private-code  cutefish-shell-v1.xml cutefish-shell-v1-client-protocol.c

wayland-scanner client-header cutefish-surface-blur-v1.xml cutefish-surface-blur-v1-client-protocol.h
wayland-scanner private-code  cutefish-surface-blur-v1.xml cutefish-surface-blur-v1-client-protocol.c

wayland-scanner client-header cutefish-window-hints-v1.xml cutefish-window-hints-v1-client-protocol.h
wayland-scanner private-code  cutefish-window-hints-v1.xml cutefish-window-hints-v1-client-protocol.c

# 1. Compile gleam-wallpaper-daemon (Wayland + EGL + GLES2 + libmpv)
gcc -O2 -Wall -Wextra \
    gleam-wallpaper-daemon.c \
    xdg-shell-client-protocol.c \
    cutefish-shell-v1-client-protocol.c \
    -o gleam-wallpaper-daemon \
    $(pkg-config --cflags --libs wayland-client wayland-egl egl glesv2 mpv)
strip gleam-wallpaper-daemon

# 2. Compile gleam-wallpaper-ui (GTK3 + Wayland Liquid Glass + Cairo)
gcc -O2 -Wall -Wextra \
    gleam-wallpaper-ui.c \
    cutefish-surface-blur-v1-client-protocol.c \
    cutefish-window-hints-v1-client-protocol.c \
    -o gleam-wallpaper-ui \
    $(pkg-config --cflags --libs gtk+-3.0 wayland-client) -lm
strip gleam-wallpaper-ui

ls -lh gleam-wallpaper-daemon gleam-wallpaper-ui
CHROOT_EOF

DEST="/mnt/d/cutefish-flow/iso/config/includes.chroot/usr/libexec/cutefish-compat"
mkdir -p "$DEST"
cp /root/trixie-builder/tmp/wp-build/gleam-wallpaper-daemon "$DEST/gleam-wallpaper-daemon"
cp /root/trixie-builder/tmp/wp-build/gleam-wallpaper-ui "$DEST/gleam-wallpaper-ui"
chmod 0755 "$DEST/gleam-wallpaper-daemon" "$DEST/gleam-wallpaper-ui"
echo "BUILD_WALLPAPER_OK"
