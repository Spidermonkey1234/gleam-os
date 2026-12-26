#!/usr/bin/env bash
# Compiles ALL 11 active GleamOS 1.2.3 native C binaries inside the Debian 13 Trixie
# builder chroot (/root/trixie-builder) with strict warnings, strips them, verifies
# shared library linkage (ldd), and installs them into includes.chroot.
set -euo pipefail

SRC_DIR="/mnt/d/cutefish-flow/src"
PROTO_DIR="/mnt/d/cutefish-flow/protocols"
DST_DIR="/mnt/d/cutefish-flow/iso/config/includes.chroot/usr/libexec/cutefish-compat"
CHROOT="/root/trixie-builder"
BUILD_TMP="$CHROOT/tmp/gleam-123-build"

rm -rf "$BUILD_TMP"
mkdir -p "$BUILD_TMP" "$DST_DIR"

cp -f "$SRC_DIR/gleamd.c" \
      "$SRC_DIR/cf-spotlight-ui.c" \
      "$SRC_DIR/gleam-wallpaper-daemon.c" \
      "$SRC_DIR/gleam-wallpaper-ui.c" \
      "$SRC_DIR/gleam-glass-ui.c" \
      "$SRC_DIR/gleam-store-ui.c" \
      "$SRC_DIR/gleam-update-ui.c" \
      "$SRC_DIR/gleam-webapps-ui.c" \
      "$SRC_DIR/gleam-boot-ui.c" \
      "$SRC_DIR/gleam-bench-ui.c" \
      "$SRC_DIR/gleam-welcome-ui.c" \
      "$PROTO_DIR/cutefish-shell-v1.xml" \
      "$PROTO_DIR/cutefish-surface-blur-v1.xml" \
      "$PROTO_DIR/cutefish-window-hints-v1.xml" \
      "$BUILD_TMP/"

sed -i 's/\r$//' "$BUILD_TMP"/*.c "$BUILD_TMP"/*.xml

echo "=== Compiling all 11 GleamOS 1.2.3 native C binaries inside Debian 13 Trixie chroot ==="
chroot "$CHROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin bash -euo pipefail -c '
    cd /tmp/gleam-123-build

    CFLAGS="-O2 -Wall -Wextra -Werror=implicit-function-declaration"
    GTK_FLAGS="$(pkg-config --cflags --libs gtk+-3.0)"
    GTK_WL_FLAGS="$(pkg-config --cflags --libs gtk+-3.0 wayland-client)"
    WP_FLAGS="$(pkg-config --cflags --libs wayland-client wayland-egl egl glesv2 mpv)"

    wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client-protocol.h
    wayland-scanner private-code  /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client-protocol.c

    wayland-scanner client-header cutefish-shell-v1.xml cutefish-shell-v1-client-protocol.h
    wayland-scanner private-code  cutefish-shell-v1.xml cutefish-shell-v1-client-protocol.c

    wayland-scanner client-header cutefish-surface-blur-v1.xml cutefish-surface-blur-v1-client-protocol.h
    wayland-scanner private-code  cutefish-surface-blur-v1.xml cutefish-surface-blur-v1-client-protocol.c

    wayland-scanner client-header cutefish-window-hints-v1.xml cutefish-window-hints-v1-client-protocol.h
    wayland-scanner private-code  cutefish-window-hints-v1.xml cutefish-window-hints-v1-client-protocol.c

    echo " [1/11] gleamd..."
    gcc $CFLAGS -o gleamd gleamd.c $(pkg-config --cflags --libs gio-2.0)

    echo " [2/11] cf-spotlight-ui..."
    gcc $CFLAGS -o cf-spotlight-ui cf-spotlight-ui.c \
        cutefish-surface-blur-v1-client-protocol.c \
        cutefish-window-hints-v1-client-protocol.c \
        $GTK_WL_FLAGS -lm

    echo " [3/11] gleam-wallpaper-daemon..."
    gcc $CFLAGS -o gleam-wallpaper-daemon gleam-wallpaper-daemon.c \
        xdg-shell-client-protocol.c \
        cutefish-shell-v1-client-protocol.c \
        $WP_FLAGS

    echo " [4/11] gleam-wallpaper-ui..."
    gcc $CFLAGS -o gleam-wallpaper-ui gleam-wallpaper-ui.c \
        cutefish-surface-blur-v1-client-protocol.c \
        cutefish-window-hints-v1-client-protocol.c \
        $GTK_WL_FLAGS -lm

    echo " [5/11] gleam-glass-ui..."
    gcc $CFLAGS -o gleam-glass-ui gleam-glass-ui.c $GTK_FLAGS -lm

    echo " [6/11] gleam-store-ui..."
    gcc $CFLAGS -o gleam-store-ui gleam-store-ui.c $GTK_FLAGS

    echo " [7/11] gleam-update-ui..."
    gcc $CFLAGS -o gleam-update-ui gleam-update-ui.c $GTK_FLAGS

    echo " [8/11] gleam-webapps-ui..."
    gcc $CFLAGS -o gleam-webapps-ui gleam-webapps-ui.c $GTK_FLAGS

    echo " [9/11] gleam-boot-ui..."
    gcc $CFLAGS -o gleam-boot-ui gleam-boot-ui.c $GTK_FLAGS

    echo "[10/11] gleam-bench-ui..."
    gcc $CFLAGS -o gleam-bench-ui gleam-bench-ui.c $GTK_FLAGS -lm

    echo "[11/11] gleam-welcome-ui..."
    gcc $CFLAGS -o gleam-welcome-ui gleam-welcome-ui.c $GTK_FLAGS

    BINS=(
        gleamd
        cf-spotlight-ui
        gleam-wallpaper-daemon
        gleam-wallpaper-ui
        gleam-glass-ui
        gleam-store-ui
        gleam-update-ui
        gleam-webapps-ui
        gleam-boot-ui
        gleam-bench-ui
        gleam-welcome-ui
    )
    strip "${BINS[@]}"
    ls -lh "${BINS[@]}"

    echo "=== Verifying ldd shared libraries ==="
    for b in "${BINS[@]}"; do
        if ldd "./$b" | grep -q "not found"; then
            echo "FAIL: missing shared lib in $b:"
            ldd "./$b"
            exit 1
        fi
    done
'

BINS=(
    gleamd
    cf-spotlight-ui
    gleam-wallpaper-daemon
    gleam-wallpaper-ui
    gleam-glass-ui
    gleam-store-ui
    gleam-update-ui
    gleam-webapps-ui
    gleam-boot-ui
    gleam-bench-ui
    gleam-welcome-ui
)
for b in "${BINS[@]}"; do
    cp -f "$BUILD_TMP/$b" "$DST_DIR/$b"
    chmod 0755 "$DST_DIR/$b"
done

# Remove retired gleam-clip-ui binary if present
rm -f "$DST_DIR/gleam-clip-ui"

echo "ALL_11_BINARIES_BUILT_AND_VERIFIED"
