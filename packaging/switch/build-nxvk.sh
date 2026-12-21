#!/usr/bin/env bash
# Build the pinned Switch Vulkan driver and a small set of validation programs.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
nxvk=${NXVK_DIR:-$(dirname "$root")/nxvk}
revision=c3abea1efde44027b7e3e20b48eb55beeecd5ab4
image=${SWITCH_IMAGE:-ngb-switch-nxvk:dev}
mode=${1:-}
if [[ -n "$mode" && "$mode" != --driver-only && "$mode" != --prebuilt && "$mode" != --image-only ]]; then
    echo 'Usage: build-nxvk.sh [--driver-only|--prebuilt|--image-only]' >&2
    exit 2
fi
if [[ ! -d "$nxvk" && "$mode" != --prebuilt ]]; then
    git init "$nxvk"
    git -C "$nxvk" remote add origin https://github.com/PalindromicBreadLoaf/nxvk.git
fi
# A failed first fetch can be retried in the same empty repository.
if [[ "$mode" != --prebuilt && -d "$nxvk/.git" ]] &&
    ! git -C "$nxvk" rev-parse --verify HEAD >/dev/null 2>&1 &&
    [[ $(git -C "$nxvk" remote get-url origin) == https://github.com/PalindromicBreadLoaf/nxvk.git ]]; then
    git -C "$nxvk" fetch --depth 1 origin "$revision"
    git -C "$nxvk" checkout --detach FETCH_HEAD
fi
if [[ ! -d "$nxvk/.git" || $(git -C "$nxvk" rev-parse HEAD) != "$revision" ]]; then
    echo "NXVK checkout must be at $revision; existing checkout left untouched." >&2
    exit 1
fi
if [[ -z "$mode" ]] || ! docker image inspect "$image" >/dev/null 2>&1; then
    docker build -t "$image" -f "$root/packaging/switch/Dockerfile.nxvk" "$nxvk/switch/docker"
fi
if [[ "$mode" == --image-only ]]; then exit 0; fi
if [[ "$mode" == --prebuilt ]]; then
    git -C "$nxvk" apply --check --reverse "$root/packaging/switch/nxvk-cache.patch"
    test -s "$nxvk/switch/build/cross/src/nouveau/vulkan/libnvk.a" || {
        echo "NXVK_DIR must contain an already built driver" >&2
        exit 1
    }
    exit 0
fi
mount="$root:/ngb"
if [[ "$mode" == --driver-only ]]; then
    mount="$mount:ro"
fi
docker run --rm --cpus=4 --memory=6g \
    -e NGB_BUILD_JOBS="${NGB_BUILD_JOBS:-2}" -e CARGO_BUILD_JOBS=2 \
    -v "$nxvk:/work" -v "$mount" -w /work "$image" \
    bash /ngb/packaging/switch/build-nxvk-in-container.sh "$mode"
if [[ "$mode" == --driver-only ]]; then exit 0; fi
mkdir -p "$root/build/switch-probe"
git -C "$nxvk" rev-parse HEAD > "$root/build/switch-probe/nxvk-revision.txt"
docker image inspect "$image" --format '{{.Id}}' > "$root/build/switch-probe/nxvk-image.txt"
