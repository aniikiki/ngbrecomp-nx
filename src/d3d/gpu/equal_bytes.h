#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace gpu {
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
inline uint32x4_t LineDifference(const uint8_t* a, const uint8_t* b) {
    auto d0 = veorq_u8(vld1q_u8(a), vld1q_u8(b));
    auto d1 = veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16));
    auto d2 = veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32));
    auto d3 = veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48));
    return vreinterpretq_u32_u8(vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3)));
}

// Each bit represents one consecutive 64-byte state delta. Reduce the
// four lines independently so a change never requires a second comparison.
inline unsigned ChangedLines(const uint8_t* a, const uint8_t* b, size_t bytes) {
    const auto zero = vdupq_n_u32(0);
    auto first = LineDifference(a, b);
    auto second = bytes >= 128 ? LineDifference(a + 64, b + 64) : zero;
    auto third = bytes >= 192 ? LineDifference(a + 128, b + 128) : zero;
    auto fourth = bytes == 256 ? LineDifference(a + 192, b + 192) : zero;
    auto maxima = vpmaxq_u32(vpmaxq_u32(first, second), vpmaxq_u32(third, fourth));
    const uint32x4_t bits = {1, 2, 4, 8};
    unsigned mask = vaddvq_u32(vandq_u32(vcgtq_u32(maxima, zero), bits));
    const size_t tail = bytes & 63;
    if (tail && std::memcmp(a + bytes - tail, b + bytes - tail, tail))
        mask |= 1u << (bytes / 64);
    return mask;
}
#endif

#if defined(NGB_DIRECT3D) && defined(__aarch64__)
template<size_t N>
inline uint8x16_t SpanDifference(const uint8_t* a, const uint8_t* b) {
    static_assert(N >= 16);
    if constexpr (N <= 32) {
        const auto left = veorq_u8(vld1q_u8(a), vld1q_u8(b));
        if constexpr (N == 16) return left;
        const auto right = veorq_u8(vld1q_u8(a + (N - 16)), vld1q_u8(b + (N - 16)));
        return vorrq_u8(left, right);
    } else {
        constexpr size_t cut = ((N + 15) / 32) * 16;
        return vorrq_u8(SpanDifference<cut>(a, b), SpanDifference<N - cut>(a + cut, b + cut));
    }
}
#endif

// The input and saved descriptor can both be unaligned. When the last
// line is short, load its last 16 bytes, overlapping the preceding line.
template<size_t N>
inline bool SameRecord(const void* a, const void* b) {
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
    if constexpr (N >= 16 && N <= 128) {
        auto delta = SpanDifference<N>(static_cast<const uint8_t*>(a), static_cast<const uint8_t*>(b));
        return !vmaxvq_u32(vreinterpretq_u32_u8(delta));
    }
#endif
    return !std::memcmp(a, b, N);
}

// The recorder only needs equality. Never load beyond the live span.
inline bool EqualBytes(const void* first, const void* second, size_t bytes) {
#if defined(NGB_DIRECT3D) && defined(__aarch64__)
    auto* a = static_cast<const uint8_t*>(first);
    auto* b = static_cast<const uint8_t*>(second);
    // Changes to state banks and push buffers often start in the first line.
    // For identical buffers, reduce the rest together to avoid a branch per line.
    if (bytes > 128) {
        if (vmaxvq_u32(LineDifference(a, b))) return false;
        a += 64;
        b += 64;
        bytes -= 64;
    }
    if (bytes >= 64) {
        uint8x16_t d0 = vdupq_n_u8(0), d1 = d0, d2 = d0, d3 = d0;
        do {
            d0 = vorrq_u8(d0, veorq_u8(vld1q_u8(a), vld1q_u8(b)));
            d1 = vorrq_u8(d1, veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16)));
            d2 = vorrq_u8(d2, veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32)));
            d3 = vorrq_u8(d3, veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48)));
            a += 64;
            b += 64;
            bytes -= 64;
        } while (bytes >= 64);
        if (vmaxvq_u8(vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3)))) return false;
    }
    return !bytes || !std::memcmp(a, b, bytes);
#else
    return !bytes || !std::memcmp(first, second, bytes);
#endif
}
}
