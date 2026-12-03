// Called on the guest/render producer thread after every mesh in a model has
// been relocated. The model and its material references share the XPR lifetime.
struct SceneAsset {
    uint32_t archive;
    std::vector<NgbScenePart> parts;
    NgbSceneRecipe recipe{};
};
static std::unordered_map<uint32_t, SceneAsset> scene_assets;

extern "C" { unsigned ngb_scene_enabled = [] {
    const char* value = std::getenv("NGB_NATIVE_SCENE");
    return !value || std::strcmp(value, "0") != 0 ? 1u : 0u;
}(); }
extern "C" const NgbSceneRecipe* ngb_scene_recipe(uint32_t model) {
    auto it = scene_assets.find(model);
    return it == scene_assets.end() ? nullptr : &it->second.recipe;
}

extern "C" void ngb_d3d_model_loaded(uint32_t stack, uint32_t iterator) {
    if (!ngb_scene_enabled) return;
    const auto* owner = MeshLoadSpan(iterator + 4, 4);
    const auto* entry = MeshLoadSpan(stack + 24, 4);
    if (!owner || !entry) return;
    uint32_t model, archive;
    std::memcpy(&model, entry, 4);
    std::memcpy(&archive, owner, 4);
    // A loader may replace the contents at the same address.
    scene_assets.erase(model);
    const auto* header = MeshLoadSpan(model, 0x90);
    if (!header || !archive) return;
    uint32_t count, flags;
    std::memcpy(&count, header + 8, 4);
    std::memcpy(&flags, header + 16, 4);
    if (!count || count > 4096 || uint64_t(model) + 0x90 + count * 32 > UINT32_MAX) return;
    const auto* table = MeshLoadSpan(model + 0x90, count * 32);
    if (!table) return;
    auto& asset = scene_assets[model];
    asset.archive = archive;
    asset.parts.resize(count);
    unsigned found = 0;
    for (unsigned i = 0; i < count; ++i, table += 32) {
        auto& part = asset.parts[i];
        std::memcpy(&part.material, table + 4, 4);
        part.pass = table[1]; part.priority = table[2];
        if (part.pass && part.pass <= 16 && !(part.pass & (part.pass - 1)) && !(found & part.pass)) {
            asset.recipe.priority[__builtin_ctz(part.pass)] = part.priority;
            found |= part.pass;
        }
    }
    asset.recipe.parts = asset.parts.data();
    asset.recipe.count = count;
    asset.recipe.header = flags;
}

static void ReleaseSceneArchive(uint32_t archive) {
    for (auto it = scene_assets.begin(); it != scene_assets.end(); ) {
        if (it->second.archive == archive) it = scene_assets.erase(it);
        else ++it;
    }
}
