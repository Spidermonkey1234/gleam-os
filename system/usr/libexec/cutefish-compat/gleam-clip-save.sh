#!/usr/bin/env bash
# Saves clipboard text entry cleanly into ~/.cache/gleam/clipboard.tsv (max 40 unique items)
set -euo pipefail

DIR="${HOME}/.cache/gleam"
FILE="${DIR}/clipboard.tsv"
mkdir -p "$DIR"

python3 - "$FILE" <<'PY'
import os, sys, time

path = sys.argv[1]
raw = sys.stdin.buffer.read(65536)
if not raw:
    sys.exit(0)
try:
    text = raw.decode("utf-8", errors="replace")
except Exception:
    sys.exit(0)
if not text.strip():
    sys.exit(0)

esc = (text
       .replace("\\", "\\\\")
       .replace("\t", "\\t")
       .replace("\r", "\\r")
       .replace("\n", "\\n"))

now = int(time.time())
entries = []
if os.path.exists(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if "\t" not in line:
                continue
            ts, body = line.split("\t", 1)
            if body == esc:
                continue
            entries.append(f"{ts}\t{body}")

entries.insert(0, f"{now}\t{esc}")
entries = entries[:40]
tmp = path + ".tmp"
with open(tmp, "w", encoding="utf-8") as f:
    for e in entries:
        f.write(e + "\n")
os.replace(tmp, path)
PY
