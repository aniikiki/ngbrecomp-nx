#pragma once
#include "matrix.h"

/* These kernels run while the title builds the ordered list, before a draw
 * reaches the renderer. The unmodified instruction stream handles other memory
 * mappings and any point where a guest worker or interrupt can run. */
#ifndef NGB_FAULT_ONLY
extern __attribute__((visibility("hidden"))) uint64_t ngb_reg_entries;
extern __attribute__((visibility("hidden"))) uint32_t ngb_reg_recent[32], ngb_reg_current_va;
#define PARTICLE_HISTORY_ROOM(n) (ngb_reg_entries >= 48 && ngb_reg_entries <= UINT64_MAX - (n))
#else
#define PARTICLE_HISTORY_ROOM(n) 1
#endif

static inline int particle_image(uint32_t address, unsigned bytes)
{
    return ngb_fast_ram && address >= (NGB_TICK_COUNT | 4095u) + 1 && address <= NGB_VM_BEGIN - bytes;
}

/* A particle's stack and its line buffer may straddle a VM page. Only accept
 * ordinary low RAM here. Each caller requests at most two adjacent pages. */
static inline unsigned char *particle_span(uint32_t address, unsigned bytes)
{
    if (!ngb_fast_ram || address > NGB_RAM_BYTES - bytes) return NULL;
    if (!particle_image(address, bytes) &&
        (ngb_fast_page_bytes[address >> 12] != 4096 ||
         ngb_fast_page_bytes[(address + bytes - 1) >> 12] != 4096)) return NULL;
    return ngb_fast_ram + address;
}

static inline int particle_disjoint(uint32_t a, unsigned an, uint32_t b, unsigned bn)
{
    return a + an <= b || b + bn <= a;
}

static inline int particle_quiet_polls(unsigned count)
{
    return !ngb_pending_dpcs && !(ngb_poll_mask & (ngb_poll_mask + 1u)) &&
           count <= ngb_poll_mask - (ngb_guest_polls & ngb_poll_mask);
}

static inline int particle_three_calls_ready(void)
{
    return particle_quiet_polls(3) && PARTICLE_HISTORY_ROOM(3);
}

/* A live particle checks its owner every tick. An actor with no parent has
 * no ownership chain to walk. Bit 1 without bit 4 requires a game callback. */
static inline int particle_unlinked_owner(void)
{
    const uint32_t actors = 0x4b4e50, stride = 0x2800;
    uint32_t offset = eax - actors;
    if (offset >= 32 * stride || offset % stride || !ngb_fast_ram ||
        ngb_fast_ram[eax + 0x27a0] != 0xff || esp < NGB_VM_BEGIN + 36) return 0;
    uint32_t index = offset / stride;
    unsigned flags = ngb_fast_ram[0x8b3eb8 + index];
    unsigned result = flags & 1, polls = result ? 4 : 5;
    if ((flags & 0x12) == 2 || !particle_quiet_polls(polls) ||
        !PARTICLE_HISTORY_ROOM(2)) return 0;
    unsigned char *stack = particle_span(esp - 36, 36);
    if (!stack) return 0;

    uint32_t spills[] = {eax, ebx, (offset & ~255u) | index, 0x001bdd45, edi,
                         esi, g_seh_ebp, ebx, ecx & 0xffffu};
    memcpy(stack, spills, sizeof spills);
    ecx &= 0xffffu;
    edx = flags & 0x10;
    eax = result;
    esp += 4;
#ifndef NGB_FAULT_ONLY
    uint64_t entry = ngb_reg_entries;
    ngb_reg_recent[entry & 31] = 0x001bdd10;
    ngb_reg_recent[(entry + 1) & 31] = ngb_reg_current_va = 0x001bd9b0;
    ngb_reg_entries = entry + 2;
#endif
    ngb_guest_polls += polls;
    return 1;
}

static inline void particle_finish_calls(uint32_t first, uint32_t second, uint32_t last)
{
#ifndef NGB_FAULT_ONLY
    uint64_t entry = ngb_reg_entries;
    ngb_reg_recent[entry & 31] = first;
    ngb_reg_recent[(entry + 1) & 31] = second;
    ngb_reg_recent[(entry + 2) & 31] = ngb_reg_current_va = last;
    ngb_reg_entries = entry + 3;
#endif
    ngb_guest_polls += 3;
}

/* Different native instruction schedules can select different NaN payloads.
 * Preserve the original instruction sequence for exceptional arithmetic. */
static inline int particle_finite3(const float v[3])
{
    return __builtin_isfinite(v[0]) && __builtin_isfinite(v[1]) && __builtin_isfinite(v[2]);
}

static inline int particle_move(void)
{
    if (!particle_image(esi, 0x15c)) return 0;
    unsigned char *p = ngb_fast_ram + esi;
    float pos[3], vel[3], rot[3], spin[3];
    memcpy(pos, p + 0x100, sizeof pos);
    memcpy(vel, p + 0x120, sizeof vel);
    memcpy(rot, p + 0x140, sizeof rot);
    memcpy(spin, p + 0x150, sizeof spin);
    pos[0] = vel[0] + pos[0];
    pos[1] += vel[1];
    pos[2] += vel[2];
    for (unsigned i = 0; i < 3; ++i) rot[i] += spin[i];
    if (!particle_finite3(pos) || !particle_finite3(rot)) return 0;
    memcpy(p + 0x100, pos, sizeof pos);
    memcpy(p + 0x140, rot, sizeof rot);
    xmm0 = XMM_SCALAR(rot[2]);
    return 1;
}

/* The two model paths call the same scale, translate and store routines.
 * Keep the fourth matrix components and the observable return frame intact.
 * If any of their three checkpoints could dispatch, use the original calls. */
static inline int particle_model_matrix(uint32_t bp, uint32_t return_address)
{
    const uint32_t matrix = 0x950180;
    if (!particle_image(ebx, 0x16c) || esp < NGB_VM_BEGIN + 8 ||
        !particle_disjoint(ebx, 0x16c, matrix, 64) ||
        !particle_three_calls_ready()) return 0;
    unsigned char *stack = particle_span(esp - 8, 0x68);
    if (!stack) return 0;
    unsigned char *p = ngb_fast_ram + ebx;
    float scale[3], pos[3];
    RecompXmm rows[4];
    memcpy(scale, p + 0x160, sizeof scale);
    memcpy(pos, p + 0x100, sizeof pos);
    memcpy(rows, ngb_fast_ram + matrix, sizeof rows);
    for (unsigned i = 0; i < 3; ++i) {
        rows[0].f[i] = scale[0] * rows[0].f[i];
        rows[1].f[i] = scale[1] * rows[1].f[i];
        rows[2].f[i] = rows[2].f[i] * scale[2];
        rows[3].f[i] = pos[i] + rows[3].f[i];
    }
    for (unsigned i = 0; i < 4; ++i) if (!particle_finite3(rows[i].f)) return 0;
    memcpy(ngb_fast_ram + matrix, rows, sizeof rows);
    memcpy(stack + 0x28, rows, sizeof rows);
    xmm0 = rows[0]; xmm1 = rows[1]; xmm2 = rows[2]; xmm3 = rows[3];
    eax = matrix;
    ecx = esp + 0x20;
    if (return_address == 0x00124dbf) {
        esi = ebx + 0x100;
        edx = ecx;
    }
    uint32_t destination = ecx;
    memcpy(stack + 4, &destination, 4);
    memcpy(stack, &return_address, 4);
    esp -= 4;
    g_ebp = g_seh_ebp = bp;
    particle_finish_calls(0x00305ca0, 0x00305b90, 0x000111f0);
    return 1;
}

/* The depth key uses base * camera. Retail saves the current world matrix,
 * installs the base, temporarily overwrites it with the product, then pops it.
 * Compute the same product and point without moving it through guest memory. */
static inline int particle_view_position(uint32_t bp)
{
    const uint32_t base = 0x950140, world = base + 64, camera = 0x977ce0, top = 0xd52688;
    if (!particle_image(edi, 0x10c) || esp < NGB_VM_BEGIN + 16 || !particle_three_calls_ready()) return 0;
    uint32_t point = edi + 0x100;
    uint32_t slot = MEM32(top) - 64;
    unsigned char *saved = particle_span(slot, 64);
    unsigned char *stack = particle_span(esp - 16, 0x60);
    if (!saved || !stack || !particle_disjoint(slot, 64, base, 128) ||
        !particle_disjoint(slot, 64, camera, 64) || !particle_disjoint(slot, 64, top, 4) ||
        !particle_disjoint(slot, 64, point, 12) || !particle_disjoint(slot, 64, esp - 16, 0x60) ||
        !particle_disjoint(point, 12, world, 64) || !particle_disjoint(point, 12, top, 4)) return 0;
    float base_rows[4][4];
    NgbMatrixRow camera_rows[4], row[4], term2, term3;
    memcpy(base_rows, ngb_fast_ram + base, sizeof base_rows);
    memcpy(camera_rows, ngb_fast_ram + camera, sizeof camera_rows);
    for (unsigned i = 0; i < 4; ++i) row[i] = ngb_product_row(base_rows[i], camera_rows, &term2, &term3);
    float xyz[3];
    memcpy(xyz, ngb_fast_ram + point, sizeof xyz);
    NgbMatrixRow result = ((xyz[0] * row[0] + row[3]) + xyz[1] * row[1]) + xyz[2] * row[2];
    for (unsigned i = 0; i < 4; ++i) if (!__builtin_isfinite(result[i])) return 0;
    uint32_t result_address = esp + 0x40;
    uint32_t calls[4] = {0x001257ed, world, slot, 0x00125845};
    memcpy(stack, calls, sizeof calls);
    memcpy(stack + 0x3c, &point, 4);
    memcpy(stack + 0x40, &result_address, 4);
    memcpy(stack + 0x50, &result, 16);
    memcpy(saved, ngb_fast_ram + world, 64);
    memcpy(&xmm0, saved, 16);      memcpy(&xmm1, saved + 16, 16);
    memcpy(&xmm2, saved + 32, 16); memcpy(&xmm3, saved + 48, 16);
    memcpy(&xmm4, &row[2], 16);    memcpy(&xmm5, &row[3], 16);
    eax = ecx = slot;
    g_ebp = g_seh_ebp = bp;
    particle_finish_calls(0x003058e0, 0x00328232, 0x00305950);
    return 1;
}

/* Style 0x62 copies a single packed colour to every vertex. Positions occupy
 * the first 0x100 bytes of the record. Other colour programs still run their
 * own interpolation and all paths share the original depth and ordering. */
static inline int particle_flat_vertices(void)
{
    if (!particle_image(edi, 0x231) || ngb_fast_ram[edi + 0x230] != 0x62 ||
        esp < NGB_VM_BEGIN || esp > NGB_RAM_BYTES - 0x28 || !particle_image(ebx, 4)) return 0;
    unsigned char *p = ngb_fast_ram + edi;
    uint16_t count;
    memcpy(&count, p + 0x21e, sizeof count);
    if (!count || count > 0x100 / 16 || !particle_quiet_polls(2u * count)) return 0;
    uint32_t array, colour;
    memcpy(&array, ngb_fast_ram + ebx, 4);
    unsigned length = 16u * count;
    unsigned char *out = particle_span(array, length);
    unsigned char *frame = particle_span(esp + 0x1c, 12);
    if (!out || !frame ||
        !particle_disjoint(array, length, edi, 0x231) ||
        !particle_disjoint(array, length, ebx, 4) ||
        !particle_disjoint(array, length, esp + 0x1c, 12)) return 0;
    memcpy(&colour, p + 0x20c, 4);
    for (unsigned i = 0; i < count; ++i) {
        memcpy(out + 16*i, p + 16*i, 12);
        memcpy(out + 16*i + 12, &colour, 4);
    }
    uint32_t cursor[] = {edi + 8 + length, count, length};
    memcpy(frame, cursor, sizeof cursor);
    eax = length; ecx = count; edx = count; esi = colour;
    ngb_guest_polls += 2u * count;
    return 1;
}

/* Asset tables can live in heap memory or in contiguous graphics memory.
 * Only inspect ordinary mappings, outside the prospective guest call frame. */
static inline const uint32_t *particle_asset_words(uint32_t address, unsigned bytes)
{
    if (address & 3) return NULL;
    if (address >= 0x84000000u && address < 0x88000000u)
        return (const uint32_t *)ngb_ram_span(address, bytes);
    if (address < 0x8000u || address > NGB_RAM_BYTES - bytes ||
        !particle_disjoint(address, bytes, esp - 128, 128)) return NULL;
    return (const uint32_t *)particle_span(address, bytes);
}

/* Publish a fading model with a single ordered callback. A negative bounding
 * radius is the game's explicit unconditional-visibility case. It still uses
 * both transforms to calculate the very same floating-point depth key. */
static inline int particle_model_packet(void)
{
    if (g_df || !ngb_fast_ram || !particle_quiet_polls(4) || !PARTICLE_HISTORY_ROOM(3) || esp < NGB_VM_BEGIN + 128 ||
        esp > NGB_RAM_BYTES - 24 || (esp & 3) || (int32_t)MEM32(0xd21e48) > 1) return 0;
    uint32_t bottom = ((esp - 48) & ~15u) - 64;
    unsigned char *frame = particle_span(bottom, esp + 24 - bottom);
    if (!frame) return 0;
    uint32_t *sp = (uint32_t *)(frame + esp - bottom);
    uint32_t handle = sp[1], world = sp[3];
    float opacity;
    memcpy(&opacity, sp + 4, 4);
    const uint32_t *resource = particle_asset_words(handle, 4);
    if (!resource || !(opacity > 0 && opacity < MEMF(0x4148c8)) ||
        world < 0x8000u || world > NGB_RAM_BYTES - 64 ||
        !particle_disjoint(world, 64, bottom, esp - bottom)) return 0;
    const void *matrix = particle_span(world, 64);
    if (!matrix) return 0;
    uint32_t asset = *resource;
    const uint32_t *offset = particle_asset_words(asset + 24, 4);
    if (!offset) return 0;
    const uint32_t *table = particle_asset_words(asset + *offset, 4);
    if (!table) return 0;
    uint32_t models = *table;
    offset = particle_asset_words(models + 24, 4);
    if (!offset) return 0;
    const uint32_t *entry = particle_asset_words(models + *offset + 4 * eax, 4);
    if (!entry) return 0;
    uint32_t model = *entry;
    const uint32_t *flags = particle_asset_words(model + 16, 4);
    const uint32_t *bounds = particle_asset_words(model + 128, 16);
    if (!flags || (*flags & 0xff0000) || !bounds) return 0;
    float sphere[4];
    memcpy(sphere, bounds, sizeof sphere);
    if (!(sphere[3] < 0)) return 0;
    uint32_t item_index = MEM32(0xbcd2f0), matrix_index = MEM32(0x977108);
    if (item_index >= 383 || matrix_index >= 2048) return 0;

    uint32_t saved = 0x957100 + matrix_index * 64;
    uint32_t item = 0x8c2558 + item_index * 24;
    if (!particle_disjoint(world, 64, saved, 64) || !particle_disjoint(world, 64, 0xbcd2f0, 4) ||
        !particle_disjoint(model + 16, 4, saved, 64) || !particle_disjoint(model + 16, 4, item, 24) ||
        !particle_disjoint(model + 16, 4, 0x977108, 4) || !particle_disjoint(model + 16, 4, 0xbcd2f0, 4)) return 0;
    NgbMatrixRow m[4], view[4];
    memcpy(m, matrix, sizeof m);
    memcpy(view, ngb_fast_ram + 0x977ce0, sizeof view);
    NgbMatrixRow center = ((sphere[0] * m[0] + m[3]) + sphere[1] * m[1]) + sphere[2] * m[2];
    NgbMatrixRow point = ((center[0] * view[0] + view[3]) + center[1] * view[1]) + center[2] * view[2];
    for (unsigned i = 0; i < 4; ++i) if (!__builtin_isfinite(point[i])) return 0;

    uint32_t packet[] = {saved, handle, model, eax, sp[4], sp[2]};
    memcpy(ngb_fast_ram + saved, m, sizeof m);
    memcpy(ngb_fast_ram + item, packet, sizeof packet);
    MEM32(0x977108) = matrix_index + 1;
    MEM32(0xbcd2f0) = item_index + 1;

    // Preserve the now-dead scratch words too. An original callback may run
    // at the very next checkpoint and inspect its caller's registers/stack.
    uint32_t point_address = bottom + 32;
    memcpy(frame + 4, sphere + 3, 4);
    memcpy(frame + 8, &point_address, 4);
    memcpy(frame + 12, &point_address, 4);
    memcpy(frame + 32, &point, 16);
    sp[-12] = g_ebp;
    sp[-11] = model;
    sp[-10] = 0x001ca9a6;
    sp[-9] = esp - 12;
    sp[-8] = edi; sp[-7] = esi; sp[-6] = g_seh_ebp; sp[-5] = ebx;
    float depth = point[2];
    memcpy(sp - 4, &depth, 4);
    sp[-3] = item; sp[-2] = 0x001cb260; sp[-1] = sp[-4];
    g_ebp = g_seh_ebp = esp - 48;
    ebx = eax; esi = item; edi = model;
    eax = 3; ecx = sp[5]; edx = esp - 12; esp -= 40;
    xmm0 = XMM_SCALAR(MEMF(0x4148c8)); xmm1 = XMM_SCALAR(opacity);
    memcpy(&xmm2, &point, 16); xmm3 = XMM_ZERO();
    particle_finish_calls(0x001ca870, 0x001cb730, 0x00077270);
    ++ngb_guest_polls;  // The matrix allocator has a second checkpoint.
    return 1;
}

static inline void particle_model_packet_return(void)
{
    esp += 4;
    POP32(esp, edi); POP32(esp, esi);
    esp += 4;  // Original local EBP is discarded on return.
    POP32(esp, ebx);
    esp += 20;
}

/* Reserve the game's native-width line descriptor and all of its endpoint
 * storage together. The colour program can then fill that exact memory. */
static inline int particle_line_packet(void)
{
    if (!ngb_fast_ram || !particle_quiet_polls(2) || !PARTICLE_HISTORY_ROOM(1) || (esp & 3) || esp < NGB_VM_BEGIN + 4 ||
        !esi || esi > 16) return 0;
    uint32_t *spill = (uint32_t *)particle_span(esp - 4, 4);
    uint32_t slot = MEM32(0x9ac484), words = MEM32(0x9ac488);
    if (!spill || slot >= 255 || words >= 4096 - esi * 4) return 0;
    uint32_t item = 0x9b0490 + 20 * slot;
    uint32_t vertices = 0x9ac490 + 4 * words;
    *spill = edi;
    MEM32(0x9ac488) = ecx = words + esi * 4;
    MEM32(item) = edx = vertices;
    MEM16(item + 14) = MEM16(item + 16) = (uint16_t)esi;
    MEM32(0x9ac484) = slot + 1;
    eax = item; esp += 4;
#ifndef NGB_FAULT_ONLY
    ngb_reg_recent[ngb_reg_entries++ & 31] = ngb_reg_current_va = 0x003180d0;
#endif
    ngb_guest_polls += 2;
    return 1;
}

/* Lifetime, age and packed colour are bounded integers. Their products and
 * non-zero differences fit in the ordinary float exponent range. */
static inline double particle_fade_precision(double value)
{
    return (g_fp_control_word & 0x300u) ? value : (double)(float)value;
}

/* Two-point trails use a lifetime fade at the first endpoint and zero weight
 * at the second. Some also paint the tip red. Compute both endpoint colours
 * from the live record before publishing either vertex. */
static inline int particle_segment_vertices(uint32_t bp)
{
    if (!particle_image(edi, 0x231) || !particle_image(ebx, 4) ||
        esp < NGB_VM_BEGIN + 64 || esp > NGB_RAM_BYTES - 0x2c ||
        (esp & 3) || !particle_quiet_polls(8) || !PARTICLE_HISTORY_ROOM(2) || MEM16(edi + 0x21e) != 2) return 0;
    unsigned style = MEM8(edi + 0x230);
    if (style == 0x62 || style == 0x0f || style == 0x1d || style == 0xa7 || style == 0x24) return 0;
    uint32_t scratch = (esp - 8 - 32) & ~15u;
    unsigned char *frame = particle_span(scratch, esp + 0x2c - scratch);
    if (!frame || MEMF(esp + 0x28) != 1.f || MEMF(0x4148c8) != 1.f || MEMF(0x414920) != 255.f) return 0;
    uint32_t vertices = MEM32(ebx), age = MEM32(edi + 0x210);
    int lifetime = SMEM16(edi + 0x218);
    unsigned char *out = particle_span(vertices, 32);
    if (!out || lifetime <= 0 || age > (unsigned)lifetime ||
        !particle_disjoint(vertices, 32, edi, 0x231) || !particle_disjoint(vertices, 32, ebx, 4) ||
        !particle_disjoint(vertices, 32, scratch, esp + 0x2c - scratch) ||
        !particle_disjoint(vertices, 32, 0x4148c8, 4) || !particle_disjoint(vertices, 32, 0x414920, 4)) return 0;

    double inverse = particle_fade_precision(1.0 / lifetime);
    double fade = particle_fade_precision(1.0 - particle_fade_precision(inverse * age));
    if (!(fade >= 0 && fade <= 1) || __builtin_signbit(fade)) return 0;
    uint32_t rgb = MEM32(edi + 0x20c) & 0xffffff;
    unsigned polls = 6;
    for (unsigned i = 0; i < 2; ++i) {
        double weight = particle_fade_precision(fade * (1.0 - i));
        double scaled = particle_fade_precision(weight * 255.0);
        int64_t rounded = recomp_fist(scaled, g_fp_control_word, 64);
        double residue = particle_fade_precision(scaled - (double)rounded);
        float stored = (float)scaled;
        memcpy(frame + 0x10, &rounded, 8);
        memcpy(frame + 0x18, &stored, 4);
        if (rounded) {
            float fraction = (float)residue;
            memcpy(frame, &fraction, 4);
            ++polls;
        }
        g_fp_stack[(g_fp_top - 1) & 7] = rounded ? residue : scaled;
        g_fp_stack[(g_fp_top - 2) & 7] = (double)rounded;
        // The original CRT corrects the rounded result using the sign bit
        // of the single-precision residue, including a negative zero.
        uint32_t alpha = (uint32_t)rounded - (rounded && __builtin_signbit((float)residue) ? 1u : 0u);
        esi = (alpha << 24) | rgb;
        float vertex_weight = (float)weight;
        if (style == 0x61 && i) {
            vertex_weight *= 255.f;
            xmm0 = XMM_SCALAR(vertex_weight);
            esi = 0x00fd0202;
        }
        MEMF(esp + 0x18) = vertex_weight;
        memcpy(out + i * 16, ngb_fast_ram + edi + i * 16, 12);
        uint32_t colour = esi;
        memcpy(out + i * 16 + 12, &colour, 4);
    }
    MEM32(esp - 8) = bp; MEM32(esp - 4) = 0x0012557b;
    uint32_t cursor[] = {edi + 40, 2, 32};
    memcpy(ngb_fast_ram + esp + 0x1c, cursor, sizeof cursor);
    eax = 32; ecx = edx = 2;
    g_ebp = g_seh_ebp = esp - 8;
#ifndef NGB_FAULT_ONLY
    for (unsigned i = 0; i < 2; ++i) ngb_reg_recent[ngb_reg_entries++ & 31] = 0x0036fdb8;
    ngb_reg_current_va = 0x0036fdb8;
#endif
    ngb_guest_polls += polls;
    return 1;
}
