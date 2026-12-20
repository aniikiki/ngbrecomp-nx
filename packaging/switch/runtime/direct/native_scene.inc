/* The game owns the 35 roots because some effects inspect or relink an item.
 * Publish native instances there in one operation, retaining the five-word
 * interop record only once per ordered pass. No guest sorting calls or stack
 * frames are needed for this producer. */
#include "../../../../src/d3d/scene_recipe.h"

enum { scene_pool = 0x950a78, scene_capacity = 768, scene_stride = 20 };
typedef struct { uint32_t mode, callback, key; } ScenePass;
typedef struct { uint32_t address, words[5]; } SceneLink;

static uint32_t scene_bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return bits;
}

static int scene_before(uint32_t order, uint32_t key, uint32_t parent) {
    if (order == 0x308c8e) return (int32_t)key < (int32_t)parent;
    float value, compare;
    memcpy(&value, &key, 4);
    memcpy(&compare, &parent, 4);
    return order == 0x308c6d ? value < compare : value > compare;
}

static int scene_publish(unsigned layer, uint32_t payload, const ScenePass *passes,
                         unsigned count, uint32_t result[3]) {
    if (!ngb_fast_ram || layer >= 7 || !count || count > 6) return 0;
    uint32_t first = MEM32(0x954724), offset = first - scene_pool;
    if (offset > (scene_capacity - count) * scene_stride || offset % scene_stride) return 0;
    SceneLink links[6];
    unsigned i = 0;
    for (; i < count; ++i) {
        ScenePass p = passes[i];
        uint32_t order = MEM32(0x308cc4 + 4 * p.mode);
        if (order != 0x308c6d && order != 0x308cb9 && order != 0x308c8e) break;
        uint32_t root = 0x954698 + (layer * 5 + p.mode) * 4;
        uint32_t link = root, slot = first + scene_stride * i;
        unsigned visited = 0;
        uint32_t *ram = (uint32_t *)ngb_fast_ram;
        uint32_t parent = ram[link / 4];
        while (parent) {
            uint32_t distance = parent - scene_pool;
            if (distance >= slot - scene_pool || distance % scene_stride || ++visited > scene_capacity)
                goto rollback;
            // Load both child links alongside the key. The next node no
            // longer needs a second dependent RAM access after comparing.
            const uint32_t *node = ram + parent / 4;
            uint32_t left = node[3], right = node[4];
            int before = scene_before(order, p.key, node[2]);
            link = parent + (before ? 12 : 16);
            parent = before ? left : right;
        }
        links[i].address = link;
        if (i + 1 < count) memcpy(links[i].words, ngb_fast_ram + slot, scene_stride);
        uint32_t words[] = {payload, p.callback, p.key, 0, 0};
        memcpy(ngb_fast_ram + slot, words, sizeof words);
        ram[link / 4] = slot;
        result[0] = ram[root / 4]; result[1] = p.key; result[2] = slot;
    }
    if (i == count) {
        MEM32(0x954724) = first + count * scene_stride;
        return 1;
    }
rollback:
    while (i) {
        --i;
        MEM32(links[i].address) = 0;
        memcpy(ngb_fast_ram + first + i * scene_stride, links[i].words, scene_stride);
    }
    return 0;
}

// Unconditionally visible fading models already have a saved pose and a
// depth key from the existing native visibility shortcut.
int ngb_scene_fading_item(unsigned layer, uint32_t item, uint32_t depth, uint32_t result[3]) {
    if (!ngb_scene_enabled || !ngb_native_mesh_enabled || ngb_pending_dpcs) return 0;
    ScenePass pass = {3, 0x1cb260, depth};
    return scene_publish(layer, item, &pass, 1, result);
}

/* The culling call is shared with the original producer. Its result and depth
 * are final here. Mixed mesh-local bounds still go through that producer. */
int ngb_scene_instance(uint32_t stack, uint32_t model, uint32_t instance, uint32_t index,
                       uint32_t bp, int lit, uint32_t result[3]) {
    if (!ngb_scene_enabled || !ngb_native_mesh_enabled || g_df || ngb_pending_dpcs) return 0;
    const NgbSceneRecipe *recipe = ngb_scene_recipe(model);
    if (!recipe || recipe->header != MEM32(model + 16) || recipe->count != MEM32(model + 8)) return 0;
    uint32_t layer = lit ? MEM32(bp + 8) : MEM32(stack + 52);
    uint32_t opacity = lit ? MEM32(instance + 36) : MEM32(stack + 48);
    uint32_t depth = MEM32(stack + (lit ? 12 : 16));
    float alpha, z;
    memcpy(&alpha, &opacity, 4); memcpy(&z, &depth, 4);
    if (!__builtin_isfinite(alpha) || !__builtin_isfinite(z)) return 0;
    uint8_t mask = recipe->header >> 8;
    int fading = alpha < MEMF(0x4148c8);
    ScenePass passes[6];
    unsigned count = 0;
    if ((mask == 2 && !fading) || (!(recipe->header & 0xff0000) && fading)) {
        passes[count++] = (ScenePass){fading ? 3u : 1u, lit ? 0x1cb510u : 0x1cb260u, depth};
    } else {
        if (recipe->header & 0xff0000) return 0;
        if (mask & 2) passes[count++] = (ScenePass){1, lit ? 0x1cb550u : 0x1cb280u, depth};
        if (mask & 8) {
            if (recipe->header >> 24) {
                passes[count++] = (ScenePass){3, lit ? 0x1cb5d0u : 0x1cb2c0u, depth};
                depth = scene_bits((MEMF(0x977e38) + z) * MEMF(0x4148c0));
            }
            passes[count++] = (ScenePass){3, lit ? 0x1cb590u : 0x1cb2a0u, depth};
        }
        const unsigned flags[] = {1, 4, 16}, modes[] = {0, 2, 4};
        const uint32_t unlit_cb[] = {0x1cb350, 0x1cb370, 0x1cb390};
        const uint32_t lit_cb[] = {0x1cb670, 0x1cb6b0, 0x1cb6f0};
        for (unsigned i = 0; i < 3; ++i) {
            if (!(mask & flags[i])) continue;
            unsigned j = 0;
            while (j < recipe->count && MEM8(model + 0x91 + 32 * j) != flags[i]) ++j;
            if (j == recipe->count || recipe->parts[j].pass != flags[i] ||
                MEM8(model + 0x92 + 32 * j) != recipe->priority[i * 2]) return 0;
            passes[count++] = (ScenePass){modes[i], lit ? lit_cb[i] : unlit_cb[i], recipe->priority[i * 2]};
        }
    }
    if (lit) {
        if (!scene_publish(layer, instance, passes, count, result)) return 0;
        g_ebp = g_seh_ebp = bp;
        return 1;
    }
    uint32_t used = MEM32(0xbcd2f0), pose = MEM32(0x977108);
    if (used >= 383 || pose >= 2048 || instance != 0x8c2558 + 24 * used) return 0;
    uint32_t source = MEM32(stack + 44);
    uint32_t world = 0x957100 + 64 * pose, copy[16];
    if (!source || (world > source && world - source < 64)) return 0;
    const void *matrix = ngb_ram_span(source, 64);
    if (!matrix) return 0;
    memcpy(copy, matrix, sizeof copy);
    uint32_t packet[] = {world, MEM32(stack + 36), model, index, opacity, MEM32(stack + 40)};
    if (!scene_publish(layer, instance, passes, count, result)) return 0;
    memcpy(ngb_fast_ram + world, copy, sizeof copy);
    memcpy(ngb_fast_ram + instance, packet, sizeof packet);
    MEM32(0x977108) = pose + 1;
    MEM32(0xbcd2f0) = used + 1;
    return 1;
}

#include "native_scene_lines.inc"
