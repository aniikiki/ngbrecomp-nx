#!/usr/bin/env bash
# Build the complete Switch player without mounting earlier game build outputs.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
tools="$root/packaging/switch"
out="$root/build/switch-player"
image=${SWITCH_IMAGE:-ngb-switch-player:dk29.2}
jobs=${NGB_BUILD_JOBS:-3}
keep=0
check=0
usage() {
    echo 'Usage: bash packaging/switch/build-player.sh [--check] [--keep-work] [GAME_FILES_DIR | DISC.xiso]'
}
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help|-h) usage; exit 0 ;;
        --keep-work) keep=1 ;;
        --check) check=1 ;;
        -*) usage >&2; exit 2 ;;
        *) break ;;
    esac
    shift
done
if [[ $# -gt 1 || ! "$jobs" =~ ^[1-9][0-9]*$ ]]; then usage >&2; exit 2; fi
disc=${1:-${NGB_GAME_DIR:-"$root/game_files"}}
if [[ $# -eq 0 && -z "${NGB_GAME_DIR:-}" && ! -f "$disc/default.xbe" && -f "$root/disc/ngb.xiso" ]]; then
    disc="$root/disc/ngb.xiso"
fi
if [[ -d "$disc" && -f "$disc/default.xbe" && -f "$disc/NinjaTrilogy.xbe" ]]; then
    game=$(cd "$disc" && pwd -P)
elif [[ -f "$disc" ]]; then
    iso="$(cd "$(dirname "$disc")" && pwd -P)/$(basename "$disc")"
else
    echo 'Provide your extracted disc with default.xbe and NinjaTrilogy.xbe, or a disc XISO.' >&2
    exit 2
fi
docker info >/dev/null
mkdir -p "$out" "$root/game_files"
# Keep independent builds out of each other's driver checkout and dist folder.
if ! mkdir "$out/.building" 2>/dev/null; then
    echo "Another build owns $out/.building. Check it before removing a stale lock." >&2
    exit 1
fi
work=''
cleanup() {
    if [[ -n "$work" ]]; then
        if [[ "$keep" == 1 ]]; then
            echo "Private work tree retained in $work"
        elif [[ "$work" == "$out"/work.* ]]; then
            rm -rf -- "$work"
        fi
    fi
    rmdir "$out/.building"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
work=$(mktemp -d "$out/work.XXXXXXXX")
mkdir -p "$work/vendor" "$out/downloads"
# Default builds own their pinned driver tree. An explicit NXVK_DIR is only
# inspected and mounted read-only, never patched or rebuilt.
if [[ -n "${NXVK_DIR:-}" ]]; then
    nxvk=$(cd "$NXVK_DIR" && pwd -P)
    mode=--prebuilt
else
    nxvk="$out/nxvk"
    mode=--driver-only
fi
if [[ "$check" == 1 ]]; then mode=--image-only; fi
if [[ "$check" == 0 ]] || ! docker image inspect "$image" >/dev/null 2>&1; then
    NXVK_DIR="$nxvk" SWITCH_IMAGE="$image" bash "$tools/build-nxvk.sh" "$mode"
fi
docker_args=(--rm --cpus=4 --memory=6700m --user "$(id -u):$(id -g)" -e HOME=/tmp
             -e PYTHONDONTWRITEBYTECODE=1 -e NGB_BUILD_JOBS="$jobs" -v "$root:/work:ro")
if [[ -n "${iso:-}" ]]; then
    game="$work/disc"
    mkdir "$game"
    docker run "${docker_args[@]}" -v "$iso:/input.xiso:ro" -v "$game:/disc" \
        -w /work/xboxrecomp "$image" python3 -m tools.xiso unpack /input.xiso -o /disc
fi
docker_args+=(-w /work -v "$work:/work/build" -v "$game:/work/game_files:ro"
              -v "$work/vendor:/work/xboxrecomp/third_party:ro")
if [[ "$check" == 1 ]]; then
    docker run "${docker_args[@]}" "$image" python3 packaging/switch/player/generate.py --check
    echo 'Disc executable hashes and archive inventory verified.'
    exit 0
fi
echo "Building Switch $(cat "$tools/player/VERSION") in $work"
docker run "${docker_args[@]}" -v "$nxvk:/nxvk:ro" -v "$out/downloads:/downloads" "$image" \
    bash packaging/switch/player/build.sh 2>&1 | tee "$out/build.log"
# Stage inside the same filesystem and replace the NRO only after validation.
mkdir -p "$out/dist"
for name in symbols.gz linked-inputs.txt native-build.json SHA256SUMS ngb-startup.nro; do
    mv -f "$work/dist/$name" "$out/dist/$name"
done
echo "Verified player: $out/dist/ngb-startup.nro"
