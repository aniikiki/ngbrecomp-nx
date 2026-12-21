#!/bin/sh
# Pass --all for the full disc. The default covers Hydracubus and post-Alma.
set -eu
cd "$(dirname "$0")/../../.."
if [ ! -f game_files/movie/pre_movie5.sfd ]; then
    echo "Extract your disc to game_files/ before running the movie checks." >&2
    exit 1
fi
if ! docker image inspect ngb-switch-host:ffmpeg >/dev/null 2>&1; then
    docker build -t ngb-switch-host:ffmpeg - < packaging/switch/Dockerfile.host
fi
docker run --rm --network none --cpus=2 --memory=1g --user "$(id -u):$(id -g)" \
    -e HOME=/tmp -e SDL_AUDIODRIVER=dummy -e NGB_AUDIO=0 -e NGB_NO_SETTINGS=1 \
    -v "$PWD:/work:ro" -w /work ngb-switch-host:ffmpeg sh -ec '
    cc -std=gnu11 -O2 -ffunction-sections -fdata-sections -DNGB_DIAG=0 -DNGB_FAULT_ONLY \
        -DNGB_PLAYER_BUILD -DNGB_DIRECT3D -Ipackaging/switch/runtime -Ixboxrecomp/src \
        packaging/switch/movies/check.c packaging/switch/runtime/ohci_boot.c \
        -Wl,--gc-sections,--wrap=nanosleep -lavcodec -lswscale -lavutil -lm -o /tmp/check
    /tmp/check "$@"' sh "$@"
