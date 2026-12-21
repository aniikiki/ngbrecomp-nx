#!/usr/bin/env bash
# Inside the pinned devkitA64 image. /work and /work/game_files are read-only.
set -euo pipefail
cd /work
export PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=/work/build/python PYTHONUNBUFFERED=1
unset PYTHONOPTIMIZE
player=packaging/switch/player
runtime=build/switch-runtime
jobs=${NGB_BUILD_JOBS:-3}
python3 "$player/generate.py" --check
test "$(/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc -dumpfullversion)" = 15.2.0 || {
    echo "The register ABI requires devkitA64 GCC 15.2.0" >&2
    exit 1
}
echo '[1/6] Fetching pinned dependencies'
python3 -m pip install --retries 5 --timeout 45 --cache-dir=/downloads/pip --disable-pip-version-check --only-binary=:all: \
    -t build/python capstone==5.0.7 Pillow==11.3.0
while read -r digest name url; do
    archive="/downloads/$digest.tar.gz"
    if [[ ! -s "$archive" ]] || ! echo "$digest  $archive" | sha256sum --check --status; then
        echo "Downloading $name"
        curl --retry 5 --retry-all-errors --connect-timeout 20 --max-time 180 -fsSL "$url" -o "$archive.part"
        echo "$digest  $archive.part" | sha256sum --check
        mv -f "$archive.part" "$archive"
    fi
    mkdir "build/vendor/$name"
    tar -xzf "$archive" --strip-components=1 -C "build/vendor/$name"
done < "$player/sources.lock"
python3 packaging/switch/branding/prepare.py
echo "d91f75e9625fd363c7237023016ed536c030b3bba5a6682c1becd97779b4f698  build/switch-runtime/branding/loading.rgba" | sha256sum --check
echo '[2/6] Lifting the main and arcade executables'
python3 "$player/generate.py"
echo '[3/6] Building the runtime, driver, renderer and dispatch tables'
cmake -S packaging/switch/runtime -B "$runtime/switch" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DNGB_DIRECT3D=ON -DNGB_NXVK_ROOT=/nxvk \
    -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake \
    -DFETCHCONTENT_SOURCE_DIR_GLSLANG=/work/build/vendor/glslang
# The numbered guest objects in the boot-only target would all be replaced
# by the register ABI. Only build the tables and libraries used by the player.
cmake --build "$runtime/switch" -j "$jobs" --target ngb_scene ngb_direct ngb_identity \
    CMakeFiles/ngb_boot_code.dir/work/build/switch-runtime/gen/recomp_{dispatch,stubs_unresolved}.o \
    CMakeFiles/ngb-startup.dir/work/xboxrecomp/src/usb/usb_gamepad.o
echo '[4/6] Compiling register guest and profile-guided code'
python3 "$player/native/base.py"
echo '[5/6] Compiling native bridges and checked register groups'
python3 "$player/native/guest.py"
echo '[6/6] Linking and verifying the player and RomFS'
python3 "$player/native/package.py"
(cd build/dist && sha256sum -c SHA256SUMS)
