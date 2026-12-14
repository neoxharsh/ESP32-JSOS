#!/usr/bin/env bash
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <source.c> [output.elf]"
    exit 1
fi

SRC="$1"
OUT="${2:-${SRC%.c}.elf}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK_DIR="$(dirname "$SCRIPT_DIR")"
SYM_FILE="$SDK_DIR/symbols/exported_symbols.txt"

if ! command -v xtensa-esp32-elf-gcc >/dev/null 2>&1; then
    if [ -f "$HOME/.espressif/python_env/idf5.3_py3.13_env/bin/activate" ] && [ -f "$HOME/esp-idf/export.sh" ]; then
        # Fallback to default ESP-IDF 5.3 toolchain install if not already in PATH
        . "$HOME/.espressif/python_env/idf5.3_py3.13_env/bin/activate"
        . "$HOME/esp-idf/export.sh" >/dev/null 2>&1
    else
        echo "Error: xtensa-esp32-elf-gcc not found in PATH." >&2
        echo "Source your Xtensa ESP32 toolchain or ESP-IDF export.sh first." >&2
        exit 1
    fi
fi

xtensa-esp32-elf-gcc \
    -mlongcalls -fno-common -fPIC -O2 -shared \
    -I"$SDK_DIR/include" \
    -include "$SDK_DIR/include/compat.h" \
    -nostdlib -e js_init_module \
    "$SRC" -o "$OUT"

echo "Built $OUT ($(stat -c%s "$OUT") bytes)"

if command -v xtensa-esp32-elf-size >/dev/null 2>&1; then
    xtensa-esp32-elf-size "$OUT"
fi

# Audit undefined symbols against firmware symbol export table
if command -v xtensa-esp32-elf-nm >/dev/null 2>&1 && [ -f "$SYM_FILE" ]; then
    UNDEFS=$(xtensa-esp32-elf-nm -u "$OUT" | awk '{print $NF}')
    MISSING=()
    for sym in $UNDEFS; do
        if ! grep -qxF "$sym" "$SYM_FILE"; then
            MISSING+=("$sym")
        fi
    done
    if [ ${#MISSING[@]} -gt 0 ]; then
        echo "" >&2
        echo "ERROR: Unresolved symbol(s) NOT exported by ESP32-JSOS firmware:" >&2
        for m in "${MISSING[@]}"; do
            echo "  - $m" >&2
        done
        echo "Hints: avoid runtime float '/' (__divsf3), double math (__extendsfdf2), or unexported libc/QuickJS APIs." >&2
        exit 2
    fi
    echo "Symbol check OK: all $(echo "$UNDEFS" | wc -w) undefined symbol(s) resolved by firmware."
fi
