#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "gpu/state.h"
#include "gpu/prepared.h"
#include "gpu/equal_bytes.h"
#include "gpu/vertex.h"

namespace gpu {

// D3DCLEAR flags as the XDK defines them
enum : uint32_t {
    kClearTarget = 0xF0,  // ARGB channels
    kClearZ = 0x01,
    kClearStencil = 0x02,
};

// What the renderer takes from the game besides the Direct3D state, as of the call it draws for: a render thread
// draws later, when the game has moved on. Taken on the title's thread (Backend::CapturePeek), handed back before
// the call is drawn (Backend::UsePeek); a backend that draws at once takes it itself.
struct Peek {
    uint32_t draw_node = 0;    // the map piece being drawn (g_draw_node), 0 if none
    int32_t chunk_slot = -1;   // its chunk slot, -1 if none (debugging views)
    uint8_t towers = 0;        // stream 0's vertex buffer in the drawbridge towers' chunk (the section pull)
    uint8_t stretched = 0;     // the game's 2D in its widescreen mode (ngb_2d_stretched)
    uint8_t screen = 0;        // ngb_2d_screen_flags: 1 a menu now, 2 the last frame's menu or a 2D screen
    float hud_shape = 1;       // ngb_hud_shape
};
// The quick menu as the frame is presented (src/quick_ui.c draws it on the CPU)
struct QuickPeek {
    int percent = 0;           // its size, 0 off
    int frozen = 0;            // the game paused behind it: its background effect
    std::vector<uint32_t> layer;   // NGB_QUICK_WIDTH x NGB_QUICK_HEIGHT, empty when it is closed
    bool fps = false;              // the frame counter shown (src/fps_text.c)
    std::vector<uint32_t> fps_px;  // its picture when it changed this frame (kFpsWidth x kFpsHeight), else empty
    bool fps_lettered = false;     // that picture has the text (not yet: the font not loaded)
};

// Shared by the game thread and queued draws. A new version gets a new ID even
// when the allocator recycles the same host address.
struct IndexSnapshot {
    explicit IndexSnapshot(std::vector<uint16_t> values)
        : indices(std::move(values)), bounds(IndexRange(data(), count())), id(next_id.fetch_add(1, std::memory_order_relaxed)) {}
    const uint8_t* data() const { return reinterpret_cast<const uint8_t*>(indices.data()); }
    uint32_t count() const { return uint32_t(indices.size()); }
    const std::vector<uint16_t> indices;
    const IndexBounds bounds;
    const uint64_t id;
private:
    inline static std::atomic<uint64_t> next_id{1};
};

struct BillboardInstance {
    std::array<float, 16> world;
    uint32_t factor;

    void Apply(State& s) const {
        s.transforms[256] = world;
        s.rs[kRsTextureFactor] = factor;
    }
};

struct ParticleQuadRun {
    State::Stream stream;
    uint32_t texture, count, slot;
    std::array<uint16_t, 4> indices;
};

// Inputs that may differ between successive quads of one ordered material.
struct OrderedParticleQuad {
    BillboardInstance instance;
    State::Stream stream;
    uint32_t texture;
    std::array<uint16_t, 4> indices;

    void Apply(State& s) const {
        instance.Apply(s);
        s.streams[0] = stream;
        s.textures[0] = texture;
    }
};

// Fixed-function draws leave the vertex constant bank free. Each instance
// uses four of its float4 registers for clip coordinates and one for colour.
constexpr size_t kBillboardsPerDraw = std::tuple_size_v<decltype(State::vsc)> / 5;

class Backend {
public:
    virtual ~Backend() = default;
    // the game's side of a call (Peek) and of a frame (QuickPeek), on the title's thread; and given back before
    // the call is drawn -- from then on the backend takes nothing itself
    virtual void CapturePeek(const State&, Peek&) {}
    virtual void CaptureQuick(QuickPeek&) {}
    virtual void UsePeek(const Peek&) {}
    virtual void UseQuick(const QuickPeek&) {}
    // the title's back buffer size, the output window may differ
    virtual bool Init(uint32_t width, uint32_t height) = 0;
    // rects: count D3DRECTs (4 x int32), null for the whole viewport
    virtual void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                       uint32_t stencil) = 0;
    // indices: the title's 16 bit indices, null for non indexed draws, then start is the first vertex
    virtual void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                      const IndexBounds* bounds = nullptr, CombatEffect effect = CombatEffect::None) = 0;
    virtual void DrawPrepared(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                              const uint8_t* indices, PreparedState, CombatEffect effect = CombatEffect::None) {
        Draw(s, prim, start, count, indices, nullptr, effect);
    }
    // src_rects: count D3DRECTs, dst_points: count POINTs (2 x int32), either null
    virtual void Copy(const Surface& src, const Surface& dst, uint32_t count, const uint8_t* src_rects,
                      const uint8_t* dst_points) = 0;
    virtual void Present(const Surface& front) = 0;
    // the CPU is about to touch this resource's memory: write GPU results back first
    virtual void Sync(uint32_t data_va, uint32_t size) = 0;
    // a lock that does not wait for the GPU (NOOVERWRITE): a result a frame or two old is what the console gives too
    virtual void SyncLate(uint32_t data_va) = 0;
    // SyncLate in two for the render thread: DeliverLate (any thread) writes the newest finished copy to guest memory,
    // false when there is none recent; RecordLate (in order with the draws) starts a copy for a later lock
    virtual bool DeliverLate(uint32_t) { return false; }
    virtual void RecordLate(uint32_t) {}
    virtual void Flush() = 0;
    virtual void SetGamma(const uint8_t* ramp /*3 x 256*/) = 0;

    // the XDK's fences and busy checks against the render thread; a backend that draws at once is never behind
    virtual uint32_t Fence() { return ++fence_; }
    virtual bool FencePending(uint32_t) { return false; }
    virtual void WaitFence(uint32_t) {}
    virtual bool Busy(uint32_t /*resource*/) { return false; }
    virtual void WaitResource(uint32_t /*resource*/) {}
    // after Present, out of every lock (d3d.c, the Swap hook's host section over): a renderer drawing on a thread of
    // its own waits here for the frame before, giving the virtual CPU to the title's other threads meanwhile
    virtual void FrameWait() {}
    // the title's visibility tests: the draws between counted, the count written to the report slot
    // (guest address) once known, as the GPU would
    virtual void VisibilityBegin() {}
    virtual void VisibilityEnd(uint32_t /*report_va*/) {}

    // Called synchronously once this frame no longer reads guest input. A
    // backend may still be waiting to reuse GPU resources or publish its image.
    // This is only frame pacing progress, never a resource fence or a readback.
    virtual void Present(const Surface& front, void (*consumed)(void*), void* context) {
        Present(front);
        if (consumed) consumed(context);
    }

    // Replay the same ordered triangle strip for each instance. The
    // recorder's next state delta is relative to the last instance.
    virtual void DrawBillboards(State& s, std::span<const uint8_t> indices, const IndexBounds& bounds,
                                std::span<const BillboardInstance> instances) {
        for (const auto& instance : instances) {
            instance.Apply(s);
            Draw(s, 6, 0, uint32_t(indices.size() / sizeof(uint16_t)), indices.data(), &bounds);
        }
    }

#ifdef NGB_DIRECT3D
    virtual void DrawSnapshot(const State& s, uint32_t prim, uint32_t start,
                              const std::shared_ptr<const IndexSnapshot>& indices, PreparedState, CombatEffect effect) {
        Draw(s, prim, start, indices->count(), indices->data(), &indices->bounds, effect);
    }
    // Runs share drawing state and retain their original transparency order.
    // Returning false leaves the state and the entire range available for ordinary draws.
    virtual bool DrawParticleQuads(State&, std::span<const ParticleQuadRun>,
                                   std::span<const BillboardInstance>) { return false; }
    // The producer owns the common state throughout this call. The change mask
    // covers the whole span, and the last quad leaves its inputs in s.
    virtual void RecordOrderedQuads(State& s, std::span<const OrderedParticleQuad> quads, PreparedState changes) {
        for (const auto& q : quads) {
            q.Apply(s);
            DrawPrepared(s, 6, 0, 4, reinterpret_cast<const uint8_t*>(q.indices.data()), changes, CombatEffect::None);
            if (changes.revision) ++changes.revision;
        }
    }
#endif
private:
    uint32_t fence_ = 0;
};

std::unique_ptr<Backend> CreateBackend();
// Init failed only because the device it shares is not up yet: call again later
inline bool g_init_retry = false;
// the same backend driven from a thread of its own: calls return once recorded
std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner);

// perf diagnostic: the title's thread recording for the render thread, and waiting on it
inline std::atomic<uint64_t> g_perf_capture_ns{0}, g_perf_wait_ns{0}, g_perf_waits{0};
inline std::atomic<uint64_t> g_perf_wait_kind_ns[6];  // read-back, resource, fence, flush, copy, next frame
inline std::atomic<uint64_t> g_perf_sync_late{0}, g_perf_sync_block{0};  // read-backs the title waited for, by cause

// F3: save the next frame, every draw and target, under diag::CaptureDir
inline std::atomic<bool> g_capture{false};

}  // namespace gpu
