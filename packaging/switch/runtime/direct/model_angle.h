#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

// Only used by the guest worker. The light direction is often shared across
// many parts. Reuse the exact libm result, keyed by the full rounded angle.
static inline double model_angle(double angle, unsigned cosine)
{
    struct Result { uint64_t bits; double value; };
    static struct Result results[2][256];
    uint64_t bits;
    memcpy(&bits, &angle, sizeof bits);
    // Zero is the empty key. Preserve a negative zero for sine.
    if (!(bits << 1)) return cosine ? 1.0 : angle;
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if (fpcr || !isfinite(angle) || fabs(angle) < 0x1p-1022)
        return cosine ? cos(angle) : sin(angle);
    unsigned index = (unsigned)(((bits ^ (bits >> 32)) * UINT64_C(11400714819323198485)) >> 56);
    struct Result *slot = &results[cosine][index];
    if (slot->bits != bits) {
        slot->value = cosine ? cos(angle) : sin(angle);
        slot->bits = bits;
    }
    return slot->value;
}
