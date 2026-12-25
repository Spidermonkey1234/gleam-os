#!/usr/bin/env bash
set -euo pipefail

# shellcheck source=/usr/libexec/cutefish-compat/common.sh
source /usr/libexec/cutefish-compat/common.sh

TARGET="$1"
DIR="$(dirname "$TARGET")"
BASE="$(basename "$TARGET")"
STEM="${BASE%%.*}"
OUT_DIR="$DIR/$STEM"

mkdir -p "$OUT_DIR"
cf_notify "Extracting Archive" "Extracting $BASE to $OUT_DIR..."

if command -v bsdtar >/dev/null 2>&1 && bsdtar -xf "$TARGET" -C "$OUT_DIR" 2>/dev/null; then
    cf_notify "Extracted" "$BASE extracted to $OUT_DIR"
    xdg-open "$OUT_DIR" >/dev/null 2>&1 || true
elif command -v 7z >/dev/null 2>&1 && 7z x -y -o"$OUT_DIR" "$TARGET" >/dev/null 2>&1; then
    cf_notify "Extracted" "$BASE extracted to $OUT_DIR"
    xdg-open "$OUT_DIR" >/dev/null 2>&1 || true
else
    cf_notify "Extraction Failed" "Could not extract $BASE."
    exit 1
fi
