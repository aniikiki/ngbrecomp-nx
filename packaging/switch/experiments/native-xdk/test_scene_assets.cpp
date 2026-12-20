#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "../../../../src/d3d/scene_recipe.h"

static std::array<uint8_t, 4096> ram;
static const uint8_t* MeshLoadSpan(uint32_t address, unsigned bytes) {
    if (!address || uint64_t(address) + bytes > ram.size()) return nullptr;
    return ram.data() + address;
}
#include "../../../../src/d3d/native_scene_assets.inc"

static void word(uint32_t at, uint32_t n) { std::memcpy(ram.data() + at, &n, 4); }

int main() {
    constexpr uint32_t model = 256, it = 64, stack = 120;
    assert(!ngb_scene_recipe(model));
    word(it+4, 15); word(stack+24, model); word(model+8, 3);
    word(model+16, 0x0500);
    for (unsigned i = 0; i < 3; ++i) {
        auto p = model + 0x90 + 32*i;
        ram[p+1] = i == 1 ? 4 : 1;
        ram[p+2] = 4+i; word(p+4, 128+i*32);
    }
    ngb_d3d_model_loaded(stack, it);
    auto* recipe = ngb_scene_recipe(model);
    assert(recipe && recipe->count == 3 && recipe->header == 0x0500);
    uint32_t collision = model + 1;
    while (&SceneSlot(collision) != &SceneSlot(model)) ++collision;
    assert(!ngb_scene_recipe(collision));
    assert(ngb_scene_recipe(model) == recipe);
    assert(recipe->parts[1].material == 160 && recipe->priority[0] == 4 && recipe->priority[2] == 5);
    ReleaseSceneArchive(70);
    assert(ngb_scene_recipe(model) == recipe);
    word(it+4, 16); word(model+0x94, 900);
    ngb_d3d_model_loaded(stack, it);
    ReleaseSceneArchive(15);
    assert(ngb_scene_recipe(model)->parts[0].material == 900);
    ReleaseSceneArchive(16);
    assert(!ngb_scene_recipe(model));
    // A truncated replacement must retire the old address as well.
    ngb_d3d_model_loaded(stack, it);
    word(model+8, 60000);
    ngb_d3d_model_loaded(stack, it);
    assert(!ngb_scene_recipe(model));
    word(model+8, 1); word(model+0x94, 1024);
    word(1024+8, 1); word(1024+16, 2); word(1024+24, 8);
    ngb_d3d_model_loaded(stack, it);
    assert(ngb_scene_recipe(model)->particle_quad);
    word(1024+24, 10);
    ngb_d3d_model_loaded(stack, it);
    assert(!ngb_scene_recipe(model)->particle_quad);
}
