#!/usr/bin/env bash
set -euo pipefail

# GleamOS 1.2.3 — Safe Archive Extractor
# Fixes Issue #17.5: strips ONLY known archive extensions (preserves dots in filenames
# like `my.file.tar.gz` -> `my.file/` and `.hidden.zip` -> `.hidden/`), checks writable dir,
# never hangs on password-protected archives, cleans up empty folders on failure.

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh
cf_init_wayland_env

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Usage: $0 <archive-file>" >&2
    exit 1
fi

TARGET=$(cf_decode_uri "$1")
if [[ ! -f "$TARGET" ]]; then
    cf_notify "Extraction Failed" "File not found: $(basename -- "$TARGET")"
    exit 1
fi

DIR=$(dirname "$TARGET")
if [[ ! -w "$DIR" ]]; then
    DIR="${HOME}/Downloads"
    mkdir -p "$DIR"
fi

BASE=$(basename -- "$TARGET")
LOWER="${BASE,,}"
STEM="$BASE"

for ext in .tar.gz .tar.bz2 .tar.xz .tar.zst .tar.lz .tar.lzma \
           .tgz .tbz2 .txz .tzst .zip .rar .7z .tar .gz .bz2 .xz .zst .iso; do
    if [[ "$LOWER" == *"$ext" && ${#BASE} -gt ${#ext} ]]; then
        STEM="${BASE:0:${#BASE}-${#ext}}"
        break
    fi
done
[[ -n "$STEM" && "$STEM" != "." && "$STEM" != ".." ]] || STEM="${BASE}-extracted"

OUT_DIR="$DIR/$STEM"
if [[ -e "$OUT_DIR" && ! -d "$OUT_DIR" ]]; then
    OUT_DIR="${DIR}/${STEM}-extracted"
fi

CREATED_NEW=0
if [[ ! -d "$OUT_DIR" ]]; then
    mkdir -p "$OUT_DIR"
    CREATED_NEW=1
fi

cf_notify "Extracting Archive" "Extracting $BASE to $OUT_DIR..."

if command -v bsdtar >/dev/null 2>&1 && bsdtar -xf "$TARGET" -C "$OUT_DIR" 2>/dev/null; then
    cf_notify "Extracted" "$BASE extracted to $OUT_DIR"
    xdg-open "$OUT_DIR" >/dev/null 2>&1 || true
elif command -v 7z >/dev/null 2>&1 && 7z x -y -p"" -o"$OUT_DIR" "$TARGET" >/dev/null 2>&1; then
    cf_notify "Extracted" "$BASE extracted to $OUT_DIR"
    xdg-open "$OUT_DIR" >/dev/null 2>&1 || true
else
    if [[ "$CREATED_NEW" == "1" ]]; then
        rmdir "$OUT_DIR" 2>/dev/null || true
    fi
    cf_notify "Extraction Failed" "Could not extract $BASE (unsupported format or password-protected)."
    exit 1
fi
