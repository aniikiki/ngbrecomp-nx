// The renderer behind a recording of the title's calls (docs/renderer.md). The title's thread records each call with
// what the console takes at call time -- the state that changed, the resource headers it names, its indices and
// rects, the game's side of it (gpu::Peek) -- and the recording is drawn from: vertex, texture and surface memory are
// read when the draw runs, as the console's GPU reads them after the call returns. Adapted from TGP482's Xbox XBE
// Recomp SDK (runtime/gpu/render_thread.cpp; see NOTICE): the resource headers are kept as copies the renderer reads
// through (gpu/headers.h) instead of copies at other addresses, the game's side and the quick menu travel with the
// calls, and the GPU emulation is what the title waits on: its push buffer is read only as far as the recording has
// been drawn (nv2a_pfifo_gate), so every reference, fence and semaphore the title waits on follows the drawing.
//
// NGB_D3D_THREAD=1: drawn on a thread of its own, the title recording one frame while the one before it draws.
// NGB_D3D_THREAD=capture: each call drawn from its recording at once, on the title's thread (a test of the recording).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <type_traits>
#include <utility>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#ifdef NGB_DIRECT3D
#include "output.h"
#ifdef __SWITCH__
#include <pthread.h>
#endif
#else
#include "platform/vcpu.h"   // the title's wait for a frame gives the virtual CPU away meanwhile
#endif
#include <unordered_map>
#include <vector>

#include "diagnostic_env.h"
#include "gpu/backend.h"
#include "native_diag.h"
#include "gpu/headers.h"
#ifdef NGB_DIRECT3D
#include "gpu/shaders.h"
#include "scene_recipe.h"
#include "gpu/texture.h"
#endif
#include "gpu/vertex.h"
#include "kernel/kernel.h"

extern "C" {
void nv2a_pfifo_gate(int on, uint32_t put);   // xboxrecomp xemu/pfifo.c
uint32_t nv2a_pfifo_put(void);
extern void (*nv2a_user_read_hook)(void);     // xboxrecomp xemu/user.c
}

// NGB_D3D_GATE=0 (a test): the GPU emulation not held back
static void Gate(int on, uint32_t put) {
#ifdef NGB_DIRECT3D
    if (ngb_d3d_native_enabled()) return;
#endif
    static const bool off = std::getenv("NGB_D3D_GATE") && *std::getenv("NGB_D3D_GATE") == '0';
    nv2a_pfifo_gate(off ? 0 : on, put);
}

namespace gpu {
#ifdef NGB_TEXTURE_PRELOAD
extern "C" void ngb_texture_load_idle(Backend*);
#endif

namespace {

// commands handed over at once, so the render thread keeps close behind
constexpr uint32_t kBatchCommands = 64;
constexpr size_t kFreeBatches = 64;   // spare batches kept for reuse
// the render thread, waiting with nothing queued, takes what the title has recorded so far after this long: the
// title may be waiting on memory the GPU emulation writes (a semaphore) behind calls it has not handed over
constexpr auto kIdleTake = std::chrono::microseconds(1500);

// NV2A_PACE_LOG (testing): the hand-overs, every 2 s
struct PaceCounts {
    std::atomic<uint32_t> hook{0}, hook_busy{0}, hook_submit{0}, hook_gate{0}, idle{0}, idle_busy{0}, idle_submit{0},
        batches{0};
    std::atomic<uint64_t> lat_us{0}, lat_max{0}, exec_us{0};
};
static PaceCounts g_pace;
#ifdef NGB_FAULT_ONLY
static constexpr bool PaceOn() { return false; }
#else
static bool PaceOn() {   // (read late: on Android env.txt is applied after the library is loaded)
    static const bool on = std::getenv("NV2A_PACE_LOG") != nullptr;
    return on;
}
#endif
static bool OverlapPresent() {
#ifdef NGB_DIRECT3D
    static const bool enabled = [] {
        const char* e = std::getenv("NGB_D3D_PRESENT_OVERLAP");
        return !e || std::strcmp(e, "0") != 0;
    }();
    return enabled && ngb_d3d_native_enabled();
#else
    return false;
#endif
}
#define g_pace_on PaceOn()
static uint64_t PaceNowUs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

enum class Op : uint8_t { State, Peek, Draw, Clear, Copy, Present, Flush, Gamma, VisBegin, VisEnd, Sync, Billboards, Lines };

// A draw keeps its position in the command stream. Its state is relative to
// the last draw of the same kind, even when a different material drew between.
enum class DrawState : uint8_t {
    Scene,
#ifdef NGB_DIRECT3D
    Lines, Particles,
#endif
    Count
};
constexpr size_t kDrawStates = size_t(DrawState::Count);

struct Cmd {
    Op op;
    CombatEffect effect = CombatEffect::None;
    DrawState state = DrawState::Scene;
    uint8_t bindings = 0;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    union { float f = 0; uint32_t stride; };
#ifdef NGB_DIRECT3D
    // State commands reserve a and b for the two shader indices. Keep
    // individual slot-zero changes in the other three payload words.
    static constexpr uint8_t Texture0 = 1, Stream0 = 2;
    void CaptureBindings(State& sent, const State& now, uint32_t changed) {
        if ((changed & (PreparedState::PrimaryTexture | PreparedState::TexturesAndPalettes)) ==
            PreparedState::PrimaryTexture && sent.textures[0] != now.textures[0]) {
            bindings |= Texture0;
            c = sent.textures[0] = now.textures[0];
        }
        if ((changed & (PreparedState::PrimaryStream | PreparedState::Streams)) ==
            PreparedState::PrimaryStream && (sent.streams[0].vb != now.streams[0].vb ||
                                              sent.streams[0].stride != now.streams[0].stride)) {
            bindings |= Stream0;
            sent.streams[0] = now.streams[0];
            d = now.streams[0].vb;
            stride = now.streams[0].stride;
        }
    }
    void ApplyBindings(State& target) const {
        if (bindings & Texture0) target.textures[0] = c;
        if (bindings & Stream0) target.streams[0] = {d, stride};
    }
#endif
    uint32_t data = 0, size = 0;   // bytes in Batch::bytes
    int32_t vs = -1, ps = -1;      // index in Batch::vs / ps: the shader changed
    int32_t quick = -1;            // index in Batch::quick: the frame's quick menu
    Surface s1, s2;
};

// a header copy as sent: data, when the call's own (a DrawVerticesUP's vertices: the title may reuse its memory once
// the call returns), at that offset in the batch's bytes
struct HeaderSend {
    uint32_t addr;
    uint32_t w[5];
    int32_t data = -1;
};

#ifdef NGB_DIRECT3D
// Per-run resources can change between particles without changing the common
// render state. Indices and instances are owned by the batch until replay.
struct ParticleIndices {
    uint32_t offset = 0, count = 0;
    IndexBounds bounds{};
    uint16_t quad = 0; // one-based topology for indices drawn from four local vertices
    uint32_t retained = 0; // one-based immutable geometry slot in this batch
    bool Same(const ParticleIndices& other) const {
        return quad == other.quad && count == other.count && offset == other.offset && retained == other.retained;
    }
};
// Four local vertices have only 256 possible ordered strips, including
// degenerates. Keep their exact winding and fetch bounds across batches.
struct QuadTopology {
    std::array<uint16_t, 4> indices{};
    IndexBounds bounds{};
};
static constexpr auto quad_topologies = [] {
    std::array<QuadTopology, 256> table{};
    for (unsigned key = 0; key < table.size(); ++key) {
        auto& mesh = table[key];
        for (unsigned i = 0; i < 4; ++i) mesh.indices[i] = (key >> (2 * i)) & 3;
        auto [low, high] = std::minmax_element(mesh.indices.begin(), mesh.indices.end());
        mesh.bounds = {*low, *high};
    }
    return table;
}();

struct ParticleStrip {
    State::Stream stream;
    uint32_t texture, first, count;
    ParticleIndices indices;
};

struct IndexSlot {
    const uint8_t* source = nullptr;
    unsigned count = 0;
    std::shared_ptr<const IndexSnapshot> snapshot;
};
#endif

struct Batch {
#ifdef NGB_DIRECT3D
    std::vector<std::shared_ptr<const IndexSnapshot>> index_snapshots;
    std::vector<BillboardInstance> billboards;
    std::vector<ParticleStrip> strips;
    std::array<ParticleIndices, 8> particle_indices{};
#endif
    uint64_t id = 0;
    uint64_t handed_us = 0;   // (NV2A_PACE_LOG)
    uint32_t put = 0;   // the title's DMA_PUT as it was handed over: the push buffer may be read this far once drawn
    struct HeaderGroup {
        uint32_t before_command, header_end;
    };
    std::vector<HeaderSend> headers;
    std::vector<HeaderGroup> header_groups;
    std::vector<Cmd> cmds;

    // Apply new descriptors before the next command. Such a draw cannot join
    // the preceding one, even if their scalar render state is identical.
    bool HasHeaderBoundary() const {
        return !header_groups.empty() && header_groups.back().before_command == cmds.size();
    }
    // Header updates count towards the same handoff limit as draw commands.
    size_t CommandCount() const { return cmds.size() + header_groups.size(); }
    bool Empty() const { return cmds.empty() && header_groups.empty(); }

    std::vector<uint8_t> bytes;
    std::vector<std::shared_ptr<VertexShader>> vs;
    std::vector<std::shared_ptr<PixelShader>> ps;
    std::vector<QuickPeek> quick;
};

// The plain data in State around its shader pointers, sent as it changes in 64 byte pieces. Of the simple render
// states only those the renderer reads (gpu/state.h's kM...: the pixel shader's combiners, alpha test to depth offset,
// the combiner constants, depth clip control), of the transforms only those drawn with: view and projection (2, 3),
// the textures' (16-19) and the world matrices (256-259).
struct Range {
    size_t off, len;
};
size_t At(const State& s, const void* p) {
    return size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(&s));
}
constexpr auto StateRanges() {
    static_assert(std::is_standard_layout_v<State>);
    auto simple = [](uint32_t first, uint32_t last) {   // methods first to last
        return Range{offsetof(State, simple) + first, size_t(last - first) + 4};
    };
#ifdef NGB_DIRECT3D
    auto texture_stage = [](size_t stage) {
        return Range{offsetof(State, tss) + stage * sizeof(State::tss[0]), sizeof(State::tss[0])};
    };
#endif
    return std::array{
        simple(kMPsAlphaInputs, kMPsFinalEfgh),
        simple(kMAlphaTestEnable, kMDepthOffset),
        simple(kMPsConstant0, kMPsRgbInputs + 0x1C),
        simple(kMPsCompareMode, kMPsCompareMode),
        simple(kMDepthClipControl, kMDepthClipControl),
        simple(kMPsFinalConstant0, kMPsInputTexture),
#ifdef NGB_DIRECT3D
        // SyncDeferred translates the lower indices into simple methods.
        // Only the deferred and complex banks live in rs.
        Range{offsetof(State, rs) + kRsDeferredFirst * sizeof(uint32_t),
              sizeof(State::rs) - kRsDeferredFirst * sizeof(uint32_t)},
#else
        Range{offsetof(State, rs), offsetof(State, index_buffer) - offsetof(State, rs)},          // render states, textures, the streams
#endif
        Range{offsetof(State, index_buffer), offsetof(State, vs) - offsetof(State, index_buffer)},
#ifdef NGB_DIRECT3D
        Range{offsetof(State, psc), offsetof(State, transforms) - offsetof(State, psc)},
#else
        Range{offsetof(State, vsc), offsetof(State, transforms) - offsetof(State, vsc)},
#endif            // constants, viewport, surfaces, scissors
        Range{offsetof(State, transforms) + 2 * sizeof(State::transforms[0]), 2 * sizeof(State::transforms[0])},
        Range{offsetof(State, transforms) + 16 * sizeof(State::transforms[0]), 4 * sizeof(State::transforms[0])},
        Range{offsetof(State, transforms) + 256 * sizeof(State::transforms[0]), 4 * sizeof(State::transforms[0])},
#ifdef NGB_DIRECT3D
        Range{offsetof(State, material), sizeof(State::material)},
        Range{offsetof(State, light_enable), offsetof(State, changed_constant_blocks) - offsetof(State, light_enable)},
        Range{offsetof(State, zscale), sizeof(State::zscale)},
        texture_stage(0), texture_stage(1), texture_stage(2), texture_stage(3),
        Range{offsetof(State, textures), offsetof(State, streams) - offsetof(State, textures)},
        Range{offsetof(State, streams), sizeof(State::streams)},
#else
        Range{offsetof(State, material), sizeof(State) - offsetof(State, material)},
#endif
    };
}

constexpr auto kStateRanges = StateRanges();
#ifdef NGB_DIRECT3D
constexpr Range kInstanceFactor{offsetof(State, rs) + kRsTextureFactor * sizeof(uint32_t), sizeof(uint32_t)};
constexpr Range kInstanceWorld{offsetof(State, transforms) + 256 * sizeof(State::transforms[0]), sizeof(State::transforms[0])};
static_assert(kInstanceFactor.off >= kStateRanges[6].off &&
              kInstanceFactor.off + kInstanceFactor.len <= kStateRanges[6].off + kStateRanges[6].len);
static_assert(kInstanceWorld.off == kStateRanges[11].off && kInstanceWorld.len <= kStateRanges[11].len);
static_assert(kStateRanges.size() == 21 &&
              kStateRanges[6].off == offsetof(State, rs) + kRsDeferredFirst * sizeof(uint32_t) &&
              kStateRanges[6].off + kStateRanges[6].len == kStateRanges[15].off &&
              kStateRanges[18].off + kStateRanges[18].len == kStateRanges[19].off &&
              kStateRanges[19].off + kStateRanges[19].len == kStateRanges[20].off &&
              kStateRanges[20].off + kStateRanges[20].len == kStateRanges[7].off &&
              kStateRanges[7].off == offsetof(State, index_buffer) &&
              kStateRanges[8].off == offsetof(State, psc) &&
              kStateRanges[13].off == offsetof(State, light_enable) &&
              kStateRanges[14].off == offsetof(State, zscale) &&
              kStateRanges[9].off == offsetof(State, transforms) + 2 * 64 &&
              kStateRanges[10].off == offsetof(State, transforms) + 16 * 64 &&
              kStateRanges[11].off == offsetof(State, transforms) + 256 * 64 &&
              kStateRanges[12].off == offsetof(State, material));
#endif

constexpr size_t kPiece = 64;

class Recorded;
std::atomic<Recorded*> g_recorded{nullptr};   // for the title's progress reads (nv2a_user_read_hook)
std::atomic<int> g_hook_busy{0};              // guest threads inside the hook, which the destructor lets out first
#if XBOX_HAS_VCPU
extern "C" void compat_host_enter(void);   // a host section: not parked while holding cap_ (xboxrecomp win32_compat.h)
extern "C" void compat_host_leave(void);
#else
static inline void compat_host_enter(void) {}
static inline void compat_host_leave(void) {}
#endif
// A long wait is logged, never ended: the F1 menu holds the render thread on purpose (present_sdl.c overlay_run),
// and a minimized window or a first shader build can hold it a while too
constexpr int kStallLogSeconds = 10;

class Recorded final : public Backend {
public:
    Recorded(std::unique_ptr<Backend> inner, bool thread) : inner_(std::move(inner)), thread_(thread) {
        cur_ = NewBatch();
        if (thread_) {
            g_recorded.store(this);
            Gate(1, nv2a_pfifo_put());   // what the title put before the first recording: read
            // from guest code (the title polling the GPU's progress): a host section around it, or a guest thread
            // parked here holding cap_ froze the next one to make a Direct3D call (it holds the CPU and g_lock)
            nv2a_user_read_hook = [] {
                g_hook_busy.fetch_add(1);
                compat_host_enter();
                if (Recorded* r = g_recorded.load()) r->TitleWaits();
                compat_host_leave();
                g_hook_busy.fetch_sub(1);
            };
#if defined(NGB_DIRECT3D) && defined(__SWITCH__)
            // libnx normally gives a pthread 128 KiB. This worker now owns
            // Vulkan pipeline creation, formerly on the guest's 2 MiB stack.
            pthread_attr_t attrs;
            int rc = pthread_attr_init(&attrs);
            if (!rc) {
                rc = pthread_attr_setstacksize(&attrs, 2 * 1024 * 1024);
                if (!rc) rc = pthread_create(&native_thread_, &attrs, [](void* self) -> void* {
                    static_cast<Recorded*>(self)->Run();
                    return nullptr;
                }, this);
                pthread_attr_destroy(&attrs);
            }
            if (rc) {
                nv2a_user_read_hook = nullptr;
                g_recorded.store(nullptr);
                nv2a_pfifo_gate(0, 0);
                thread_ = false;
                ngb_kernel_log("3D scene render thread unavailable, drawing synchronously");
            }
#else
            std::thread t([this] { Run(); });
            render_ = t.get_id();
            t.detach();
#endif
        }
    }
    // Only exit() comes here (the game leaves by _exit): the thread is stopped and waited for, so nothing of this is
    // freed under it. A guest thread in the hook is let out first.
    ~Recorded() override {
        if (!thread_) { FreeBatches(); return; }
        nv2a_user_read_hook = nullptr;
        g_recorded.store(nullptr);
        for (int i = 0; g_hook_busy.load(); i++) {   // (a thread held in the hook past 5 s: leaving, not freeing)
            if (i >= 50000) {
                std::fprintf(stderr, "[D3D] a thread still in the progress hook after 5 s: leaving\n");
                std::fflush(nullptr);
                std::_Exit(1);
            }
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        {
            std::lock_guard lock(m_);
            stop_ = true;
        }
        cv_.notify_all();
        nv2a_pfifo_gate(0, 0);
#if defined(NGB_DIRECT3D) && defined(__SWITCH__)
        if (pthread_equal(pthread_self(), native_thread_)) {
#else
        if (std::this_thread::get_id() == render_) {
#endif
            // exit() on the render thread itself (a fatal renderer error, its message already shown): Run never
            // resumes, and the title's thread may be waiting on what this would free -- leaving now
            std::fflush(nullptr);
            std::_Exit(1);
        }
        std::unique_lock lock(m_);
        if (!done_cv_.wait_for(lock, std::chrono::seconds(5), [&] { return exited_; })) {
            // held in a GPU wait that is not ending: the process goes now, as the game's own exit does, rather than
            // free the queue and the renderer under the thread
            std::fprintf(stderr, "[D3D] the render thread did not stop in 5 s: leaving\n");
            std::fflush(nullptr);
            std::_Exit(1);
        }
        lock.unlock();
#if defined(NGB_DIRECT3D) && defined(__SWITCH__)
        pthread_join(native_thread_, nullptr);
#endif
        FreeBatches();
    }

    bool Init(uint32_t width, uint32_t height) override { return inner_->Init(width, height); }

    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, const IndexBounds*, CombatEffect effect) override {
        std::lock_guard lock(cap_);
        RecordDraw(s, prim, start, count, indices, {0, ~0u}, effect);
    }
    void DrawPrepared(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                      const uint8_t* indices, PreparedState changes, CombatEffect effect) override {
        std::lock_guard lock(cap_);
        RecordDraw(s, prim, start, count, indices, changes, effect);
    }
#ifdef NGB_DIRECT3D
    void RecordOrderedQuads(State& s, std::span<const OrderedParticleQuad> quads, PreparedState changes) override {
        std::lock_guard lock(cap_);
        for (const auto& q : quads) {
            q.Apply(s);
            const auto* indices = reinterpret_cast<const uint8_t*>(q.indices.data());
            if (&q != quads.data() && last_state_ == DrawState::Particles && !cur_->cmds.empty() &&
                cur_->cmds.back().op == Op::Billboards && !header_has_up_ && header_batch_ == cur_->id &&
                changes.revision && fixed_revision_ + 1 == changes.revision && CanInstanceBillboards(s, false)) {
                // No game code can write a header or issue another command between
                // these inputs. Capture newly selected resources and their lifetimes.
                if (stream_headers_[0].key != q.stream.vb) SendHeader(q.stream.vb, stream_headers_[0]);
                if (texture_headers_[0].key != q.texture) {
                    if (q.texture) SendHeader(q.texture, texture_headers_[0]);
                    else texture_headers_[0] = {};
                }
                header_mask_ |= PreparedState::HeaderWrite(q.stream.vb) | PreparedState::HeaderWrite(q.texture);
                FlushHeaders();
                SendPeek(s);
                auto& sent = recorded_[size_t(DrawState::Particles)].value;
                q.Apply(sent);
                RememberEffectChanges(changes, DrawState::Particles);
                AppendParticleStrip(q.stream, q.texture, ParticleMesh(indices, 4), q.instance);
            } else RecordDraw(s, 6, 0, 4, indices, changes, CombatEffect::None);
            if (changes.revision) ++changes.revision;
        }
    }
    void DrawSnapshot(const State& s, uint32_t prim, uint32_t start, const std::shared_ptr<const IndexSnapshot>& indices,
                      PreparedState changes, CombatEffect effect) override {
        std::lock_guard lock(cap_);
        RecordDraw(s, prim, start, indices->count(), indices->data(), changes, effect, indices);
    }
#endif
    void RecordDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                    const uint8_t* indices, PreparedState changes, CombatEffect effect,
                    const std::shared_ptr<const IndexSnapshot>& immutable = {}) {
#ifdef NGB_DIRECT3D
        const bool segment = (prim == 2 || prim == 4) && count == 2 && !indices;
        if (thread_ && segment && !start && !recording_visibility_ &&
            !(s.vs_handle & 1) && s.streams[0].vb && s.streams[0].stride && s.streams[0].stride <= 256 &&
            kernel::R32(s.streams[0].vb) == 0x80000001u && !SamplesOutput(s)) {
            RecordLines(s, prim, changes, effect);
            return;
        }
        const bool resident_instance = immutable && ngb_scene_enabled;
        if (thread_ && prim == 6 && !start && indices && count >= 3 && (count <= 32 || resident_instance) &&
            effect == CombatEffect::None && !recording_visibility_ && CanInstanceBillboards(s, resident_instance)) {
            RecordParticleStrip(s, indices, count, changes, immutable);
            return;
        }
        const size_t before = cur_->cmds.size();
#endif
        SendState(s, start + count, changes);
#ifdef NGB_DIRECT3D
        if (before == cur_->cmds.size() && before && cur_->cmds.back().op == Op::Draw && !cur_->HasHeaderBoundary()) {
#ifndef NGB_FAULT_ONLY
            ++same_state_pairs_;
#endif
            Cmd& prev = cur_->cmds.back();
            // An ordinary bound vertex buffer also permits joining adjacent
            // endpoint pairs without taking a new copy of its vertices.
            if (segment && !recording_visibility_ && !prev.d && prev.effect == effect &&
                ((prev.a == 2 && !(prev.c & 1)) || (prev.a == 4 && prev.c == 2)) &&
                prev.c < 1024 && uint64_t(prev.b) + prev.c == start && !SamplesOutput(s)) {
                prev.a = 2;
                prev.c += 2;
                return;
            }
            if (prev.effect == effect && prim == 6 && prev.a == prim && indices && prev.d == 1 && prev.b == start &&
                TryJoinStrips(s, prev, indices, count)) {
#ifndef NGB_FAULT_ONLY
                ++merged_strips_;
#endif
                return;
            }
#ifndef NGB_FAULT_ONLY
            unsigned width = prim == 5 ? 3 : prim == 2 ? 2 : prim == 1 ? 1 : 0;
            if (width && prev.a == prim && prev.c && count && !(prev.c % width) && !(count % width) &&
                (indices ? prev.d && start == prev.b : !prev.d && uint64_t(prev.b) + prev.c == start))
                ++list_pairs_;
#endif
        }
#endif
        Cmd c{Op::Draw};
        c.effect = effect;
        c.a = prim;
        c.b = start;
        c.c = count;
        if (indices) {
#ifdef NGB_DIRECT3D
            if (immutable) {
                c.d = 2;
                c.size = RetainIndices(immutable);
            } else if (thread_ && changes.mesh_slot && changes.mesh_slot <= std::size(worker_indices_) &&
                       prim == 6 && !start && count >= 64 && count <= 2048) {
                c.d = 3;
                c.size = changes.mesh_slot - 1;
                c.data = Put(indices, size_t(count) * 2);
            } else if (CaptureIndices(indices, count, c.size)) c.d = 2;
            else
#endif
            {
                c.d = 1;
                c.data = Put(indices, size_t(count) * 2);
            }
        }
        cur_->cmds.push_back(c);
        if (!thread_ || cur_->CommandCount() >= kBatchCommands) Submit();
    }

    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override {
        std::lock_guard lock(cap_);
        SendState(s, 0);
        Cmd c{Op::Clear};
        c.a = count;
        c.b = flags;
        c.c = color;
        c.d = stencil;
        c.f = z;
        if (count && rects) {
            c.data = Put(rects, size_t(count) * 16);
            c.size = count * 16;
        }
        cur_->cmds.push_back(c);
        if (!thread_) Submit();
    }

    // rects and points are taken now; the copy itself runs in order
    void Copy(const Surface& src, const Surface& dst, uint32_t count, const uint8_t* src_rects,
              const uint8_t* dst_points) override {
        std::lock_guard lock(cap_);
        SendHeader(src.header);
        SendHeader(dst.header);
        FlushHeaders();
        Cmd c{Op::Copy};
        c.a = count;
        c.b = count && src_rects ? Put(src_rects, count * 16) + 1 : 0;     // (offsets + 1: 0 none)
        c.c = count && dst_points ? Put(dst_points, count * 8) + 1 : 0;
        c.s1 = src;
        c.s2 = dst;
        cur_->cmds.push_back(c);
        if (!thread_) Submit();
    }

    void Present(const Surface& front) override {
        uint64_t id;
        {
            std::lock_guard lock(cap_);
#if defined(NGB_DIRECT3D) && !defined(NGB_FAULT_ONLY)
            ngb_direct_draw_pairs(same_state_pairs_, list_pairs_, merged_strips_, index_hits_);
            same_state_pairs_ = list_pairs_ = merged_strips_ = index_hits_ = 0;
#endif
            SendHeader(front.header);
            FlushHeaders();
            SendPeek(recorded_[size_t(last_state_)].value);
            Cmd c{Op::Present};
            c.s1 = front;
            c.quick = int32_t(cur_->quick.size());
            cur_->quick.emplace_back();
            inner_->CaptureQuick(cur_->quick.back());
            cur_->cmds.push_back(c);
            id = Submit();
        }
        // the title records one frame while the one before it draws: the wait for that one in FrameWait, which
        // the hook calls once g_lock and the host section are let go -- the wait gives the virtual CPU away, and
        // another guest thread taking it and then g_lock (a Direct3D call: the in-game menu's) froze the game
        if (thread_) {
            frame_wait_ = last_present_;
            last_present_ = id;
        }
    }
    void FrameWait() override {
        NativeDiagScope diag(ND_FRAME_WAIT);
        uint64_t id = frame_wait_;
        frame_wait_ = 0;
        if (thread_ && id) Wait(id, true, OverlapPresent());
    }

    // A native API fence names a recorded batch. Reaching it means all guest
    // input has been uploaded; Vulkan owns the GPU lifetimes from that point.
    uint32_t Fence() override {
        std::lock_guard lock(cap_);
        return uint32_t(Submit());
    }
    bool FencePending(uint32_t fence) override {
        return thread_ && fence && done_.load(std::memory_order_acquire) < fence;
    }
    void WaitFence(uint32_t fence) override {
        NativeDiagScope diag(ND_FENCE_WAIT);
        if (thread_ && fence) Wait(fence);
    }
    bool Busy(uint32_t resource) override {
        std::lock_guard lock(cap_);
        return thread_ && done_.load() < ResourceBatch(resource);
    }
    void WaitResource(uint32_t resource) override {
        NativeDiagScope diag(ND_RESOURCE_WAIT);
        uint64_t id = 0;
        {
            std::lock_guard lock(cap_);
            id = ResourceBatch(resource);
        }
        if (thread_ && id) Wait(id);
    }

    void Sync(uint32_t data, uint32_t size) override {
        NativeDiagScope diag(ND_READBACK_WAIT);
        uint64_t id;
        {
            std::lock_guard lock(cap_);
            Cmd c{Op::Sync}; c.a = data; c.b = size;
            cur_->cmds.push_back(c);
            id = Submit();
        }
        if (thread_) Wait(id);
    }
    void SyncLate(uint32_t data) override {
        // A synchronous result is also valid for a non-blocking lock. This
        // uncommon path favours correctness until an asynchronous copy exists.
        Sync(data, 0);
    }
    void Flush() override {
        std::lock_guard lock(cap_);
        cur_->cmds.push_back(Cmd{Op::Flush});
        Submit();
    }
    void SetGamma(const uint8_t* ramp) override {
        std::lock_guard lock(cap_);
        Cmd c{Op::Gamma};
        c.data = Put(ramp, 768);
        cur_->cmds.push_back(c);
        if (!thread_) Submit();
    }
    void VisibilityBegin() override {
        std::lock_guard lock(cap_);
#ifdef NGB_DIRECT3D
        recording_visibility_ = true;
#endif
        cur_->cmds.push_back(Cmd{Op::VisBegin});
        if (!thread_) Submit();
    }
    void VisibilityEnd(uint32_t report) override {
        std::lock_guard lock(cap_);
#ifdef NGB_DIRECT3D
        recording_visibility_ = false;
#endif
        Cmd c{Op::VisEnd};
        c.a = report;
        cur_->cmds.push_back(c);
        if (!thread_) Submit();
    }

#ifdef NGB_DIRECT3D
    void CheckError() const {
        if (failed_.load(std::memory_order_acquire)) ngb_stop(failure_.reason, failure_.detail);
    }
    void Drain() {
        uint64_t id;
        {
            std::lock_guard lock(cap_);
            id = Submit();
        }
        Wait(id, false);
    }
#endif

    // The title reads the push buffer's progress (it may be waiting on it): what it has recorded since the last
    // batch goes now (Release). Skipped while a call is being recorded.
    void TitleWaits() {
        if (g_pace_on) g_pace.hook++;
        if (!cap_.try_lock()) {
            if (g_pace_on) g_pace.hook_busy++;
            return;
        }
        if (g_pace_on) (cur_->Empty() ? g_pace.hook_gate : g_pace.hook_submit)++;
        Release();
        cap_.unlock();
    }

private:
    void FreeBatches() {
        delete cur_;
        for (Batch* b : free_) delete b;
        for (Batch* b : queue_) delete b;
    }

    Batch* NewBatch() {
        Batch* b;
        {
            std::lock_guard lock(m_);
            if (free_.empty()) {
                b = new Batch;
            } else {
                b = free_.back();
                free_.pop_back();
            }
        }
        b->id = ++next_id_;
        return b;
    }

#ifdef NGB_DIRECT3D
    // Both model archives and live index buffers can submit the same mesh
    // several times per batch. A table collision merely adds another reference.
    // Accessed exclusively during playback. Slot reuse, recycled addresses and
    // guest writes all require the same full comparison against the batch copy.
    const std::shared_ptr<const IndexSnapshot>& PlaybackIndices(unsigned slot, const uint8_t* data, unsigned count) {
        auto& saved = worker_indices_[slot];
        const size_t bytes = size_t(count) * 2;
        if (!saved || saved->count() != count || !EqualBytes(saved->data(), data, bytes)) {
            std::vector<uint16_t> copy(count);
            std::memcpy(copy.data(), data, bytes);
            saved = std::make_shared<IndexSnapshot>(std::move(copy));
        }
        return saved;
    }

    uint32_t RetainIndices(const std::shared_ptr<const IndexSnapshot>& snapshot) {
        auto& slot = index_positions_[snapshot->id % std::size(index_positions_)];
        if (slot.snapshot != snapshot->id || slot.batch != cur_->id) {
            uint32_t position = uint32_t(cur_->index_snapshots.size());
            cur_->index_snapshots.push_back(snapshot);
            slot = {snapshot->id, cur_->id, position};
        }
        return slot.position;
    }

    // Promote a recurring source only on its second use. Pending batches own
    // immutable snapshots; a guest overwrite or a cache collision can't change them.
    bool CaptureIndices(const uint8_t* src, unsigned count, uint32_t& position) {
        if (count < 64 || count > 4096) return false;
        uintptr_t key = reinterpret_cast<uintptr_t>(src);
        size_t set = ((key >> 2) ^ (key >> 13) ^ count) & (std::size(index_slots_) - 1);
        auto& ways = index_slots_[set];
        auto matches = [&](unsigned way) { return ways[way].source == src && ways[way].count == count; };
        unsigned way = 0;
        if (!matches(0)) {
            if (matches(1)) way = 1;
            else {
                way = index_victim_[set];
                ways[way] = {src, count, {}};
                index_victim_[set] = way ^ 1;
                return false;
            }
        }
        index_victim_[set] = way ^ 1;
        auto& slot = ways[way];
        const size_t bytes = size_t(count) * 2;
        if (slot.snapshot && EqualBytes(slot.snapshot->data(), src, bytes)) {
#ifndef NGB_FAULT_ONLY
            ++index_hits_;
#endif
        } else {
            std::vector<uint16_t> copy(count);
            std::memcpy(copy.data(), src, bytes);
            slot.snapshot = std::make_shared<IndexSnapshot>(std::move(copy));
        }
        position = RetainIndices(slot.snapshot);
        return true;
    }

    // A per-draw resolve can observe the output produced by the preceding draw.
    static bool SamplesOutput(const State& s) {
        for (uint32_t texture : s.textures) {
            if (!texture) continue;
            uint32_t data = kernel::R32(texture + 4) & 0x7fffffffu;
            if (data == (s.rt.data & 0x7fffffffu) || data == (s.zs.data & 0x7fffffffu)) return true;
        }
        return false;
    }

    // Append to the open native draw while the producer still owns it. Other
    // draw kinds must see all intervening changes when they next record state.
    bool ContinueEffect(const State& s, uint32_t vertices, PreparedState changes, DrawState kind,
                        bool& captured_inputs) {
        auto& record = recorded_[size_t(kind)];
        if (!changes.revision || changes.changed == ~0u || fixed_source_ != &s ||
            fixed_revision_ + 1 != changes.revision || last_state_ != kind ||
            header_batch_ != cur_->id || header_has_up_ || cur_->HasHeaderBoundary() ||
            !s.constants_revision || record.constants_revision != s.constants_revision ||
            !s.lights_revision || record.value.lights_revision != s.lights_revision ||
            record.value.vs != s.vs || record.value.ps != s.ps) return false;
        const auto* sent = reinterpret_cast<const uint8_t*>(&record.value);
        const auto* now = reinterpret_cast<const uint8_t*>(&s);
        // The particle command already owns both values for this instance.
        // Another draw kind can append only if it sees the same two values.
        if (kind != DrawState::Particles && (changes.changed & PreparedState::InstanceValues) &&
            (std::memcmp(sent + kInstanceFactor.off, now + kInstanceFactor.off, kInstanceFactor.len) ||
             std::memcmp(sent + kInstanceWorld.off, now + kInstanceWorld.off, kInstanceWorld.len))) return false;
        if ((changes.changed & PreparedState::PrimaryTexture) && record.value.textures[0] != s.textures[0])
            return false;
        if ((changes.changed & PreparedState::PrimaryStream) &&
            std::memcmp(&record.value.streams[0], &s.streams[0], sizeof(State::Stream))) return false;
        uint32_t ranges = PreparedState::FullRanges(changes.changed) & ((1u << kStateRanges.size()) - 1);
        while (ranges) {
            const Range r = kStateRanges[__builtin_ctz(ranges)];
            if (std::memcmp(sent + r.off, now + r.off, r.len)) return false;
            ranges &= ranges - 1;
        }
        static const bool verify = ngb_diagnostic_env("NGB_NATIVE_MESH_VERIFY") != nullptr;
        if (verify) VerifyFixedRanges(sent, now, changes.changed);
        const size_t before = cur_->cmds.size();
        SendDrawHeaders(s, vertices, kind, changes.changed, verify);
        SendPeek(s);
        captured_inputs = true;
        if (header_has_up_ || cur_->HasHeaderBoundary() || before != cur_->cmds.size()) return false;
        RememberEffectChanges(changes, kind);
        return true;
    }

    void RememberEffectChanges(PreparedState changes, DrawState kind) {
        fixed_revision_ = changes.revision;
        for (size_t i = 0; i < pending_changes_.size(); ++i)
            if (i != size_t(kind)) pending_changes_[i] |= changes.changed;
    }

    // Fixed-function UP draws consume only stream zero. Snapshot the two
    // endpoints now, even if the game changes its scratch buffer on the next call.
    void RecordLines(const State& s, uint32_t prim, PreparedState changes, CombatEffect effect) {
        const auto stream = s.streams[0];
        bool captured_inputs = false;
        if (!cur_->cmds.empty()) {
            const auto& last = cur_->cmds.back();
            if (last.op == Op::Lines && last.effect == effect && last.c < 1024 &&
                last.data + size_t(last.c) * stream.stride == ((cur_->bytes.size() + 3) & ~size_t(3)) &&
                ContinueEffect(s, 2, changes, DrawState::Lines, captured_inputs)) {
                const uint32_t source = kernel::R32(stream.vb + 4);
                Put(kernel::HostPtr(source, stream.stride * 2), stream.stride * 2);
                cur_->cmds.back().c += 2;
                return;
            }
        }
        SendState(s, 2, changes, DrawState::Lines, captured_inputs);
        uint32_t source = kernel::R32(stream.vb + 4);
        uint32_t offset = Put(kernel::HostPtr(source, stream.stride * 2), stream.stride * 2);
        auto& commands = cur_->cmds;
        if (!commands.empty() && !cur_->HasHeaderBoundary()) {
            auto& last = commands.back();
            if (last.op == Op::Lines && last.effect == effect && last.c < 1024 && last.data + last.c * stream.stride == offset) {
                last.c += 2;
                return;
            }
        }
        Cmd c{Op::Lines};
        c.state = DrawState::Lines;
        c.a = prim;
        c.effect = effect;
        c.data = offset;
        c.b = source;
        c.c = 2;
        commands.push_back(c);
        if (cur_->CommandCount() >= kBatchCommands) Submit();
    }

    // A repeated last and first index separate the strips. The second strip
    // starts at an even index so face culling sees its original winding.
    bool TryJoinStrips(const State& s, Cmd& prev, const uint8_t* indices, uint32_t count) {
        if (count < 3 || count > 32 || prev.c < 3 || prev.c > 64 || recording_visibility_ ||
            !s.rs[kRsZEnable] || (s.vs_handle & 0xf) == 4 ||
            s.rs[kRsFillMode] == 0x1B00 || s.rs[kRsFillMode] == 0x1B01) return false;
        // Some game passes sample a render target. Keep their per-draw resolves.
        if (SamplesOutput(s)) return false;
        const size_t end = size_t(prev.data) + prev.c * sizeof(uint16_t);
        if (end != cur_->bytes.size()) return false;
        // Keep the same vertex fetch footprint: joining two sparse strips must
        // not turn them into a dense upload spanning unrelated guest memory.
        auto bounds = [](const uint8_t* src, uint32_t n) {
            std::pair<unsigned, unsigned> range{UINT16_MAX, 0};
            for (uint32_t i = 0; i < n; ++i) {
                uint16_t v;
                std::memcpy(&v, src + 2*i, 2);
                range.first = std::min(range.first, unsigned(v));
                range.second = std::max(range.second, unsigned(v));
            }
            return range;
        };
        auto a = bounds(cur_->bytes.data() + prev.data, prev.c);
        auto b = bounds(indices, count);
        if (a.first > b.second + 1 || b.first > a.second + 1 ||
            a.second - a.first + 1 > 2*prev.c + 64 || b.second - b.first + 1 > 2*count + 64) return false;

        unsigned padding = 2 + (prev.c & 1);
        cur_->bytes.resize(end + 2*(padding + count));
        auto* dest = cur_->bytes.data() + end;
        std::memcpy(dest, dest - 2, 2);
        for (unsigned i = 1; i < padding; ++i) std::memcpy(dest + 2*i, indices, 2);
        std::memcpy(dest + 2*padding, indices, count * 2);
        prev.c += padding + count;
        return true;
    }
#endif

#ifdef NGB_DIRECT3D
    static bool CanInstanceBillboards(const State& s, bool resident) {
        // Resident rigid models can use the same per-instance world matrix
        // and colour as a sprite. Exclude XYZRHW, skinned and shader handles.
        bool rigid = resident && (s.vs_handle & 0x400f) == 2 && s.vs_handle < 0x10000;
        if ((!rigid && s.vs_handle != 0x142) || s.ps || s.rs[kRsLighting] || s.rs[kRsVertexBlend] ||
            !s.rs[kRsZEnable] || !s.simple[kMBlendEnable / 4] || s.simple[kMSrcBlend / 4] != 0x302 ||
            (s.simple[kMDestBlend / 4] != 1 && s.simple[kMDestBlend / 4] != 0x303) ||
            s.simple[kMBlendOp / 4] != 0x8006) return false;
        // The two-stage BC3 path clips each strip to its own screen rectangle
        // and may discard one transparent instance. Keep those draws individual.
        if (s.simple[kMDestBlend / 4] == 0x303 && s.textures[0] && !s.tss[0][kTssTextureTransformFlags] &&
            s.tss[0][kTssColorOp] == 4 && s.tss[0][kTssColorArg1] == 2 &&
            s.tss[1][kTssColorOp] == 4 && s.tss[1][kTssColorArg1] == 3) {
            TextureDesc tex;
            if (Describe(s.textures[0], tex) && tex.format == 0x0f && tex.width == 128 && tex.height == 128 &&
                tex.levels == 1) return false;
        }
        // UP streams take a private vertex copy with every draw.
        if (!s.streams[0].vb || (kernel::R32(s.streams[0].vb) & 0x80000000u)) return false;
        uint32_t generated = 0;
        for (unsigned i = 0; i < s.textures.size(); ++i) {
            if (!s.textures[i]) continue;
            // Each draw that samples its own target needs a fresh copy.
            uint32_t data = kernel::R32(s.textures[i] + 4) & 0x0fffffffu;
            if (data == (s.rt.data & 0x0fffffffu) || data == (s.zs.data & 0x0fffffffu)) return false;
            if (s.tss[i][kTssTexCoordIndex] >> 16) generated |= 1u << i;
        }
        // Only a sampled generated coordinate needs the per-particle view-space transform.
        return !generated || !(generated & FixedTextureSampleMask(s));
    }

    ParticleIndices ParticleMesh(const uint8_t* indices, uint32_t count) {
        if (count == 4) {
            uint16_t v[4];
            std::memcpy(v, indices, sizeof v);
            if ((v[0] | v[1] | v[2] | v[3]) < 4) {
                unsigned key = v[0] | v[1] << 2 | v[2] << 4 | v[3] << 6;
                return {0, 4, quad_topologies[key].bounds, uint16_t(key + 1)};
            }
        }
        const size_t bytes = count * sizeof(uint16_t);
        auto& mesh = cur_->particle_indices[count % cur_->particle_indices.size()];
        if (mesh.count != count || std::memcmp(cur_->bytes.data() + mesh.offset, indices, bytes))
            mesh = {Put(indices, bytes), count, IndexRange(indices, count)};
        return mesh;
    }

    void RecordParticleStrip(const State& s, const uint8_t* indices, uint32_t count, PreparedState changes,
                             const std::shared_ptr<const IndexSnapshot>& immutable) {
        // Replay restores these four values for each run/instance. Keeping them
        // out of state deltas also handles a one-particle run between two lines.
        const bool local_quad = immutable && count == 4 && immutable->bounds.last < 4;
        const ParticleIndices mesh = immutable && ngb_scene_enabled && !local_quad
            ? ParticleIndices{0, count, immutable->bounds, 0, 1 + RetainIndices(immutable)}
            : ParticleMesh(indices, count);
        const BillboardInstance instance{s.transforms[256], s.rs[kRsTextureFactor]};
        State& sent = recorded_[size_t(DrawState::Particles)].value;
        instance.Apply(sent);
        if (sent.streams[0].vb != s.streams[0].vb)
            changes.changed |= PreparedState::PrimaryHeader | PreparedState::HeaderWrite(s.streams[0].vb);
        if (sent.textures[0] != s.textures[0])
            changes.changed |= PreparedState::PrimaryHeader | PreparedState::HeaderWrite(s.textures[0]);
        sent.streams[0] = s.streams[0];
        sent.textures[0] = s.textures[0];
        bool captured_inputs = false;
        // The strip owns its texture, stream and indices. A different mesh can
        // therefore continue the same ordered command if its shared state and
        // resource headers still match. Start a new strip below for its bindings.
        if (cur_->cmds.empty() || cur_->cmds.back().op != Op::Billboards ||
            !ContinueEffect(s, count, changes, DrawState::Particles, captured_inputs))
            SendState(s, count, changes, DrawState::Particles, captured_inputs);
        AppendParticleStrip(s.streams[0], s.textures[0], mesh, instance);
    }

    void AppendParticleStrip(State::Stream stream, uint32_t texture, const ParticleIndices& mesh,
                             const BillboardInstance& instance) {
        auto& commands = cur_->cmds;
        auto& strips = cur_->strips;
        if (commands.empty() || commands.back().op != Op::Billboards || cur_->HasHeaderBoundary()) {
            Cmd batch{Op::Billboards};
            batch.state = DrawState::Particles;
            batch.a = uint32_t(strips.size());
            commands.push_back(batch);
        }
        auto& batch = commands.back();
        if (!batch.c || strips.back().count == kBillboardsPerDraw ||
            strips.back().texture != texture || strips.back().stream.vb != stream.vb ||
            strips.back().stream.stride != stream.stride || !strips.back().indices.Same(mesh)) {
            strips.push_back({stream, texture, uint32_t(cur_->billboards.size()), 0, mesh});
            ++batch.c;
        }
        cur_->billboards.push_back(instance);
        ++strips.back().count;
        if (cur_->CommandCount() >= kBatchCommands || cur_->billboards.size() >= kBatchCommands) Submit();
    }
#endif

    uint32_t Put(const void* p, size_t n) {
        size_t at = (cur_->bytes.size() + 3) & ~size_t(3);
        cur_->bytes.resize(at + n);
        std::memcpy(cur_->bytes.data() + at, p, n);
        return uint32_t(at);
    }

    // a header as it is now, to the renderer's copies when it changed since it was last sent
    uint64_t ResourceBatch(uint32_t resource) {
        if (!resource) return 0;
#ifdef NGB_DIRECT3D
        uint64_t id = 0;
        auto take = [&](uint32_t header) {
            auto i = sent_headers_.find(header);
            if (i != sent_headers_.end()) id = std::max(id, i->second.last_use);
        };
        take(resource);
        auto data = data_batches_.find(kernel::R32(resource + 4) & 0x0fffffffu);
        if (data != data_batches_.end()) id = std::max(id, data->second);
        if ((kernel::R32(resource) & 0x70000) == 0x50000) {
            if (uint32_t parent = kernel::R32(resource + 20)) take(parent);
        }
        return id;
#else
        return 0;
#endif
    }
#ifdef NGB_DIRECT3D
    // Producer-side entries never move on rehash. Last use includes
    // aliases, even when this header has no current descriptor snapshot.
    struct SentHeader {
        struct { uint32_t w[5]; } copy{};
        bool captured = false;
        uint64_t batch = 0;
        uint32_t data = 0, parent = 0;
        uint64_t last_use = 0;
        uint64_t *data_use = nullptr, *parent_use = nullptr;
    };
    static_assert(sizeof(SentHeader) == 64);
#else
    struct SentHeader { HeaderCopy copy{}; };
#endif
    struct Recent {
        uint32_t key = 0;
        SentHeader* entry = nullptr;
    };
    // Materials alternate between several colliding headers. Keep their
    // map pointers together. A hit still reads the live guest descriptor.
    struct alignas(64) HeaderSet { Recent slots[4]; };
    std::array<HeaderSet, 256> recent_{};
    Recent& RecentHeader(uint32_t header) {
        const auto hash = (header >> 4) ^ (header >> 13) ^ (header >> 21);
        auto& slots = recent_[hash & (recent_.size() - 1)].slots;
        if (slots[0].key == header) return slots[0];
        if (slots[1].key == header) return slots[1];
        if (slots[2].key == header) return slots[2];
        if (slots[3].key == header) return slots[3];
        slots[3] = slots[2];
        slots[2] = slots[1];
        slots[1] = slots[0];
        slots[0] = {header, &sent_headers_[header]};
        return slots[0];
    }
#ifdef NGB_DIRECT3D
    Recent texture_headers_[4]{}, palette_headers_[4]{}, stream_headers_[16]{}, target_headers_[2]{};
    bool primary_textures_only_ = false;
    bool primary_stream_only_ = false;

    // Capture the fields used by a draw. The guest's external and binding
    // reference counts and its last-use stamp change on ordinary rebinds.
    // They remain live in guest memory and never change a GPU descriptor.
    // A stream needs the common word to select the UP path. For an
    // ordinary page keep the adjacent data word from that same load.
    struct StreamPrefix { uint32_t common, data; };
    static_assert(sizeof(StreamPrefix) == 8);
    static HeaderCopy DrawHeader(uint32_t header, uint32_t& parent, const StreamPrefix* prefix = nullptr) {
        HeaderCopy now{};
        const uint8_t* page = nullptr;
        if (prefix) {
            std::memcpy(now.w, prefix, 8);
        } else {
            page = static_cast<const uint8_t*>(kernel::ReadPage(header, 24));
            std::memcpy(now.w, page ? page : kernel::ReadPtr(header, 8), 8);
        }
        now.w[0] &= ~0x0078ffffu;
        const uint32_t type = now.w[0] & 0x70000;
        if (type >= 0x20000 && type != 0x30000)
            std::memcpy(now.w + 3, page ? page + 12 : kernel::ReadPtr(header + 12, 8), 8);
        parent = 0;
        if (type == 0x50000)
            std::memcpy(&parent, page ? page + 20 : kernel::ReadPtr(header + 20, 4), 4);
        return now;
    }
    bool HeaderStillCurrent(uint32_t header, const SentHeader& sent) const {
        if (!sent.captured || sent.batch != cur_->id) return false;
        uint32_t parent;
        auto now = DrawHeader(header, parent);
        return parent == sent.parent && !std::memcmp(now.w, sent.copy.w, sizeof now.w);
    }
#endif
    void SendHeader(uint32_t header) {
        if (header) SendHeader(header, RecentHeader(header));
    }
#ifdef NGB_DIRECT3D
    void SendHeader(uint32_t header, Recent& r, const StreamPrefix* prefix = nullptr) {
#else
    void SendHeader(uint32_t header, Recent& r) {
#endif
        if (r.key != header) r = RecentHeader(header);
        auto& sent = *r.entry;
#ifndef NGB_DIRECT3D
        HeaderCopy now{};
        // VB, IB and palette headers end after the third word.
        std::memcpy(now.w, kernel::ReadPtr(header, 12), 12);
        const uint32_t type = now.w[0] & 0x70000;
        if (type >= 0x20000 && type != 0x30000)
            std::memcpy(now.w + 3, kernel::ReadPtr(header + 12, 8), 8);
        if (!std::memcmp(sent.copy.w, now.w, sizeof now.w)) return;
#else
        uint32_t parent;
        HeaderCopy now = DrawHeader(header, parent, prefix);
        // The copied descriptor and the lifetime maps are independent. A
        // parent-only change must still refresh the lifetime of the alias.
        const bool same = sent.captured && SameRecord<sizeof now.w>(now.w, sent.copy.w);
        if (same && sent.batch == cur_->id && sent.parent == parent &&
            sent.data == (now.w[1] & 0x0fffffffu)) return;
        if (ngb_d3d_native_enabled()) {
            const uint32_t data = now.w[1] & 0x0fffffffu;
            // The maps retain the last batch using each alias. A model can
            // bind the same backing store many times inside one batch.
            if (sent.batch != cur_->id || sent.data != data || sent.parent != parent) {
                if (!sent.data_use || sent.data != data) sent.data_use = &data_batches_[data];
                if (sent.parent != parent) sent.parent_use = parent ? &sent_headers_[parent].last_use : nullptr;
                sent.last_use = *sent.data_use = cur_->id;
                if (sent.parent_use) *sent.parent_use = cur_->id;
                sent.batch = cur_->id;
                sent.data = data;
                sent.parent = parent;
            }
        }
        if (same) return;
        sent.captured = true;
#endif
        std::memcpy(sent.copy.w, now.w, sizeof now.w);
        HeaderSend h{header, {}};
        std::memcpy(h.w, now.w, sizeof h.w);
        cur_->headers.push_back(h);
    }
    // a vertex buffer of the renderer's own, its data in the title's memory (DrawVerticesUP: Common bit 31): the
    // vertices copied, the copy's header pointing at them
    void SendUpHeader(uint32_t header, uint32_t bytes) {
        HeaderSend h{header, {}};
        std::memcpy(h.w, kernel::HostPtr(header), 12);
        h.data = int32_t(Put(kernel::HostPtr(h.w[1]), bytes));
        auto& slot = *RecentHeader(header).entry;
#ifdef NGB_DIRECT3D
        // Sending UP vertices invalidates the capture, but the same
        // resource may still have users in a pending batch.
        auto id = slot.last_use;
        slot = {};
        slot.last_use = id;
#else
        slot = {};
#endif
        cur_->headers.push_back(h);
    }
    // Header payloads live in their batch. The boundary keeps repeated binds
    // and inline vertex copies ordered without a second copy through bytes.
    void FlushHeaders() {
        const auto end = uint32_t(cur_->headers.size());
        auto& groups = cur_->header_groups;
        if (end != (groups.empty() ? 0u : groups.back().header_end))
            groups.push_back({uint32_t(cur_->cmds.size()), end});
    }
#ifdef NGB_DIRECT3D
    void VerifyPreparedHeader(uint32_t header) const {
        if (!header) return;
        auto it = sent_headers_.find(header);
        if (it == sent_headers_.end() || !HeaderStillCurrent(header, it->second))
            ngb_stop("native mesh recorder missed resource change", header);
    }

    void VerifyDrawHeaders(const State& s, bool lines) const {
        for (auto h : s.textures) VerifyPreparedHeader(h);
        for (auto h : s.palettes) VerifyPreparedHeader(h);
        for (unsigned i = lines ? 1 : 0; i < s.streams.size(); ++i)
            VerifyPreparedHeader(s.streams[i].vb);
        VerifyPreparedHeader(s.rt.header);
        VerifyPreparedHeader(s.zs.header);
    }

    void SendDrawHeaders(const State& s, uint32_t vertices, DrawState kind, uint32_t changed, bool verify) {
        const bool lines = kind == DrawState::Lines;
        const bool full = header_batch_ != cur_->id || (changed & PreparedState::ResourceHeaders);
        if (!full && !header_has_up_ && lines == header_inline_lines_ &&
            !(changed & (PreparedState::HeaderBindings | PreparedState::PrimaryHeader | header_mask_))) {
            if (verify) VerifyDrawHeaders(s, lines);
            return;
        }
        header_batch_ = cur_->id;
        header_inline_lines_ = lines;
        header_has_up_ = false;
        header_mask_ = 0;
        auto capture = [&](uint32_t h, Recent& recent, const StreamPrefix* prefix = nullptr) {
            if (!h) { recent = {}; return; }
            const uint32_t bit = PreparedState::HeaderWrite(h);
            header_mask_ |= bit;
            if (full || (changed & bit) || recent.key != h || recent.entry->batch != cur_->id)
                SendHeader(h, recent, prefix);
            else if (verify) VerifyPreparedHeader(h);
        };
        // Rebinding slot zero cannot bring a secondary slot into use.
        // Multiple textures are common even on single-stream meshes.
        if (full || (changed & PreparedState::HeaderBindings)) {
            static constexpr std::array<State::Stream, 15> empty_streams{};
            static_assert(empty_streams.size() + 1 == std::tuple_size_v<decltype(s.streams)>);
            const bool primary_textures = !(s.textures[1] | s.textures[2] | s.textures[3] |
                                            s.palettes[1] | s.palettes[2] | s.palettes[3]);
            const bool primary_stream = SameRecord<sizeof empty_streams>(s.streams.data() + 1, empty_streams.data());
            if (primary_textures && !primary_textures_only_) {
                std::fill(std::begin(texture_headers_) + 1, std::end(texture_headers_), Recent{});
                std::fill(std::begin(palette_headers_) + 1, std::end(palette_headers_), Recent{});
            }
            if (primary_stream && !primary_stream_only_)
                std::fill(std::begin(stream_headers_) + 1, std::end(stream_headers_), Recent{});
            primary_textures_only_ = primary_textures;
            primary_stream_only_ = primary_stream;
        }
        const size_t texture_count = primary_textures_only_ ? 1 : s.textures.size();
        const size_t stream_count = primary_stream_only_ ? 1 : s.streams.size();
        for (size_t i = 0; i < texture_count; ++i) {
            capture(s.textures[i], texture_headers_[i]);
            capture(s.palettes[i], palette_headers_[i]);
        }
        for (size_t i = 0; i < stream_count; ++i) {
            const auto& stream = s.streams[i];
            if (!stream.vb) {
                stream_headers_[i] = {};
                continue;
            }
            StreamPrefix prefix;
            const void* page = kernel::ReadPage(stream.vb, sizeof prefix);
            if (page) std::memcpy(&prefix, page, sizeof prefix);
            else prefix.common = kernel::R32(stream.vb);
            if (prefix.common & 0x80000000u) {
                stream_headers_[i] = {};
                // The line command owns this draw's endpoints, even on the direct append path.
                if (lines && !i) continue;
                header_has_up_ = true;
                SendUpHeader(stream.vb, vertices * stream.stride);
            } else capture(stream.vb, stream_headers_[i], page ? &prefix : nullptr);
        }
        capture(s.rt.header, target_headers_[0]);
        capture(s.zs.header, target_headers_[1]);
        FlushHeaders();
        if (verify && primary_textures_only_) {
            for (size_t i = 1; i < s.textures.size(); ++i)
                if (s.textures[i] || s.palettes[i]) ngb_stop("unrecorded secondary texture or palette", uint32_t(i));
        }
        if (verify && primary_stream_only_) {
            for (size_t i = 1; i < s.streams.size(); ++i)
                if (s.streams[i].vb) ngb_stop("unrecorded secondary stream", uint32_t(i));
        }
    }

#endif

    // the game's side of the call, when it changed
    void SendPeek(const State& s) {
        Peek p;
        std::memset(&p, 0, sizeof p);
        inner_->CapturePeek(s, p);
        if (peek_sent_ && !std::memcmp(&p, &sent_peek_, sizeof p)) return;
        peek_sent_ = true;
        sent_peek_ = p;
        Cmd c{Op::Peek};
        c.data = Put(&p, sizeof p);
        cur_->cmds.push_back(c);
    }

    // a field of the state as the renderer has it, when it differs from what was sent
    void WriteDelta(uint8_t* sent, size_t off, const uint8_t* now, size_t bytes) {
        const uint32_t head[] = {uint32_t(off), uint32_t(bytes)};
        size_t at = cur_->bytes.size();
        cur_->bytes.resize(at + sizeof(head) + bytes);
        std::memcpy(cur_->bytes.data() + at, head, sizeof(head));
        auto* payload = cur_->bytes.data() + at + sizeof(head);
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
        // Most deltas are one line. Feed the recorder and batch from the
        // same loads, even when the batch payload isn't vector aligned.
        if (bytes == 128) {
            auto low = vld1q_u8_x4(now + off);
            auto high = vld1q_u8_x4(now + off + 64);
            vst1q_u8_x4(sent + off, low);
            vst1q_u8_x4(sent + off + 64, high);
            vst1q_u8_x4(payload, low);
            vst1q_u8_x4(payload + 64, high);
            return;
        }
        if (bytes == 64) {
            auto line = vld1q_u8_x4(now + off);
            vst1q_u8_x4(sent + off, line);
            vst1q_u8_x4(payload, line);
            return;
        }
        if (bytes == 32) {
            auto pair = vld1q_u8_x2(now + off);
            vst1q_u8_x2(sent + off, pair);
            vst1q_u8_x2(payload, pair);
            return;
        }
        if (bytes == 16) {
            auto v = vld1q_u8(now + off);
            vst1q_u8(sent + off, v);
            vst1q_u8(payload, v);
            return;
        }
#endif
        std::memcpy(sent + off, now + off, bytes);
        std::memcpy(payload, now + off, bytes);
    }

#if defined(NGB_DIRECT3D) && defined(__aarch64__)
    void EmitGroups(uint8_t* sent, const uint8_t* now, size_t off, unsigned mask, size_t group) {
        while (mask) {
            unsigned first = __builtin_ctz(mask);
            unsigned last = first + __builtin_ctz(~(mask >> first));
            size_t begin = first * kPiece;
            WriteDelta(sent, off + begin, now, std::min(group, last * kPiece) - begin);
            mask &= ~((1u << last) - 1);
        }
    }
#endif

    void SendRange(uint8_t* sent, const uint8_t* now, Range range) {
        size_t off = range.off, end = off + range.len;
        while (off < end) {
            size_t group = std::min(end - off, 4 * kPiece);
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
            static_assert(kPiece == 64);
            if (group >= kPiece) {
                unsigned mask = ChangedLines(sent + off, now + off, group);
                EmitGroups(sent, now, off, mask, group);
                off += group;
                continue;
            }
#endif
            if (group > kPiece && EqualBytes(sent + off, now + off, group)) {
                off += group;
                continue;
            }
            size_t limit = off + group, first = off;
            while (off < limit) {
                size_t n = std::min(limit - off, kPiece);
                if (EqualBytes(sent + off, now + off, n)) {
                    if (first < off) WriteDelta(sent, first, now, off - first);
                    first = off + n;
                }
                off += n;
            }
            if (first < off) WriteDelta(sent, first, now, off - first);
        }
    }

#ifdef NGB_DIRECT3D
    // Give comparisons of fixed state fields a constant size. For two
    // pieces there are just three possible nonempty runs. Preserve the
    // same offsets and lengths as the general recorder, including tails.
    template<size_t Bytes>
    void SendSizedRange(uint8_t* sent, const uint8_t* now, size_t off) {
        if constexpr (Bytes <= kPiece) {
            if (!EqualBytes(sent + off, now + off, Bytes)) WriteDelta(sent, off, now, Bytes);
#if defined(__aarch64__)
        } else if constexpr (Bytes <= 2 * kPiece) {
            constexpr size_t tail = Bytes - kPiece;
            const bool first = !EqualBytes(sent + off, now + off, kPiece);
            const bool second = !EqualBytes(sent + off + kPiece, now + off + kPiece, tail);
            if (first) WriteDelta(sent, off, now, second ? Bytes : kPiece);
            else if (second) WriteDelta(sent, off + kPiece, now, tail);
        } else if constexpr (Bytes <= 4 * kPiece) {
            unsigned mask = ChangedLines(sent + off, now + off, Bytes);
            EmitGroups(sent, now, off, mask, Bytes);
#endif
        } else {
            SendRange(sent, now, {off, Bytes});
        }
    }

    template<size_t I>
    void SendFixedRange(uint8_t* sent, const uint8_t* now, uint32_t changed) {
        constexpr Range r = kStateRanges[I];
        if (changed & (1u << I)) SendSizedRange<r.len>(sent, now, r.off);
    }

    void VerifyFixedRanges(const uint8_t* sent, const uint8_t* now, uint32_t changed) const {
        const auto ranges = PreparedState::FullRanges(changed);
        for (size_t i = 0; i < kStateRanges.size(); ++i) {
            const auto& r = kStateRanges[i];
            if (ranges & (1u << i)) continue;
            if ((changed & PreparedState::InstanceValues) && (i == 6 || i == 11)) {
                const auto field = i == 6 ? kInstanceFactor : kInstanceWorld;
                const size_t end = field.off + field.len;
                if (!std::memcmp(sent + r.off, now + r.off, field.off - r.off) &&
                    !std::memcmp(sent + end, now + end, r.off + r.len - end)) continue;
            }
            const size_t prefix = (i == 19 && (changed & PreparedState::PrimaryTexture)) ? sizeof(uint32_t) :
                                  (i == 20 && (changed & PreparedState::PrimaryStream)) ? sizeof(State::Stream) : 0;
            if (std::memcmp(sent + r.off + prefix, now + r.off + prefix, r.len - prefix))
                ngb_stop("native mesh recorder missed state change", uint32_t(i));
        }
    }
    template<size_t Offset, size_t Bytes>
    void SendInstanceField(uint8_t* sent, const uint8_t* now) {
        if (std::memcmp(sent + Offset, now + Offset, Bytes))
            WriteDelta(sent, Offset, now, Bytes);
    }
    template<size_t... I>
    void SendFixedRanges(uint8_t* sent, const uint8_t* now, std::index_sequence<I...>, uint32_t changed) {
        (SendFixedRange<I>(sent, now, changed), ...);
    }
#endif

    // Record changed state in 64-byte pieces and the live resources named by this call.
    // vertices: how many a non-indexed draw reads (a DrawVerticesUP's to copy)
    void SendState(const State& s, uint32_t vertices, PreparedState changes = {0, ~0u},
                   DrawState kind = DrawState::Scene, bool captured_inputs = false) {
        auto& record = recorded_[size_t(kind)];
        auto* sent = reinterpret_cast<uint8_t*>(&record.value);
        const uint8_t* now = reinterpret_cast<const uint8_t*>(&s);
#ifdef NGB_DIRECT3D
        uint32_t changed = ~0u;
        const bool consecutive = changes.revision && fixed_source_ == &s && changes.revision == fixed_revision_ + 1;
        if (consecutive)
            changed = changes.changed;
        fixed_source_ = changes.revision ? &s : nullptr;
        fixed_revision_ = changes.revision;
        // Producer revisions describe successive game draws. Remember their
        // union until each state is used again. Resource lifetimes and Peek
        // follow the global stream, including changes made by other kinds.
        for (auto& pending : pending_changes_) pending |= changed;
        const uint32_t fixed_changes = std::exchange(pending_changes_[size_t(kind)], 0u);
        static const bool verify = ngb_diagnostic_env("NGB_NATIVE_MESH_VERIFY") != nullptr;
        if (verify) VerifyFixedRanges(sent, now, fixed_changes);
        if (!captured_inputs) SendDrawHeaders(s, vertices, kind, changed, verify);
#else
        for (size_t i = 0; i < s.textures.size(); ++i) {
            SendHeader(s.textures[i]);
            SendHeader(s.palettes[i]);
        }
        for (const auto& stream : s.streams) {
            if (!stream.vb) continue;
            if (kernel::R32(stream.vb) & 0x80000000u) SendUpHeader(stream.vb, vertices * stream.stride);
            else SendHeader(stream.vb);
        }
        SendHeader(s.rt.header);
        SendHeader(s.zs.header);
        FlushHeaders();
#endif
        if (!captured_inputs) SendPeek(s);
        Cmd c{Op::State};
        c.state = kind;
        size_t first = cur_->bytes.size();
#ifdef NGB_DIRECT3D
        const uint32_t ranges = PreparedState::FullRanges(fixed_changes);
        if (ranges & ((1u << kStateRanges.size()) - 1))
            SendFixedRanges(sent, now, std::make_index_sequence<kStateRanges.size()>{}, ranges);
        // A full bank write by any intervening draw takes precedence. Strip
        // commands already carry both bindings and update their own mirror.
        if (kind != DrawState::Particles) c.CaptureBindings(record.value, s, fixed_changes);
        if ((fixed_changes & PreparedState::InstanceValues) && kind != DrawState::Particles) {
            if (!(fixed_changes & PreparedState::RenderStates))
                SendInstanceField<kInstanceFactor.off, kInstanceFactor.len>(sent, now);
            if (!(fixed_changes & PreparedState::WorldMatrices))
                SendInstanceField<kInstanceWorld.off, kInstanceWorld.len>(sent, now);
        }
#else
        for (const Range& r : kStateRanges) SendRange(sent, now, r);
#endif
#ifdef NGB_DIRECT3D
        const size_t constant_offset = At(s, &s.vsc);
        if (!s.constants_revision || &s != record.constants_source ||
            (s.constants_revision != record.constants_revision && s.constants_revision - record.constants_revision != 1)) {
            SendRange(sent, now, {constant_offset, sizeof(s.vsc)});
        } else if (s.constants_revision != record.constants_revision) {
            // The producer already compared these blocks against the previous draw.
            uint32_t mask = s.changed_constant_blocks;
            while (mask) {
                unsigned first = __builtin_ctz(mask);
                unsigned count = __builtin_ctz(~(mask >> first));
                WriteDelta(sent, constant_offset + first * State::constant_block_bytes, now,
                           count * State::constant_block_bytes);
                mask &= ~(((1u << count) - 1) << first);
            }
        }
        record.constants_source = &s;
        record.constants_revision = s.constants_revision;
        if (!s.lights_revision || &s != record.light_source || s.lights_revision != record.value.lights_revision) {
            // A different command kind has its own recording. Its previous
            // light values may predate the producer's latest set of writes.
            size_t bytes = sizeof(s.lights);
            if (consecutive && last_state_ == kind && &s == record.light_source &&
                s.lights_revision && record.value.lights_revision &&
                changes.light_end && changes.light_end < s.lights.size())
                bytes = changes.light_end * sizeof(s.lights[0]);
            SendRange(sent, now, {At(s, &s.lights), bytes});
            if (verify && record.value.lights != s.lights)
                ngb_stop("native mesh recorder missed light change", changes.light_end);
            record.value.lights_revision = s.lights_revision;
            record.light_source = &s;
        }
#endif
        last_state_ = kind;
        if (s.vs.get() != record.value.vs.get()) {
            record.value.vs = s.vs;
            c.vs = int32_t(cur_->vs.size());
            cur_->vs.push_back(s.vs);
        }
        if (s.ps.get() != record.value.ps.get()) {
            record.value.ps = s.ps;
            c.ps = int32_t(cur_->ps.size());
            cur_->ps.push_back(s.ps);
        }
        if (cur_->bytes.size() == first && !c.bindings && c.vs < 0 && c.ps < 0) return;
        c.data = uint32_t(first);
        c.size = uint32_t(cur_->bytes.size() - first);
        cur_->cmds.push_back(c);
    }

    // the batch handed over (cap_ held): drawn at once, or queued for the render thread with the title's DMA_PUT
    // as it is now -- every call whose push buffer commands are before it is in this batch or an earlier one (a call
    // is recorded before its Direct3D code writes them)
    uint64_t Submit() {
        uint64_t id = cur_->id;
        if (cur_->Empty() && thread_) return id - 1;
        if (!thread_) {
            const auto* was = g_header_view;
            g_header_view = &headers_;
            ExecuteBatch(*cur_);
            g_header_view = was;
            Recycle(cur_);
            cur_ = NewBatch();
            return id;
        }
        cur_->put = nv2a_pfifo_put();
        if (g_pace_on) cur_->handed_us = PaceNowUs();
        submitted_ = id;
        {
            std::lock_guard lock(m_);
            queue_.push_back(cur_);
        }
        cv_.notify_one();
        cur_ = NewBatch();
        return id;
    }

    // Nothing the title waits on held back (cap_ held): what it has recorded handed over; with nothing recorded or
    // still to draw, the push buffer read as far as the title has put -- every call is recorded before its Direct3D
    // code writes its commands, so whatever is there now belongs to calls already drawn, or to none.
    void Release() {
        if (!cur_->Empty()) {
            Submit();
        } else if (done_.load() >= submitted_) {
            Gate(1, nv2a_pfifo_put());
        }
    }

    // the title waits for a batch drawn (recording), holding no lock (FrameWait). It keeps the virtual CPU
    // (platform/vcpu.h) meanwhile, as before 0.9.40: giving it to the title's other threads (NGB_D3D_WAIT_RELEASE=1,
    // tried for the sound skipping with the drawing behind, #126) made play stutter and answer late, the title
    // waiting for the CPU back every frame. A wait that goes on for kStallLogSeconds is logged, then every so
    // often: a frozen game's log says which frame the render thread is held on.
    void Wait(uint64_t id, bool hand_over = true, bool frame_reads = false) {
        auto progress = [&] { return frame_reads ? present_consumed_.load(std::memory_order_acquire) : done_.load(); };
        if (!id || progress() >= id) return;
        if (hand_over && id > submitted_.load()) {   // the batch being recorded: handed over
            std::lock_guard lock(cap_);
            id = Submit();
        }
#if XBOX_HAS_VCPU
        static const bool release = std::getenv("NGB_D3D_WAIT_RELEASE") && *std::getenv("NGB_D3D_WAIT_RELEASE") == '1';
        if (release) vcpu_block_begin();
#endif
#ifdef NGB_DIRECT3D
        ngb_direct_render_event(false, true);
#endif
        {
            std::unique_lock lock(m_);
            auto ready = [&] { return progress() >= id || exited_; };
#ifdef NGB_FAULT_ONLY
            // Both progress counters and thread exit are published under
            // this mutex and notify waiters. Only the stall reporter needs a periodic wakeup.
            done_cv_.wait(lock, ready);
#else
            auto since = std::chrono::steady_clock::now();
            int logged = 0;
            while (!done_cv_.wait_for(lock, std::chrono::seconds(1), ready)) {
                int s = int(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - since).count());
                if (s >= kStallLogSeconds * (logged + 1)) {
                    logged++;
                    std::fprintf(stderr, "[D3D] frame %llu not drawn after %d s: the render thread is held up (drawn %llu)\n",
                                 (unsigned long long)id, s, (unsigned long long)done_.load());
                }
            }
#endif
#ifdef NGB_DIRECT3D
            lock.unlock();
            ngb_direct_render_event(false, false);
            CheckError();
#endif
        }
#if XBOX_HAS_VCPU
        if (release) vcpu_block_end();
#endif
    }

    void Recycle(Batch* b) {
#ifdef NGB_DIRECT3D
        b->index_snapshots.clear();
        b->billboards.clear();
        b->strips.clear();
        b->particle_indices.fill({});
#endif
        b->headers.clear();
        b->header_groups.clear();
        b->cmds.clear();
        b->bytes.clear();
        b->vs.clear();
        b->ps.clear();
        b->quick.clear();
        std::lock_guard lock(m_);
        if (free_.size() >= kFreeBatches) {   // a backlog's worth kept, not the peak's for good
            delete b;
            return;
        }
        free_.push_back(b);
    }

    void Run() {
#ifdef NGB_TEXTURE_PRELOAD
        unsigned empty_periods=0;
#endif
        g_header_view = &headers_;
#ifdef NGB_DIRECT3D
        ngb_direct_render_core();
#endif
        for (;;) {
            Batch* b = nullptr;
            {
                std::unique_lock lock(m_);
                if (!cv_.wait_for(lock, kIdleTake, [&] { return stop_ || !queue_.empty(); })) {
                    // nothing handed over for a while: what the title has recorded may be what it waits on
                    lock.unlock();
                    if (g_pace_on) g_pace.idle++;
                    if (cap_.try_lock()) {
                        if (g_pace_on && !cur_->Empty()) g_pace.idle_submit++;
#ifdef NGB_TEXTURE_PRELOAD
                        bool empty=cur_->Empty();
#endif
                        Release();
                        cap_.unlock();
#ifdef NGB_TEXTURE_PRELOAD
                        // Give batched draws priority. Only prepare after sustained inactivity.
                        if(empty && ++empty_periods>=8){empty_periods=0;ngb_texture_load_idle(inner_.get());}
                        if(!empty)empty_periods=0;
#endif
                    } else if (g_pace_on) {
                        g_pace.idle_busy++;
                    }
                    continue;
                }
                if (queue_.empty()) break;
#ifdef NGB_TEXTURE_PRELOAD
                empty_periods=0;
#endif
                b = queue_.front();
                queue_.pop_front();
            }
            uint64_t t0 = g_pace_on ? PaceNowUs() : 0;
#ifdef NGB_DIRECT3D
            ngb_direct_render_event(true, true);
            try {
                ExecuteBatch(*b);
            } catch (const DirectRenderError& error) {
                ngb_direct_render_event(true, false);
                Recycle(b);
                std::lock_guard lock(m_);
                failure_ = error;
                failed_.store(true, std::memory_order_release);
                break;
            }
            ngb_direct_render_event(true, false);
#else
            ExecuteBatch(*b);
#endif
            if (g_pace_on) {
                uint64_t t1 = PaceNowUs(), lat = b->handed_us ? t1 - b->handed_us : 0;
                g_pace.batches++;
                g_pace.exec_us += t1 - t0;
                g_pace.lat_us += lat;
                if (lat > g_pace.lat_max) g_pace.lat_max = lat;
                static uint64_t last = t1;
                if (t1 - last >= 2000000) {
                    last = t1;
                    uint32_t n = g_pace.batches.exchange(0);
                    std::fprintf(stderr, "[PACE] render: %u batches, drawing %.0f ms, handed over to drawn avg %.2f max "
                                 "%.2f ms; title waits %u (lock busy %u, handed %u, gate %u); idle takes %u (lock busy "
                                 "%u, handed %u)\n", n, g_pace.exec_us.exchange(0) / 1000.0,
                                 n ? g_pace.lat_us.exchange(0) / 1000.0 / n : 0, g_pace.lat_max.exchange(0) / 1000.0,
                                 g_pace.hook.exchange(0), g_pace.hook_busy.exchange(0), g_pace.hook_submit.exchange(0),
                                 g_pace.hook_gate.exchange(0), g_pace.idle.exchange(0), g_pace.idle_busy.exchange(0),
                                 g_pace.idle_submit.exchange(0));
                }
            }
            uint64_t id = b->id;
            uint32_t put = b->put;
            Recycle(b);
            Gate(1, put);   // the GPU emulation reads as far as has been drawn
            {
                std::lock_guard lock(m_);
                done_.store(id);
            }
            done_cv_.notify_all();
        }
#if defined(NGB_DIRECT3D) && defined(__SWITCH__)
        ngb_direct_forget_worker();
#endif
        std::lock_guard lock(m_);
        exited_ = true;
        done_cv_.notify_all();
    }

    void ExecuteBatch(Batch& b) {
        size_t command = 0, header = 0;
        for (const auto& group : b.header_groups) {
            while (command < group.before_command) Execute(b, b.cmds[command++]);
            while (header < group.header_end) {
                const HeaderSend& h = b.headers[header++];
                HeaderCopy& to = headers_[h.addr];
                std::memcpy(to.w, h.w, sizeof to.w);
                to.host = h.data >= 0 ? b.bytes.data() + h.data : nullptr;
                if (to.host) hosted_.push_back(h.addr);
            }
        }
        while (command < b.cmds.size()) Execute(b, b.cmds[command++]);
        for (uint32_t a : hosted_) headers_[a].host = nullptr;   // (its bytes go with the batch)
        hosted_.clear();
    }

    void Execute(Batch& b, const Cmd& c) {
        const uint8_t* data = b.bytes.data() + c.data;
        State& state = replay_[size_t(c.state)];
        switch (c.op) {
            case Op::State: {
#ifdef NGB_DIRECT3D
                c.ApplyBindings(state);
#endif
                uint8_t* s = reinterpret_cast<uint8_t*>(&state);
                for (const uint8_t* p = data; p < data + c.size;) {
                    uint32_t head[2];
                    std::memcpy(head, p, 8);
                    std::memcpy(s + head[0], p + 8, head[1]);
                    p += 8 + head[1];
                }
                if (c.vs >= 0) state.vs = b.vs[size_t(c.vs)];
                if (c.ps >= 0) state.ps = b.ps[size_t(c.ps)];
                break;
            }
            case Op::Peek: {
                Peek p;
                std::memcpy(&p, data, sizeof p);
                inner_->UsePeek(p);
                break;
            }
            case Op::Billboards:
#ifdef NGB_DIRECT3D
            {
                size_t single_texture_left = 0;
                for (auto runs = std::span(b.strips).subspan(c.a, c.c); !runs.empty();) {
                    // Packing a pair saves only one draw and copies both vertex streams.
                    constexpr unsigned min_runs = 3;
                    size_t individual = 1;
                    if (runs.size() >= min_runs && state.vs_handle == 0x142 && runs.front().indices.quad) {
                        const auto& strip = runs.front();
                        std::array<ParticleQuadRun, kBillboardsPerDraw> group;
                        std::array<uint32_t, 4> textures{};
                        unsigned n = 0, count = 0, used = 0;
                        for (const auto& r : runs.first(single_texture_left ? single_texture_left : runs.size())) {
                            if (!r.indices.quad || r.stream.stride != 24 || !r.texture ||
                                count + r.count > kBillboardsPerDraw || (single_texture_left && r.texture != strip.texture)) break;
                            unsigned slot = 0;
                            while (slot < used && textures[slot] != r.texture) ++slot;
                            if (slot == used) {
                                if (used == textures.size()) break;
                                textures[used++] = r.texture;
                            }
                            group[n++] = {r.stream, r.texture, r.count, slot, quad_topologies[r.indices.quad-1].indices};
                            count += r.count;
                        }
                        // A texture switch in the fragment shader has a cost on every covered sample.
                        // Short runs keep stage zero's ordinary shader, including across different meshes.
                        if (n >= min_runs && (used == 1 || n >= 4 * used) && inner_->DrawParticleQuads(state, std::span(group).first(n),
                                std::span(b.billboards).subspan(strip.first, count))) {
                            if (single_texture_left) single_texture_left -= n;
                            runs = runs.subspan(n);
                            continue;
                        }
                        if (used > 1) {
                            // Process this rejected range once in contiguous, single-image groups.
                            single_texture_left = n;
                            continue;
                        }
                        // A homogeneous range shares the texture and all required state.
                        // If rejected, use its original draws without rescanning its suffixes.
                        if (n) individual = n;
                    }
                    if (single_texture_left) single_texture_left -= individual;
                    for (const auto& strip : runs.first(individual)) {
                        state.streams[0] = strip.stream;
                        state.textures[0] = strip.texture;
                        const uint8_t* index_data;
                        if (strip.indices.retained) {
                            index_data = b.index_snapshots[strip.indices.retained - 1]->data();
                        } else if (strip.indices.quad) {
                            index_data = reinterpret_cast<const uint8_t*>(quad_topologies[strip.indices.quad - 1].indices.data());
                        } else {
                            index_data = b.bytes.data() + strip.indices.offset;
                        }
                        std::span<const uint8_t> indices(index_data, strip.indices.count * sizeof(uint16_t));
                        auto particles = std::span(b.billboards).subspan(strip.first, strip.count);
                        if (strip.count == 1) {
                            particles.front().Apply(state);
                            inner_->Draw(state, 6, 0, strip.indices.count, indices.data(), &strip.indices.bounds);
                        } else {
                            inner_->DrawBillboards(state, indices, strip.indices.bounds, particles);
                        }
                    }
                    runs = runs.subspan(individual);
                }
            }
#endif
                break;
            case Op::Draw:
#ifdef NGB_DIRECT3D
                if (c.d == 2) {
                    inner_->DrawSnapshot(state, c.a, c.b, b.index_snapshots[c.size], {}, c.effect);
                    break;
                }
                if (c.d == 3) {
                    inner_->DrawSnapshot(state, c.a, c.b, PlaybackIndices(c.size, data, c.c), {}, c.effect);
                    break;
                }
#endif
                inner_->Draw(state, c.a, c.b, c.c, c.d ? data : nullptr, nullptr, c.effect);
                break;
            case Op::Lines:
#ifdef NGB_DIRECT3D
            {
                auto& header = headers_[state.streams[0].vb];
                auto saved = header;
                header = {{0x80000001u, c.b, 0, 0, 0}, data};
                inner_->Draw(state, c.c == 2 ? c.a : 2, 0, c.c, nullptr, nullptr, c.effect);
                header = saved;
            }
#endif
                break;
            case Op::Clear: inner_->Clear(state, c.a, c.size ? data : nullptr, c.b, c.c, c.f, c.d); break;
            case Op::Copy:
                inner_->Copy(c.s1, c.s2, c.a, c.b ? b.bytes.data() + c.b - 1 : nullptr,
                             c.c ? b.bytes.data() + c.c - 1 : nullptr);
                break;
            case Op::Present:
                inner_->UseQuick(b.quick[size_t(c.quick)]);
                if (OverlapPresent()) {
                    struct Ready { Recorded* owner; uint64_t id; } ready{this, b.id};
                    inner_->Present(c.s1, [](void* context) {
                        auto& r = *static_cast<Ready*>(context);
                        {
                            std::lock_guard lock(r.owner->m_);
                            r.owner->present_consumed_.store(r.id, std::memory_order_release);
                        }
                        r.owner->done_cv_.notify_all();
                    }, &ready);
                } else inner_->Present(c.s1);
                break;
            case Op::Flush: inner_->Flush(); break;
            case Op::Gamma: inner_->SetGamma(data); break;
            case Op::VisBegin: inner_->VisibilityBegin(); break;
            case Op::VisEnd: inner_->VisibilityEnd(c.a); break;
            case Op::Sync: inner_->Sync(c.a, c.b); break;
        }
    }

#ifdef NGB_DIRECT3D
    std::atomic<bool> failed_{};
    DirectRenderError failure_{};
#endif
    std::unique_ptr<Backend> inner_;
#if defined(NGB_DIRECT3D) && defined(__SWITCH__)
    pthread_t native_thread_{};
#endif
    bool thread_;

    // the title's side (cap_: a call being recorded; the render thread takes the batch under it too)
    std::recursive_mutex cap_;
    Batch* cur_ = nullptr;
    std::thread::id render_;
#ifdef NGB_DIRECT3D
    const State* fixed_source_ = nullptr;
    uint64_t fixed_revision_ = 0;
    unsigned same_state_pairs_ = 0, list_pairs_ = 0, merged_strips_ = 0;
    // Two recurring meshes can share a set without evicting each other.
    // The total number of retained snapshots stays bounded at 2,048.
    static constexpr size_t kIndexSets = 1024;
    struct IndexPosition { uint64_t snapshot, batch; uint32_t position; };
    IndexPosition index_positions_[kIndexSets]{};
    IndexSlot index_slots_[kIndexSets][2]{};
    alignas(64) std::shared_ptr<const IndexSnapshot> worker_indices_[2048]{};
    uint8_t index_victim_[kIndexSets]{};
    unsigned index_hits_ = 0;
    bool recording_visibility_ = false;
    std::array<uint32_t, kDrawStates> pending_changes_{};
#endif
    struct RecordingState {
        State value;   // the state as the renderer will have it
#ifdef NGB_DIRECT3D
        const State* constants_source = nullptr;
        uint64_t constants_revision = 0;
        const State* light_source = nullptr;
#endif
    };
    std::array<RecordingState, kDrawStates> recorded_;
    DrawState last_state_ = DrawState::Scene;
    std::unordered_map<uint32_t, SentHeader> sent_headers_;
#ifdef NGB_DIRECT3D
    uint64_t header_batch_ = 0;
    uint32_t header_mask_ = 0;
    bool header_has_up_ = false, header_inline_lines_ = false;
#endif
    std::unordered_map<uint32_t, uint64_t> data_batches_;
    Peek sent_peek_;
    bool peek_sent_ = false;
    uint64_t next_id_ = 0, last_present_ = 0, frame_wait_ = 0;
    std::atomic<uint64_t> submitted_{0};   // the last batch handed over

    // the renderer's side
    std::array<State, kDrawStates> replay_;
    std::unordered_map<uint32_t, HeaderCopy> headers_;
    std::vector<uint32_t> hosted_;   // headers whose data is in the batch being drawn: let go with it

    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    std::deque<Batch*> queue_;
    std::vector<Batch*> free_;
    std::atomic<uint64_t> done_{0};
    std::atomic<uint64_t> present_consumed_{0};
    bool stop_ = false, exited_ = false;
};

}  // namespace

#ifdef NGB_DIRECT3D
extern "C" void ngb_direct_check_render_error(void) {
    if (Recorded* r = g_recorded.load()) r->CheckError();
}
extern "C" void ngb_direct_finish_put(void) {
    if (Recorded* r = g_recorded.load()) r->Drain();
}
#endif

std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner) {
    const char* e = std::getenv("NGB_D3D_THREAD");
    bool thread = !(e && !std::strcmp(e, "capture"));
    return std::make_unique<Recorded>(std::move(inner), thread);
}

}  // namespace gpu
