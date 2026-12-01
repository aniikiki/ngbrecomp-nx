// Owned by the title thread. Only immutable index snapshots are shared with
// the submission thread. Entries contain no borrowed pointers into guest RAM.
namespace mesh_assets {
struct FixedState {
    uint32_t source[10]{}, blend[4]{}, stencil[2]{};

    void Decode(const uint32_t* words) {
        std::memcpy(source, words, sizeof source);
        blend[0] = 0; blend[1] = words[6]; blend[2] = words[7]; blend[3] = words[3];
        stencil[0] = 1; stencil[1] = words[8];
    }
};

struct Mesh {
    uint32_t address{}, archive{};
    FixedState fixed;
    std::shared_ptr<const gpu::IndexSnapshot> indices;

    const std::shared_ptr<const gpu::IndexSnapshot>& ResolveIndices(const uint8_t* live, uint32_t count) {
        // Guest writes can bypass the XDK Lock API. A pending draw keeps its
        // immutable version even when the title recycles the very same bytes.
        const size_t bytes = size_t(count) * 2;
        if (!indices || indices->count() != count || std::memcmp(indices->data(), live, bytes)) {
            std::vector<uint16_t> copy(count);
            std::memcpy(copy.data(), live, bytes);
            indices = std::make_shared<gpu::IndexSnapshot>(std::move(copy));
        }
        return indices;
    }
};

struct Bucket { Mesh ways[2]; unsigned next{}; };
static Bucket buckets[1024];

static Bucket& BucketFor(uint32_t address) {
    return buckets[(address * 0x9e3779b1u) >> 22];
}

static Mesh* Find(uint32_t address) {
    if (!address) return nullptr;
    for (auto& mesh : BucketFor(address).ways)
        if (mesh.address == address) return &mesh;
    return nullptr;
}

static Mesh& Register(uint32_t address, uint32_t archive, const uint32_t* fixed) {
    auto& bucket = BucketFor(address);
    auto* mesh = Find(address);
    if (!mesh) {
        unsigned way = !bucket.ways[0].address ? 0 : !bucket.ways[1].address ? 1 : bucket.next;
        mesh = &bucket.ways[way];
        bucket.next = way ^ 1;
    }
    mesh->address = address;
    mesh->archive = archive;
    mesh->indices.reset();
    mesh->fixed.Decode(fixed);
    return *mesh;
}

static void ReleaseArchive(uint32_t archive) {
    if (!archive) return;
    for (auto& bucket : buckets)
        for (auto& mesh : bucket.ways)
            if (mesh.archive == archive) mesh = {};
}
} // namespace mesh_assets
