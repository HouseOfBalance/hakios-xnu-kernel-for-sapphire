#!/usr/bin/env bash
# Offline OpenDuet RAM diagnostics. No device discovery or transport.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
: "${1:?path to an existing offline dump}"
dump=$(cd "$1" && pwd)
cd "$ROOT"
mkdir -p build/sapphire
python3 tools/boards.py doctor sapphire
python3 tools/gen_headers.py sapphire
LOADER_BUILD_CONFIG=build.config.sapphire LOADER_OUT=build/sapphire bash arch/arm64/boot/build.sh
bash boot/opencore/opencore sapphire-ram "$dump" -o build/sapphire/UEFI-sapphire.img
