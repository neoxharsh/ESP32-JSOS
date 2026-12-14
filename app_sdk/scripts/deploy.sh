#!/usr/bin/env bash
set -euo pipefail

# Standalone uploader & hot-runner for ESP32-JSOS over HTTP (/api/upload, /api/eval)
#
# Usage:
#   ./deploy.sh <local_file> <remote_dir> [--run <app_rel_path>] [--host <ip_or_mdns>]
#
# Examples:
#   ./deploy.sh my_app.js apps/tools --run tools/my_app.js
#   ./deploy.sh my_mod.elf lib
#   M5FIRE_HOST=192.168.0.239 ./deploy.sh my_app.js apps/hardware --run hardware/my_app.js

if [ $# -lt 2 ]; then
    echo "Usage: $0 <local_file> <remote_dir> [--run <app_rel_path>] [--host <host>] [--reboot]"
    exit 1
fi

LOCAL_FILE="$1"
REMOTE_DIR="${2#/}"
REMOTE_DIR="${REMOTE_DIR%/}"
shift 2

HOST="${M5FIRE_HOST:-m5fire.local}"
RUN_APP=""
DO_REBOOT=0

while [ $# -gt 0 ]; do
    case "$1" in
        --run)    RUN_APP="$2"; shift 2 ;;
        --host)   HOST="$2"; shift 2 ;;
        --reboot) DO_REBOOT=1; shift ;;
        *)        echo "Unknown option: $1" >&2; exit 1 ;;
    esac
done

if [ ! -f "$LOCAL_FILE" ]; then
    echo "Error: file not found: $LOCAL_FILE" >&2
    exit 1
fi

BASENAME="$(basename "$LOCAL_FILE")"
BASE_URL="http://$HOST"

echo "Uploading $LOCAL_FILE -> /storage/${REMOTE_DIR:+$REMOTE_DIR/}$BASENAME ($BASE_URL)..."
RESP=$(curl -sf -X POST -H "Expect:" --data-binary @"$LOCAL_FILE" \
    "$BASE_URL/api/upload?path=$REMOTE_DIR&name=$BASENAME")
echo "Upload: $RESP"

if [ "$DO_REBOOT" -eq 1 ]; then
    echo "Rebooting device (clears cached .elf modules)..."
    curl -sf -X POST "$BASE_URL/api/reboot" || true
    echo ""
    sleep 7
fi

if [ -n "$RUN_APP" ]; then
    echo "Launching $RUN_APP..."
    curl -sf -X POST "$BASE_URL/api/eval" -d "m5osRunApp(\"$RUN_APP\")"
    echo ""
fi
