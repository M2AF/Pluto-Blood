#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${PLUTO_IMAGE:-pluto-blood-dev}"
BLOOD_HOME="${BLOOD_HOME:-$HOME/.blood}"
BLOOD_CACHE="${BLOOD_CACHE:-$HOME/.cache/blood}"

mkdir -p "$BLOOD_CACHE" "$ROOT/dist"

if [ "${1:-}" = "image" ]; then
    exec podman build -t "$IMAGE" -f "$ROOT/container/Containerfile" "$ROOT/container"
fi

PODMAN_ARGS=(
    run --rm --init
    --security-opt label=disable
    -v "$ROOT:/src:Z"
    -v "$BLOOD_HOME:/blood:ro"
    -v "$BLOOD_CACHE:/root/.cache/blood"
    -e "BLOOD_HOME=/blood"
    -e "BLOOD_CC=clang-18"
    -e "BLOOD_TOOLCHAIN=local"
    -e "BLOOD_TOOLCHAIN_AUTO=0"
    -e "PATH=/blood/bin:/usr/local/bin:/usr/bin:/bin"
    -w /src
)

case "${1:-}" in
    build)
        shift
        exec podman "${PODMAN_ARGS[@]}" "$IMAGE" bash -lc '
            set -euo pipefail
            mkdir -p /src/dist/magic-guard /src/dist/psl
            cp -f /src/assets/magic-guard/*.txt /src/dist/magic-guard/
            cp -f /src/assets/psl/public_suffix_list.dat /src/dist/psl/
            blood build pluto_guard --emit cdylib -o /src/dist/libpluto_guard.so
            blood build pluto_app.main -o /src/dist/pluto
            ls -lh /src/dist/pluto /src/dist/libpluto_guard.so
        '
        ;;
    e2e)
        shift
        exec podman "${PODMAN_ARGS[@]}" \
            -e "PLUTO=/src/dist/pluto" \
            -e "PLUTO_GUARD_DIR=/src/dist" \
            "$IMAGE" python3 /src/test/e2e.py "$@"
        ;;
    e2e-agents)
        shift
        exec podman "${PODMAN_ARGS[@]}" \
            -e "PLUTO=/src/dist/pluto" \
            -e "PLUTO_GUARD_DIR=/src/dist" \
            "$IMAGE" python3 /src/test/agents.py "$@"
        ;;
    shell)
        exec podman "${PODMAN_ARGS[@]}" -it "$IMAGE" bash
        ;;
    *)
        exec podman "${PODMAN_ARGS[@]}" "$IMAGE" "$@"
        ;;
esac
