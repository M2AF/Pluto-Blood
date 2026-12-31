#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PLUTO_GUARD_DIR="$ROOT/dist"
export PLUTO_ASSETS_DIR="$ROOT/assets"

if [ ! -x "$ROOT/dist/pluto" ] || [ ! -f "$ROOT/dist/libpluto_guard.so" ]; then
    echo "Pluto Blood binaries not found in $ROOT/dist — run ./container/build.sh build first." >&2
    exit 1
fi

exec "$ROOT/dist/pluto" "$@"
