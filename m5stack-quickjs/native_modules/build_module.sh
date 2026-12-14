#!/usr/bin/env bash
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <source.c> [output.elf]"
    exit 1
fi

SRC="$1"
OUT="${2:-${SRC%.c}.elf}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJ_DIR="$(dirname "$SCRIPT_DIR")"

if ! command -v xtensa-esp32-elf-gcc >/dev/null 2>&1; then
    . ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
    . ~/esp-idf/export.sh >/dev/null 2>&1
fi

xtensa-esp32-elf-gcc \
    -mlongcalls -fno-common -fPIC -O2 -shared \
    -I"$PROJ_DIR/main" \
    -include "$PROJ_DIR/main/compat.h" \
    -nostdlib -e js_init_module \
    "$SRC" -o "$OUT"

echo "Built $OUT ($(stat -c%s "$OUT") bytes)"
