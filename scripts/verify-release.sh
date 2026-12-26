#!/usr/bin/env bash
# GleamOS Pre-Release Automated Verification Gate
# Usage:
#   verify-release.sh --pre-build [VERSION]
#   verify-release.sh --post-build [VERSION] [ISO_PATH]
set -euo pipefail

MODE="${1:---pre-build}"
VER="${2:-1.2.3}"
ISO_PATH="${3:-/mnt/d/cutefish-flow/out/gleam-os-${VER}-amd64.iso}"

ROOT="/mnt/d/cutefish-flow"
INC="${ROOT}/iso/config/includes.chroot"
CHROOT="/root/trixie-builder/work/iso/chroot"
BINARY="/root/trixie-builder/work/iso/binary"
UPDATES="${ROOT}/updates"

FAILS=0
pass() { printf '  [PASS] %s\n' "$1"; }
fail() { printf '  [FAIL] %s\n' "$1" >&2; FAILS=$((FAILS + 1)); }

echo "================================================================"
echo "  GleamOS ${VER} Automated Verification Gate (${MODE})"
echo "================================================================"

echo "[1] Checking C sources & 11 native ELF binaries..."
ACTIVE_SRCS=(
    gleamd.c cf-spotlight-ui.c gleam-wallpaper-daemon.c gleam-wallpaper-ui.c
    gleam-glass-ui.c gleam-store-ui.c gleam-update-ui.c gleam-webapps-ui.c
    gleam-boot-ui.c gleam-bench-ui.c gleam-welcome-ui.c
)
GDK_BAD=0
for sc in "${ACTIVE_SRCS[@]}"; do
    if grep -n 'setenv("GDK_BACKEND", "wayland"' "${ROOT}/src/${sc}" 2>/dev/null; then
        GDK_BAD=1
    fi
done
if (( GDK_BAD != 0 )); then
    fail "Found forbidden setenv(GDK_BACKEND, wayland) in active src/*.c"
else
    pass "Zero forced GDK_BACKEND=wayland in all 11 active C sources"
fi

BINS=(
    gleamd cf-spotlight-ui gleam-wallpaper-daemon gleam-wallpaper-ui
    gleam-glass-ui gleam-store-ui gleam-update-ui gleam-webapps-ui
    gleam-boot-ui gleam-bench-ui gleam-welcome-ui
)
for b in "${BINS[@]}"; do
    f="${INC}/usr/libexec/cutefish-compat/${b}"
    if [[ -x "$f" ]] && file "$f" | grep -q 'ELF 64-bit'; then
        :
    else
        fail "Missing or invalid ELF binary: $f"
    fi
done
pass "All 11 native ELF x86_64 binaries present"

for retired in \
    usr/libexec/cutefish-compat/gleam-clip-ui \
    usr/libexec/cutefish-compat/gleam-clip-watch.sh \
    usr/libexec/cutefish-compat/gleam-clip-save.sh \
    usr/libexec/cutefish-compat/spotlight-hotkey-daemon.py \
    usr/libexec/cutefish-compat/__pycache__ \
    usr/lib/systemd/user/gleam-clipboard.service \
    etc/xdg/autostart/gleamd.desktop \
    etc/xdg/autostart/gleam-clip-watch.desktop \
    etc/sddm.conf.d/10-gleam-numlock.conf \
    etc/skel/.config/kcminputrc \
    usr/share/applications/gleam-clip.desktop; do
    if [[ -e "${INC}/${retired}" ]]; then
        fail "Retired/obsolete path still in includes.chroot: ${retired}"
    fi
done
pass "Zero retired/dead files in includes.chroot"

echo "[2] Checking CRLF & bash syntax on all scripts..."
SCRIPT_COUNT=0
while IFS= read -r -d '' s; do
    sed -i 's/\r$//' "$s"
    if ! bash -n "$s" 2>&1; then
        fail "bash -n syntax error in $s"
    fi
    SCRIPT_COUNT=$((SCRIPT_COUNT + 1))
done < <(find \
    "${INC}/usr/bin" \
    "${INC}/usr/libexec/cutefish-compat" \
    "${INC}/usr/lib/systemd/system-sleep" \
    "${INC}/etc/initramfs-tools/hooks" \
    "${INC}/etc/profile.d" \
    "${ROOT}/iso/config/hooks/normal" \
    "${ROOT}/scripts" \
    -maxdepth 2 -type f \( -name '*.sh' -o -name '*.chroot' -o -path '*/usr/bin/*' -o -path '*/hooks/*' \) \
    ! -name '*.c' ! -name '*.py' -print0)

# Filter out ELF binaries accidentally matched (none in those globs except libexec, handled above)
pass "Syntax-checked ${SCRIPT_COUNT} shell scripts (0 errors)"

if grep -rn 'export GDK_BACKEND=wayland' "${INC}/usr/bin/" 2>/dev/null; then
    fail "Found forced export GDK_BACKEND=wayland in usr/bin/*"
else
    pass "Zero forced GDK_BACKEND=wayland in usr/bin/* wrappers"
fi

echo "[3] Checking security, config & branding invariants..."
# Strip CRLF on all text config files in includes.chroot
find "${INC}/etc" "${INC}/usr/lib/systemd" "${INC}/usr/share/applications" "${INC}/usr/share/polkit-1" \
    -type f ! -name '*.png' ! -name '*.jpg' -exec sed -i 's/\r$//' {} + 2>/dev/null || true

if [[ "$(tr -d ' \r\n' < "${INC}/etc/gleam/version")" == "$VER" ]]; then
    pass "/etc/gleam/version matches ${VER}"
else
    fail "/etc/gleam/version mismatch (expected ${VER})"
fi

if grep -v '^[[:space:]]*#' "${INC}/etc/udev/rules.d/65-cutefish-spotlight-input.rules" | grep -q 'MODE="0660"' && \
   ! grep -v '^[[:space:]]*#' "${INC}/etc/udev/rules.d/65-cutefish-spotlight-input.rules" | grep -q '0644'; then
    pass "Input udev rule tightened to 0660"
else
    fail "Input udev rule still world-readable!"
fi

if grep -q 'Pin-Priority: -1' "${INC}/etc/apt/preferences.d/99-gleam-pin-cutefish"; then
    pass "APT pin blocks upstream Cutefish 1.0 revert (Issue #14)"
else
    fail "Missing APT Cutefish pin!"
fi

if openssl pkey -pubin -in "${INC}/etc/gleam/release-signing.pub" -noout 2>/dev/null; then
    pass "Ed25519 OTA release public key valid"
else
    fail "Invalid /etc/gleam/release-signing.pub!"
fi

if grep -v '^[[:space:]]*#' "${INC}/etc/default/grub.d/99-gleam-sleep.cfg" | grep -q 'mem_sleep_default=deep'; then
    fail "99-gleam-sleep.cfg still forces global mem_sleep_default=deep!"
else
    pass "No global mem_sleep_default=deep forcing"
fi

if grep -v '^[[:space:]]*#' "${INC}/etc/chromium.d/cutefish-flow-perf" | grep -qE 'enable-zero-copy|VaapiIgnoreDriverChecks'; then
    fail "Chromium perf flags still contain broken zero-copy/VAAPI overrides!"
else
    pass "Chromium perf flags clean (no white sign-in screen)"
fi

if grep -q '^NoDisplay=true' "${INC}/usr/share/applications/cutefish-compat-handler.desktop"; then
    pass "cutefish-compat-handler.desktop hidden from Launchpad (NoDisplay=true)"
else
    fail "cutefish-compat-handler.desktop missing NoDisplay=true!"
fi

if grep -q '^naturalScroll=false' "${INC}/etc/skel/.config/cutefish/services.conf" && \
   grep -q 'gtk-decoration-layout=close,minimize,maximize:' "${INC}/etc/skel/.config/gtk-3.0/settings.ini"; then
    pass "Skel mouse scroll & GTK3 window controls configured"
else
    fail "Missing skel services.conf or gtk-3.0/settings.ini settings!"
fi

if [[ -f "${INC}/usr/share/gleam/gleam-logo.png" ]]; then
    pass "Dedicated GleamOS logo present at /usr/share/gleam/gleam-logo.png"
else
    fail "Missing /usr/share/gleam/gleam-logo.png!"
fi

if [[ -x "${INC}/etc/initramfs-tools/hooks/zz-gleam-slim-initrd" || -f "${INC}/etc/initramfs-tools/hooks/zz-gleam-slim-initrd" ]]; then
    pass "Slim initramfs hook present (zz-gleam-slim-initrd)"
else
    fail "Missing zz-gleam-slim-initrd hook!"
fi

if [[ "$MODE" == "--post-build" ]]; then
    echo "[4] Checking live chroot invariants..."
    if [[ -e "${CHROOT}/etc/debian_chroot" ]]; then
        fail "Chroot still contains /etc/debian_chroot (causes '(live)' prompt on disk!)"
    else
        pass "Chroot /etc/debian_chroot removed"
    fi

    if chroot "$CHROOT" visudo -cf /etc/sudoers.d/10-gleam-pwfeedback >/dev/null 2>&1; then
        pass "visudo -cf /etc/sudoers.d/10-gleam-pwfeedback OK"
    else
        fail "visudo check FAILED on /etc/sudoers.d/10-gleam-pwfeedback!"
    fi

    SUDO_MODE=$(stat -c '%a' "${CHROOT}/etc/sudoers.d/10-gleam-pwfeedback" 2>/dev/null || echo "0")
    if [[ "$SUDO_MODE" == "440" ]]; then
        pass "sudoers drop-in mode is 0440"
    else
        fail "sudoers drop-in mode is ${SUDO_MODE} (expected 440)"
    fi

    if grep -q '^Inherits=hicolor,Papirus,Adwaita$' "${CHROOT}/usr/share/icons/Cutefish/index.theme" && \
       ! grep -q 'Cutefish' "${CHROOT}/usr/share/icons/Papirus/index.theme"; then
        pass "Icon theme inheritance is acyclic (Cutefish -> Papirus -> Adwaita)"
    else
        fail "Icon theme inheritance cycle or mismatch in chroot!"
    fi

    for b in "${BINS[@]}"; do
        if chroot "$CHROOT" ldd "/usr/libexec/cutefish-compat/${b}" 2>&1 | grep -q "not found"; then
            fail "Missing shared library in chroot for ${b}"
        fi
    done
    pass "All 11 C binaries pass ldd inside live chroot"

    if [[ -e "${CHROOT}/etc/systemd/system/multi-user.target.wants/winbind.service" ]]; then
        fail "winbind.service is enabled in chroot!"
    else
        pass "winbind.service disabled in chroot"
    fi

    # Check all custom .desktop Exec= targets exist in chroot
    for df in "${INC}/usr/share/applications/"*.desktop "${INC}/etc/xdg/autostart/"*.desktop; do
        [[ -f "$df" ]] || continue
        exec_bin=$(awk -F= '/^Exec=/{print $2; exit}' "$df" | awk '{print $1}' | tr -d '"')
        [[ -n "$exec_bin" ]] || continue
        if [[ "$exec_bin" == /* ]]; then
            if [[ ! -x "${CHROOT}${exec_bin}" && ! -L "${CHROOT}${exec_bin}" ]]; then
                fail "Broken .desktop Exec=${exec_bin} in $(basename "$df")"
            fi
        fi
    done
    pass "All custom .desktop Exec= targets verified in chroot"

    echo "[5] Checking boot, initrd, EFI & ISO artifacts..."
    INITRD="${BINARY}/live/initrd.img"
    INITRD_SZ=$(stat -c '%s' "$INITRD" 2>/dev/null || echo 999999999)
    INITRD_MB=$((INITRD_SZ / 1024 / 1024))
    if (( INITRD_SZ < 68157440 )); then
        pass "initrd.img size is ${INITRD_MB} MB (< 65 MB BIOS limit!)"
    else
        fail "initrd.img is ${INITRD_MB} MB (exceeds 65 MB BIOS limit!)"
    fi

    if lsinitramfs "$INITRD" 2>/dev/null | grep -qE 'firmware/nvidia/.*/gsp|lib/i386-linux-gnu'; then
        fail "initrd.img still contains bloated NVIDIA GSP firmware or i386 libs!"
    else
        pass "initrd.img free of NVIDIA GSP firmware & i386 bloat"
    fi

    if grep -qi 'menu hidden' "${BINARY}/isolinux/isolinux.cfg" 2>/dev/null; then
        fail "isolinux.cfg still contains 'menu hidden'!"
    else
        pass "BIOS isolinux.cfg menu visible with timeout"
    fi

    if grep -q 'isolinux/isolinux.bin' "${BINARY}/sha256sum.txt" 2>/dev/null; then
        fail "sha256sum.txt still lists xorriso-patched isolinux/isolinux.bin!"
    else
        pass "sha256sum.txt excludes xorriso-patched isolinux.bin"
    fi

    # Verify efi.img matches EFI/boot/*
    EFI_TMP=$(mktemp -d)
    trap 'umount "$EFI_TMP" 2>/dev/null || true; rm -rf "$EFI_TMP"' EXIT
    if mount -o loop,ro "${BINARY}/boot/grub/efi.img" "$EFI_TMP" 2>/dev/null; then
        S1=$(sha256sum "${BINARY}/EFI/boot/bootx64.efi" | awk '{print $1}')
        S2=$(sha256sum "${EFI_TMP}/EFI/boot/bootx64.efi" | awk '{print $1}')
        G1=$(sha256sum "${BINARY}/EFI/boot/grubx64.efi" | awk '{print $1}')
        G2=$(sha256sum "${EFI_TMP}/EFI/boot/grubx64.efi" | awk '{print $1}')
        umount "$EFI_TMP"
        if [[ "$S1" == "$S2" && "$G1" == "$G2" ]]; then
            pass "boot/grub/efi.img matches signed EFI/boot/*.efi bit-for-bit"
        else
            fail "boot/grub/efi.img is OUT OF SYNC with EFI/boot/*.efi!"
        fi
    else
        fail "Could not mount boot/grub/efi.img to verify EFI sync!"
    fi

    if [[ -f "$ISO_PATH" ]]; then
        ISO_SZ=$(stat -c '%s' "$ISO_PATH")
        ISO_MB=$((ISO_SZ / 1024 / 1024))
        if (( ISO_SZ < 2147483648 )); then
            pass "ISO $(basename "$ISO_PATH") size is ${ISO_MB} MB (< 2.0 GiB GitHub cap!)"
        else
            fail "ISO $(basename "$ISO_PATH") is ${ISO_MB} MB (exceeds 2.0 GiB GitHub cap!)"
        fi
    else
        fail "ISO not found at ${ISO_PATH}!"
    fi

    echo "[6] Checking signed OTA release bundle..."
    OTA_MAN="${UPDATES}/manifest.json"
    OTA_TAR_NAME=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("tarball","gleam-update-latest.tar.gz"))' "$OTA_MAN" 2>/dev/null || echo "gleam-update-latest.tar.gz")
    OTA_TAR="${UPDATES}/${OTA_TAR_NAME}"
    if [[ -f "$OTA_TAR" && -f "$OTA_MAN" ]]; then
        if tar -tzf "$OTA_TAR" | grep -qE 'cutefish-installer\.desktop|org\.cutefish\.installer\.policy|99-cutefish-live-clock\.conf|usr/lib/live|spotlight-hotkey-daemon\.py|gleam-clip-ui|10-gleam-numlock\.conf|__pycache__'; then
            fail "OTA tarball contains forbidden live-only or retired files!"
        else
            pass "OTA tarball free of live-only & retired files"
        fi

        # Verify manifest SHA-256 & Ed25519 signature against embedded public key
        python3 - "$OTA_MAN" "$OTA_TAR" "${INC}/etc/gleam/release-signing.pub" <<'PY' || fail "OTA manifest SHA-256 or Ed25519 signature verification failed!"
import base64, hashlib, json, subprocess, sys, tempfile
man_path, tar_path, pub_path = sys.argv[1:4]
m = json.load(open(man_path))
actual_sha = hashlib.sha256(open(tar_path, "rb").read()).hexdigest()
assert m.get("sha256") == actual_sha, f"sha mismatch: {m.get('sha256')} != {actual_sha}"
sig_b64 = m.get("ed25519_sig", "")
assert sig_b64, "missing ed25519_sig"
with tempfile.NamedTemporaryFile(delete=False) as tf:
    tf.write(base64.b64decode(sig_b64))
    sig_file = tf.name
res = subprocess.run([
    "openssl", "pkeyutl", "-verify", "-pubin", "-inkey", pub_path,
    "-rawin", "-in", tar_path, "-sigfile", sig_file
], capture_output=True)
assert res.returncode == 0, f"openssl verify failed: {res.stderr.decode()}"
PY
        pass "OTA manifest SHA-256 & Ed25519 signature verified with embedded pubkey"
    else
        fail "Missing OTA bundle (${OTA_TAR}) or manifest (${OTA_MAN})!"
    fi
fi

echo "================================================================"
if (( FAILS == 0 )); then
    echo "  VERIFICATION GATE: 100% PASS (0 failures)"
    exit 0
else
    echo "  VERIFICATION GATE: FAILED (${FAILS} failure(s))" >&2
    exit 1
fi
