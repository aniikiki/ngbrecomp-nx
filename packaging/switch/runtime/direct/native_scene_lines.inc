/* Consecutive members of the same emitter share a camera. Each strip keeps
 * its own depth, width, vertex colour, and position in the transparent tree. */
static double scene_precision(double x) {
    return (g_fp_control_word & 0x300u) ? x : (double)(float)x;
}

static int scene_line(uint32_t address, const float camera_z[4]) {
    const uint8_t *p = ngb_ram_span(address, 0x231);
    if (!p) return 0;
    unsigned count = MEM16(address + 0x21e), style = p[0x230];
    if (p[0x22f] != 1 || p[0x226] != 1 || count < 2) return 1;
    if (count > 16 || style == 0x0f || style == 0x1d || style == 0xa7 || style == 0x24) return 0;
    uint32_t slot = MEM32(0x9ac484), words = MEM32(0x9ac488);
    if (slot >= 255 || words >= 4096 - count * 4) return 0;
    uint32_t color = MEM32(address + 0x20c), geometry[16][4];
    if (style == 0x62) {
        for (unsigned i = 0; i < count; ++i) {
            memcpy(geometry[i], p + 16 * i, 12);
            geometry[i][3] = color;
        }
    } else {
        int life = (int16_t)MEM16(address + 0x218);
        unsigned age = MEM32(address + 0x210);
        if (life <= 0 || age > (unsigned)life) return 0;
        double inverse = scene_precision(1.0 / life);
        double fade = scene_precision(1.0 - scene_precision(inverse * age));
        float step = 1.f / (float)(count - 1);
        for (unsigned i = 0; i < count; ++i) {
            double weight = scene_precision(1.0 - scene_precision(i * (double)step));
            double a = scene_precision(scene_precision(fade * weight) * 255.0);
            // The Xbox CRT truncates toward zero. A rounded strip step can
            // make the last weight slightly negative. That endpoint is clear.
            uint32_t alpha = (uint32_t)(int32_t)a;
            memcpy(geometry[i], p + 16 * i, 12);
            geometry[i][3] = (style == 0x61 && i) ? 0x00fd0202 : (alpha << 24) | (color & 0xffffff);
        }
    }
    uint32_t width = MEM32(0x4148d4), mode = 4;
    if (style >= 0x0e && style <= 0x62) {
        unsigned pick = MEM8(0x12591c + style - 0x0e);
        if (pick > 4) return 0;
        switch (MEM32(0x125908 + 4 * pick)) {
        case 0x12577b: width = MEM32(0x414a9c); break;
        case 0x125785: width = MEM32(0x4148c4); break;
        case 0x12578f:
            width = MEM16(address + 0x21c) == 14 ? MEM32(address + 0x17c) : MEM32(0x415270);
            mode = MEM16(address + 0x222);
            break;
        case 0x1257b2: break;
        default: return 0;
        }
    }
    float xyz[3];
    memcpy(xyz, p + 0x100, sizeof xyz);
    float z = ((xyz[0] * camera_z[0] + camera_z[3]) + xyz[1] * camera_z[1]) + xyz[2] * camera_z[2];
    uint32_t vertices = 0x9ac490 + words * 4, item = 0x9b0490 + slot * 20, result[3];
    ScenePass pass = {3, 0x318410, scene_bits(z)};
    if (!scene_publish(0, item, &pass, 1, result)) return 0;
    memcpy(ngb_fast_ram + vertices, geometry, count * 16);
    MEM32(item) = vertices; MEM32(item + 4) = width; MEM32(item + 8) = 1;
    MEM16(item + 12) = 1; MEM16(item + 14) = MEM16(item + 16) = (uint16_t)count;
    MEM16(item + 18) = (uint16_t)mode;
    MEM32(0x9ac484) = slot + 1; MEM32(0x9ac488) = words + 4 * count;
    return 2;
}

uint32_t ngb_scene_lines(uint32_t first) {
    if (!ngb_scene_enabled || !ngb_native_mesh_enabled || !ngb_fast_ram || g_df || ngb_pending_dpcs ||
        MEM32(0x4148c8) != 0x3f800000 || MEM32(0x414920) != 0x437f0000) return first;
    uint32_t backup = MEM32(0xd52688) - 64;
    if (backup < 0x8000 || backup > NGB_RAM_BYTES - 64) return first;
    void *saved = ngb_ram_span(backup, 64);
    if (!saved) return first;
    float view[4], z[4];
    for (unsigned j = 0; j < 4; ++j) view[j] = MEMF(0x977ce0 + 16*j + 8);
    for (unsigned i = 0; i < 4; ++i) {
        float a[4];
        memcpy(a, ngb_fast_ram + 0x950140 + 16*i, 16);
        z[i] = ((a[0]*view[0] + a[1]*view[1]) + a[2]*view[2]) + a[3]*view[3];
    }
    uint32_t p = first;
    int drew = 0;
    // Return through the scheduler checkpoint between groups. Unsupported
    // colour programs resume at this exact member of the same emitter.
    for (unsigned i = 0; i < 16 && p; ++i) {
        int status = scene_line(p, z);
        if (!status) break;
        drew |= status == 2;
        p = MEM32(p + 0x1e4);
    }
    if (drew) memmove(saved, ngb_fast_ram + 0x950180, 64);
    return p;
}
