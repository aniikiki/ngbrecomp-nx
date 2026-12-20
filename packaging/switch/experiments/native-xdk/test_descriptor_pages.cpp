// A CPU read of an ordinary physical alias is safe to borrow directly.
// A target, protected page, retired mapping or multi-page span uses the
// runtime accessor, where synchronization and allocation checks take place.
#include "kernel/kernel.h"
#include "gpu/backend.h"
#include <cstdio>
#include <algorithm>
#include <cassert>
#include <type_traits>
#include <vector>

extern "C" {
unsigned char* ngb_direct_pages[16384]{};
unsigned char* ngb_fast_ram{};
unsigned char** ngb_guest_banks[64]{};
unsigned char ngb_target_pages[32768]{};
unsigned char ngb_vertex_dirty[32768]{}, ngb_texture_dirty[32768]{};
int ngb_scene_active;
}
static unsigned char* pages[16384]{};
alignas(4) static unsigned char mapped[4096], slow[8192];
static unsigned calls;

extern "C" uintptr_t ngb_guest_pointer(uint32_t, size_t) {
    ++calls;
    return reinterpret_cast<uintptr_t>(slow);
}

#include "submission_reads.inc"
extern "C" { uint16_t ngb_fast_page_bytes[1u << 20]{}; }

static void test_submission_reads() {
    static unsigned char linear[0x90000];
    constexpr uint32_t phys=0x82000;
    constexpr uint32_t high=phys | 0x80000000u;
    unsigned char* original=ngb_fast_ram;
    auto original_bank=ngb_guest_banks[32];
    auto old_slot=pages[phys>>12];
    auto old_direct=ngb_direct_pages[phys>>12];
    unsigned char target=ngb_target_pages[phys>>12];
    auto before=calls;
    ngb_guest_banks[32]=pages;
    ngb_fast_ram=linear;
    for(unsigned mode=0;mode<5;++mode) {
        bool alias=mode==0 || mode==2;
        pages[phys>>12]=alias?linear+phys:mode==1?mapped:nullptr;
        ngb_target_pages[phys>>12]=mode==2;
        ngb_direct_pages[phys>>12]=mode==4?nullptr:linear+phys;
        ngb_fast_page_bytes[phys>>12]=mode==4?0:4096;
        ngb_fast_page_bytes[high>>12]=alias?4096:0;
        for(unsigned va : {phys,high}) for(unsigned i=0;i<4096;++i)
        for(size_t width : {size_t(1),size_t(4),size_t(12),size_t(36),size_t(64),size_t(4096),size_t(4097)}) {
            auto start=calls;
            const auto* expected=kernel::ReadPtr(va+i,width);
            unsigned n=calls-start;
            const auto* got=submission::ReadPtr(va+i,width);
            assert(got==expected && calls-start==2*n);
            if(width==4)assert(submission::R32(va+i)==kernel::R32(va+i));
        }
    }
    ngb_guest_banks[32]=original_bank;
    pages[phys>>12]=old_slot;
    ngb_direct_pages[phys>>12]=old_direct;
    ngb_target_pages[phys>>12]=target;
    ngb_fast_page_bytes[phys>>12]=ngb_fast_page_bytes[high>>12]=0;
    ngb_fast_ram=original;
    calls=before;
}

static void equality() {
#if defined(__aarch64__)
    for (size_t n = 64; n <= 256; ++n) {
        std::vector<uint8_t> a(n + 1, 0x4f), b(n + 5, 0x4f);
        for (unsigned mask = 0; mask < 16; ++mask) {
            unsigned expected = 0;
            std::memset(b.data(), 0x4f, b.size());
            for (size_t i = 0; i < n; ++i) {
                unsigned bit = 1u << (i / 64);
                if (mask & bit) {
                    b[i + 5] ^= 1;
                    expected |= bit;
                }
                assert(gpu::ChangedLines(a.data() + 1, b.data() + 5, n) == expected);
            }
        }
    }
#endif
    for (size_t bytes : {0, 1, 7, 63, 64, 65, 127, 128, 129, 320, 4097}) {
        std::vector<uint8_t> first(bytes + 3, 0x39), second(bytes + 7, 0x39);
        auto* a = first.data() + 3;
        auto* b = second.data() + 7;
        assert(gpu::EqualBytes(a, b, bytes));
        for (size_t i = 0; i < bytes; ++i) {
            b[i] ^= 0x80;
            assert(!gpu::EqualBytes(a, b, bytes));
            b[i] ^= 0x80;
        }
    }
}

namespace gpu {
#include "record_indices.inc"
struct IndexRecorder {
    struct Batch {
        uint64_t id = 1;
        std::vector<std::shared_ptr<const IndexSnapshot>> index_snapshots;
    } batch, *cur_ = &batch;
#include "capture_indices.inc"
};

static void check_index_reuse() {
    // Verify both ends of the promotion range, unaligned sources and the
    // tail of every vector width. Keep earlier batches alive on overwrites.
    IndexRecorder rec;
    unsigned captures = 0;
    uint32_t index = ~0u;
    for (unsigned count = 63; count <= 4097; ++count) {
        std::vector<uint8_t> data(2 * count + (count & 15), 0x34);
        auto* src = data.data() + (count & 15);
        auto capture = [&] { return rec.CaptureIndices(src, count, index); };
        assert(!capture());
        if (count < 64 || count > 4096) { assert(!capture()); continue; }
        assert(capture() && index == 0);
        const auto original = rec.batch.index_snapshots.at(index);
        assert(capture() && index == 0);
        for (size_t changed : {size_t(0), size_t(count / 3), 2 * size_t(count) - 1}) {
            src[changed] ^= 1;
            const auto next = rec.batch.index_snapshots.size();
            assert(capture() && index == next);
            const auto snapshot = rec.batch.index_snapshots.at(index);
            assert(snapshot != original && snapshot->count() == count);
            assert(!std::memcmp(snapshot->data(), src, 2 * count));
            assert(original->data()[changed] == 0x34);
            src[changed] ^= 1;
            assert(capture() && index == next + 1);
            assert(!std::memcmp(rec.batch.index_snapshots.back()->data(), src, 2 * count));
            assert(snapshot->data()[changed] == 0x35);
            ++captures;
        }
        const auto last = std::move(rec.batch.index_snapshots);
        rec.batch.index_snapshots.clear();
        ++rec.batch.id;
        assert(capture() && !index && rec.batch.index_snapshots.front() == last.back());
        rec.batch.index_snapshots.clear();
        ++rec.batch.id;
    }
    std::printf("%u index overwrites, %u matches\n", captures, rec.index_hits_);
}
}

namespace gpu {
struct DeltaRecorder {
    struct Range { size_t off, len; };
    static constexpr size_t kPiece = 64;
    struct Batch { std::vector<uint8_t> bytes; } batch;
    Batch* cur_ = &batch;
#include "state_delta.inc"
};

// Check the mirror and the exact bytes consumed by the worker. Start the
// command at varying alignments and include runs crossing a group boundary.
static void state_deltas() {
    DeltaRecorder recorder;
    auto& bytes = recorder.batch.bytes;
    for (size_t len = 0; len <= 512; ++len) {
        for (unsigned mask = 0; mask < 256; ++mask) {
            size_t off = 1 + mask % 64, prefix = (len + mask) % 64;
            std::vector<uint8_t> live(off + len), sent(live);
            bytes.assign(prefix, 0xa5);
            for (size_t j = 0; j < len; ++j)
                if (mask & (1u << (j / 64))) live[off + j] = uint8_t(1 + j % 255);
            recorder.SendRange(sent.data(), live.data(), {off, len});
            assert(sent == live);
            assert(bytes.size() >= prefix);
            assert(std::all_of(bytes.begin(), bytes.begin() + prefix, [](uint8_t b) { return b == 0xa5; }));
            size_t pos = prefix;
            for (size_t line = 0; line * 64 < len;) {
                if (!(mask & (1u << line))) { ++line; continue; }
                size_t start = line * 64;
                do { ++line; } while (line % 4 && line * 64 < len && (mask & (1u << line)));
                size_t n = std::min(len, line * 64) - start;
                uint32_t header[] = {uint32_t(off + start), uint32_t(n)};
                assert(pos + sizeof header + n <= bytes.size());
                assert(!std::memcmp(bytes.data() + pos, header, sizeof header));
                pos += sizeof header;
                assert(!std::memcmp(bytes.data() + pos, live.data() + off + start, n));
                pos += n;
            }
            assert(pos == bytes.size());
            // Fixed fields follow the same stream format. Include both
            // sides of every piece and group boundary as well as actual
            // render-state, material, texture, stream and matrix sizes.
            auto fixed = [&](auto size) {
                auto expected = bytes;
                std::fill(sent.begin(), sent.end(), 0);
                bytes.resize(prefix);
                recorder.SendSizedRange<decltype(size)::value>(sent.data(), live.data(), off);
                assert(sent == live && bytes == expected);
            };
#define CHECK_FIELD(n) case n: fixed(std::integral_constant<size_t, n>{}); break
            switch (len) {
                CHECK_FIELD(4);   CHECK_FIELD(16);  CHECK_FIELD(32);  CHECK_FIELD(63);
                CHECK_FIELD(64);  CHECK_FIELD(65);  CHECK_FIELD(68);  CHECK_FIELD(127);
                CHECK_FIELD(128); CHECK_FIELD(129); CHECK_FIELD(140); CHECK_FIELD(192);
                CHECK_FIELD(255); CHECK_FIELD(256); CHECK_FIELD(257); CHECK_FIELD(296);
                CHECK_FIELD(444);
            }
#undef CHECK_FIELD
        }
    }
}
}

static void binding_headers() {
    for (uint32_t address : {0x80003000u, 0x84003000u, 0x87fff000u}) {
        unsigned page = (address - 0x80000000u) >> 12;
        assert(page > 0 && page < sizeof ngb_target_pages / sizeof *ngb_target_pages);
        auto& bank = ngb_guest_banks[address >> 26];
        auto& slot = pages[page & 0x3fff];
        bank = pages;
        slot = mapped;
        ngb_scene_active = 0;
        assert(!kernel::WritableBindingHeader(address));
        ngb_scene_active = 1;
        ngb_target_pages[page] = 1;
        assert(!kernel::WritableBindingHeader(address));
        ngb_target_pages[page] = 0;
        slot = nullptr;
        assert(!kernel::WritableBindingHeader(address));
        slot = mapped;
        bank = nullptr;
        assert(!kernel::WritableBindingHeader(address));
        bank = pages;
        assert(!kernel::WritableBindingHeader(address + 1));
        assert(!kernel::WritableBindingHeader(address + 4088));
        assert(kernel::ReadPage(address + 4084, 12) == mapped + 4084);
        assert(!ngb_vertex_dirty[page] && !ngb_texture_dirty[page]);
        auto* header = kernel::WritableBindingHeader(address + 4084);
        assert(header == reinterpret_cast<uint32_t*>(mapped + 4084));
        assert(ngb_vertex_dirty[page] == 1 && ngb_texture_dirty[page] == 1);
        assert(!ngb_vertex_dirty[page - 1] && !ngb_texture_dirty[page - 1]);
        slot = nullptr;
        bank = nullptr;
    }
    ngb_scene_active = 0;
    ngb_direct_pages[1] = mapped;
    assert(kernel::WritableBindingHeader(4096) == reinterpret_cast<uint32_t*>(mapped));
    assert(!kernel::WritableBindingHeader(8192 - 8));
    assert(!kernel::WritableBindingHeader(0xffffffffu));
    assert(!kernel::WritableBindingHeader(0x88000000u));
    assert(!ngb_vertex_dirty[1] && !ngb_texture_dirty[1] && !calls);
    ngb_direct_pages[1] = nullptr;
}

template<unsigned N>
static void check() {
    for (unsigned d=0;d<16;d++) {
        std::vector<uint8_t> a(N+d),b(N+15-d);
        uint8_t *p=a.data()+d,*q=b.data()+15-d;
        for(unsigned i=0;i<N;i++)p[i]=q[i]=i*137;
        assert(gpu::SameRecord<N>(p,q));
        for(unsigned i=0;i<N;i++){
            q[i]^=uint8_t(1<<(i%8));assert(!gpu::SameRecord<N>(p,q));q[i]=p[i];
        }
        assert(gpu::SameRecord<N>(p,q));
    }
}
template<size_t... K>
static void check_fixed_records(std::index_sequence<K...>){
    (check<K+1>(),...);
    puts("130 sizes, 16 alignments, 136240 mismatches");
}

int main() {
    check_fixed_records(std::make_index_sequence<130>{});
    test_submission_reads();
    gpu::check_index_reuse();
    binding_headers();
    equality();
    gpu::state_deltas();
    constexpr uint32_t address = 0x84003000;
    ngb_guest_banks[address >> 26] = pages;
    pages[3] = mapped;
    assert(kernel::ReadPage(address + 4096 - 12, 12) == mapped + 4096 - 12);
    assert(!kernel::ReadPage(address + 4096 - 12, 20));
    assert(kernel::ReadPtr(address + 4092, 4) == mapped + 4092 && calls == 0);
    assert(kernel::ReadPtr(address + 4092, 8) == slow && calls == 1);
    ngb_target_pages[(address - 0x80000000) >> 12] = 1;
    assert(!kernel::ReadPage(address, 24) && calls == 1);
    assert(kernel::ReadPtr(address, 16) == slow && calls == 2);
    ngb_target_pages[(address - 0x80000000) >> 12] = 0;
    pages[3] = nullptr;
    assert(!kernel::ReadPage(address, 12));
    assert(kernel::ReadPtr(address, 4) == slow && calls == 3);
    pages[3] = mapped;
    ngb_guest_banks[address >> 26] = nullptr;
    assert(kernel::ReadPtr(address, 4) == slow && calls == 4);
    ngb_direct_pages[1] = mapped;
    assert(kernel::ReadPtr(4096, 4) == mapped && calls == 4);
    assert(kernel::HostPtr(address, 4) == slow && calls == 5);
    ngb_guest_banks[address >> 26] = pages;
    const uint32_t value = 0x12345678;
    std::memcpy(mapped + 12, &value, sizeof value);
    assert(kernel::R32(address + 12) == value && kernel::R16(address + 12) == 0x5678);
    assert(kernel::R8(address + 15) == 0x12 && calls == 5);
    kernel::W32(address + 12, 0x01020304);
    assert(calls == 6 && kernel::R32(address + 12) == value);
    ngb_target_pages[(address - 0x80000000) >> 12] = 1;
    assert(kernel::R32(address + 12) == 0x01020304 && calls == 7);
    assert(kernel::R16(address + 12) == 0x0304 && kernel::R8(address + 12) == 4 && calls == 9);
    static unsigned char image[0x1000000];
    ngb_fast_ram = image;
    ngb_direct_pages[8] = image + 0x8000;
    ngb_direct_pages[4095] = image + 0xfff000;
    assert(!kernel::ReadPage(0x7ffc, 4) && !kernel::ReadPage(0x1000000, 4));
    assert(!kernel::ReadPage(0x8ffc, 8) && !kernel::ReadPage(0xfffffc, 8));
    assert(kernel::ReadPage(0x8000, 4) == image + 0x8000);
    assert(kernel::HostPtr(0xfffffc, 4) == image + 0xfffffc);
}
