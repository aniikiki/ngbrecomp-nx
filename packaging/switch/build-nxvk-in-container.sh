#!/usr/bin/env bash
set -euo pipefail
cd /work
git config --global --add safe.directory /work
cache_patch=/ngb/packaging/switch/nxvk-cache.patch
if ! git apply --reverse --check "$cache_patch" 2>/dev/null; then
    git apply "$cache_patch"
fi
# Upstream invokes Ninja from several scripts; keep all of them within the
# memory budget of an 8 GiB Docker VM, including its native shader compiler.
cat > /usr/local/bin/ninja <<'WRAPPER'
#!/usr/bin/env bash
exec /usr/bin/ninja -j"${NGB_BUILD_JOBS:-2}" "$@"
WRAPPER
chmod +x /usr/local/bin/ninja
export PATH="/usr/local/bin:/work/switch/build/native-tools/bin:$PATH"
if [[ "${1:-}" == --driver-only ]]; then
    # Horizon folds nvk_instance.c's __DATE__/__TIME__ into the Vulkan cache
    # identity. Match the shipped 1.01 driver only for this exact patched tree.
    git diff --no-ext-diff --no-color --abbrev=7 HEAD -- | cmp - "$cache_patch" || {
        echo "Unexpected NXVK source changes in the player dependency checkout" >&2
        exit 1
    }
    export SOURCE_DATE_EPOCH=1794302987
    stamp=switch/build/ngb-driver-epoch
    if [[ ! -f "$stamp" || $(cat "$stamp") != "$SOURCE_DATE_EPOCH" ]]; then
        touch src/nouveau/vulkan/nvk_instance.c
    fi
fi
make CONTAINER=
if [[ "${1:-}" == --driver-only ]]; then
    echo "$SOURCE_DATE_EPOCH" > "$stamp"
    exit 0
fi
bash switch/smoke/shaders/gen-shaders.sh
python3 /ngb/packaging/switch/prepare-nxvk-probes.py /work
probe_build=/ngb/build/switch-probe/nxvk-sources/build-nro.sh
for app in nvk_smoke nvk_tri nvk_textures nvk_vi_swapchain; do
    VERSION=0.1.1 bash "$probe_build" "$app"
done
TITLE="NGB Vulkan Caps" VERSION=0.1.1 bash "$probe_build" ngb_vk_caps
mkdir -p /ngb/build/switch-probe/nxvk
for app in nvk_smoke nvk_tri nvk_textures nvk_vi_swapchain ngb_vk_caps; do
    cp "/ngb/build/switch-probe/nxvk-sources/out/$app.nro" /ngb/build/switch-probe/nxvk/
done
