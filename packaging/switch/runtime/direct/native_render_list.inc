void ngb_d3d_prepared_line(uint32_t regs[8]);

uint32_t ngb_d3d_line_diffuse(uint32_t previous_ecx);
void ngb_d3d_line_unlit(void);

/* Depth transitions can emit inline FIFO packets. Let the title take those
 * transitions and any pending scheduler checkpoint before starting this setup. */
static int line_can_prepare(uint32_t input)
{
    return !ngb_pending_dpcs && ngb_poll_mask - (ngb_guest_polls & ngb_poll_mask) >= 4 &&
        (MEM16(input + 12) != 1 || MEM16(input + 14)) &&
        MEM32(0x9778fc) == 0x1b02 && MEM32(0x977bd8) == 0x950140 && MEM32(0x977bdc) == 0x950140 &&
        !MEM32(0x9777d0) && MEM32(0x97790c) == (MEM32(input + 8) != 0);
}

static void line_draw(uint32_t primitive, uint32_t count, uint32_t vertices, uint32_t ret)
{
    PUSH32(esp, 16);
    PUSH32(esp, vertices);
    PUSH32(esp, count);
    PUSH32(esp, primitive);
    PUSH32(esp, ret);
    uint32_t regs[] = {eax, ecx, edx, ebx, esp, g_ebp, esi, edi};
    ngb_d3d_prepared_line(regs);
    esp = regs[4];
}

static void line_width(uint32_t ret)
{
    if (eax == ecx) return;
    PUSH32(esp, eax);
    MEM32(0x977944) = eax;
    PUSH32(esp, ret);
    d3d_hook(D3DF_D3DDevice_SetRenderState_LineWidth);
}

// The guest's unsigned 16-bit counts fit in a signed 32-bit quotient. It
// rereads both counts after drawing each strip, including after a guest poll.
static void line_strip_count(void)
{
    uint32_t total = MEM16(ebx + 16);
    if (!ecx) ngb_stop("zero vertices per line strip", ebx);
    eax = total / ecx;
    edx = total % ecx;
}

static void render_prepared_line(void)
{
    RECOMP_ENTRY(0x00318410u);
    ecx = MEM32(0x977bd4);
    PUSH32(esp, ebx);
    PUSH32(esp, g_seh_ebp);
    PUSH32(esp, esi);
    PUSH32(esp, edi);
    edx = 0x200;
    if (ecx != 0x950140) {
        // The blend helper saves these registers on the guest stack.
        edi = MEM32(0x3d83c8) + 0xde0 + 64;
        esi = 0x950140 + 64;
        ecx = 0;
        ngb_d3d_model_world(0x950140);
    }
    ebx = MEM32(esp + 20);
    eax = MEM16(ebx + 18);
    PUSH32(esp, 0x003184B9u);
    sub_0030D6D0();
    edi = 0;
    eax = MEM32(ebx + 8);
    if (!eax) mesh_poll();
    esi = 1;
    ecx = ngb_d3d_line_diffuse(ecx);
    for (unsigned stage = 0; stage < 2; ++stage) {
        uint32_t cache = 0x977968 + 4 * stage;
        if (MEM32(cache)) {
            eax = stage;
            PUSH32(esp, edi);
            MEM32(cache) = edi;
            PUSH32(esp, stage ? 0x0031867Fu : 0x00318664u);
            d3d_hook(D3DF_D3DDevice_SetTexture);
        }
    }
    if (MEM32(0x977a28) != 1 || MEM32(0x977a38) != 1) {
        ngb_d3d_mesh_disable(1);
        ecx = MEM32(0x3d83d0);
    }
    eax = 0x800;
    mesh_poll();
    ngb_d3d_line_unlit();
    ecx = MEM32(0x9776c8);
    eax = 0x42;
    if (ecx != eax) {
        PUSH32(esp, eax);
        MEM32(0x9776c8) = eax;
        PUSH32(esp, 0x00318728u);
        d3d_hook(D3DF_D3DDevice_SetVertexShader);
    }
    xmm0 = XMM_SCALAR(MEMF(ebx + 4));
    ecx = MEM32(0x977944);
    MEMF(esp + 20) = xmm0.f[0];
    eax = MEM32(esp + 20);
    line_width(0x0031874Cu);
    eax = (uint32_t)(int32_t)(int16_t)MEM16(ebx + 12) - edi;
    if (!eax) {
        edx = 2u * MEM16(ebx + 14);
        ecx = MEM32(ebx);
        line_draw(2, edx, ecx, 0x003187A6u);
    } else if (!--eax) {
        ecx = MEM16(ebx + 14);
        line_strip_count();
        edi = MEM32(ebx);
        esi = 0;
        while ((int32_t)esi < (int32_t)eax) {
            mesh_poll();
            line_draw(4, ecx, edi, 0x0031877Bu);
            ecx = MEM16(ebx + 14);
            edi += ecx * 16;
            line_strip_count();
            ++esi;
        }
    }
    xmm0 = XMM_SCALAR(MEMF(0x4148c8));
    ecx = MEM32(0x977944);
    POP32(esp, edi);
    MEMF(esp + 16) = xmm0.f[0];
    eax = MEM32(esp + 16);
    POP32(esp, esi);
    uint32_t saved_bp;
    POP32(esp, saved_bp);
    (void)saved_bp;
    POP32(esp, ebx);
    line_width(0x003187D1u);
    esp += 4;
}

static void submit_list_model(void)
{
    if (!model_body(0, 1)) {
        unsigned owner = ngb_d3d_model_suspend();
        sub_003078B0();
        ngb_d3d_model_resume(owner);
    }
    esp += 12;
}

static void render_model(void)
{
    RECOMP_ENTRY(0x001CB260u);
    eax = MEM32(esp + 4);
    ecx = MEM32(eax + 16);
    edx = MEM32(eax + 20);
    PUSH32(esp, ecx);
    ecx = MEM32(eax + 8);
    eax = MEM32(eax);
    PUSH32(esp, edx);
    PUSH32(esp, ecx);
    PUSH32(esp, 0x001CB277u);
    submit_list_model();
    esp += 4;
}

static void render_lit_model(void)
{
    RECOMP_ENTRY(0x001CB510u);
    PUSH32(esp, esi);
    esi = MEM32(esp + 8);
    // These two guest routines may edit device state and resource headers.
    // Only the model submission that follows can carry state to the next item.
    unsigned owner = ngb_d3d_model_suspend();
    eax = esi + 0x2c;
    PUSH32(esp, eax);
    PUSH32(esp, 0x001CB51Eu);
    sub_00308130();
    esp += 4;
    eax = MEM32(esi + 0x3c);
    if (eax) {
        PUSH32(esp, 0x001CB52Du);
        sub_0030B020();
    }
    ngb_d3d_model_resume(owner);
    ecx = MEM32(esi + 0x24);
    edx = MEM32(esi + 0x18);
    eax = MEM32(esi + 0x14);
    PUSH32(esp, ecx);
    PUSH32(esp, edx);
    PUSH32(esp, eax);
    eax = MEM32(esi + 0x1c);
    PUSH32(esp, 0x001CB541u);
    submit_list_model();
    POP32(esp, esi);
    esp += 4;
}

#ifdef NGB_NATIVE_XDK
#include "../../../../src/d3d/scene_recipe.h"

static int render_scene_instance(uint32_t node, int *owns_state, NgbSceneMaterial *material) {
    if (MEM32(node + 4) != 0x001cb260 || g_df || ngb_pending_dpcs) return 0;
    uint32_t instance = MEM32(node);
    if (MEM32(instance + 20)) return 0;
    int32_t phase = (int32_t)MEM32(0xd21e48), last = (int32_t)MEM32(0xd21e40);
    if (phase > 1 && (int64_t)phase > (int64_t)last + 1) return 0;
    float alpha = MEMF(instance + 16);
    unsigned weight = (alpha > 0 && alpha < 1) ? (unsigned)RECOMP_FP_PC((double)alpha * 255.0) : 255;
    if (!ngb_scene_draw_instance(instance, weight, !*owns_state, material)) return 0;
    *owns_state = 1;
    return 1;
}
#endif

// A transparency node can name a single part inside a larger model.
// Find the applicable command list after the prefix callback has run.
static void sorted_commands(uint32_t commands) {
    if (commands && MEM32(commands) == UINT32_MAX) {
        eax = MEM32(commands + 4);
        model_execute_commands(0x00307be5u);
        eax = MEM32(commands + 8);
        if (eax) {
            ebx = eax;
            eax = MEM32(ebx + 12);
            while (eax) {
                mesh_poll();
                ebx = eax;
                eax = MEM32(ebx + 12);
                if (eax) RECOMP_SPIN(0x00307bf5u);
            }
        }
        mesh_poll();
        eax = MEM32(commands + 16);
        edx = MEM32(esp + 40);
    }
    if (MEM32(0x977bd4) != esi) {
        edi = MEM32(0x3d83c8) + 0xde0 + 64;
        ngb_d3d_model_world(esi);
        esi += 64;
        ecx = 0;
    }
    while (eax) {
        mesh_poll();
        uint32_t index = MEM32(eax);
        if (index == edx) {
            ecx = MEM32(eax + 4);
            edx = MEM32(eax + 8);
            MEM32(esp + 20) = ecx;
            if (ebx) {
                MEM32(ebx + 12) = edx;
                ecx = MEM32(commands + 8);
            }
            eax = MEM32(eax + 12);
            MEM32(esp + 24) = ebx ? ecx : edx;
            MEM32(esp + 28) = eax;
            return;
        }
        if ((int32_t)index > (int32_t)edx) break;
        eax = MEM32(eax + 16);
    }
    mesh_poll();
    if (ebx) {
        ecx = MEM32(commands + 8);
        MEM32(esp + 24) = ecx;
    }
}

static void draw_sorted_part(void)
{
    if (g_df || mesh_next_entry_can_yield()) {
        unsigned owner = ngb_d3d_model_suspend();
        sub_00307B80();
        ngb_d3d_model_resume(owner);
        esp += 12;
        return;
    }
    RECOMP_ENTRY(0x00307B80u);
    uint32_t bp = g_seh_ebp;
    esp -= 16;
    edx = MEM32(esp + 24);
    PUSH32(esp, ebx);
    PUSH32(esp, bp);
    bp = MEM32(esp + 28);
    PUSH32(esp, esi);
    esi = eax;
    eax = ecx + 0x90 + 32 * edx;
    ecx = MEM32(0xd21e48);
    ebx = 0;
    MEM32(esp + 32) = eax;
    PUSH32(esp, edi);
    eax = bp;
    MEM32(esp + 20) = 0;
    MEM32(esp + 24) = 0;
    MEM32(esp + 28) = 0;
    if ((int32_t)ecx > 1) {
        edi = MEM32(0xd21e40);
        if ((int32_t)ecx > (int32_t)edi) {
            ecx -= edi + 1;
            MEM32(esp + 16) = ecx;
            if (ecx) goto done;
        }
    }
    sorted_commands(bp);
    mesh_poll();
    edx = MEM32(esp + 44);
    ecx = MEM32(esp + 36);
    PUSH32(esp, edx);
    edx = MEM32(ecx + 4);
    eax = esp + 24;
    PUSH32(esp, eax);
    PUSH32(esp, edx);
    PUSH32(esp, 0x00307c61u);
    if (!ngb_native_mesh_enabled || !ngb_direct_mesh()) {
        unsigned owner = ngb_d3d_model_suspend();
        sub_0030BCA0();
        ngb_d3d_model_resume(owner);
    }
    esp += 12;
    if (bp && MEM32(bp) == UINT32_MAX) {
        eax = MEM32(bp + 12);
        model_execute_commands(0x00307c76u);
        if (ebx) MEM32(ebx + 12) = 0;
    }
done:
    POP32(esp, edi);
    POP32(esp, esi);
    POP32(esp, bp);
    POP32(esp, ebx);
    esp += 32;
}

static void render_sorted_part(void)
{
    RECOMP_ENTRY(0x001CB3B0u);
    PUSH32(esp, edi);
    edi = MEM32(esp + 8);
    eax = MEM32(edi);
    if (!eax) {
        edx = MEM32(edi + 12);
        ecx = MEM32(edi + 4);
        eax = MEM32(edi + 8);
        PUSH32(esp, edx);
        edx = MEM32(ecx + 20);
        PUSH32(esp, eax);
        eax = MEM32(ecx);
        ecx = MEM32(ecx + 8);
        PUSH32(esp, edx);
        PUSH32(esp, 0x001cb411u);
        draw_sorted_part();
    } else if (!--eax) {
        PUSH32(esp, esi);
        esi = MEM32(edi + 4);
        unsigned owner = ngb_d3d_model_suspend();
        eax = esi + 0x2c;
        PUSH32(esp, eax);
        PUSH32(esp, 0x001cb3ccu);
        sub_00308130();
        eax = MEM32(esi + 60);
        esp += 4;
        if (eax) {
            PUSH32(esp, 0x001cb3dbu);
            sub_0030B020();
        }
        ngb_d3d_model_resume(owner);
        ecx = MEM32(esi + 36);
        edx = MEM32(edi + 8);
        eax = MEM32(esi + 24);
        PUSH32(esp, ecx);
        ecx = MEM32(esi + 20);
        PUSH32(esp, edx);
        PUSH32(esp, eax);
        eax = MEM32(esi + 28);
        PUSH32(esp, 0x001cb3f2u);
        draw_sorted_part();
        POP32(esp, esi);
    }
    POP32(esp, edi);
    esp += 4;
}

/* Consume successive child links on the game stack. The return frames stay
 * visible to the scheduler. After every draw, reread the sibling link so a
 * callback can relink the tree before the next draw is selected. */
static void render_list_walk(int *owns_state)
{
    unsigned depth = 0;
#ifdef NGB_NATIVE_XDK
    NgbSceneMaterial material;
    material.stages = NGB_SCENE_NO_MATERIAL;
#endif
    RECOMP_ENTRY(0x00308D50u);
    PUSH32(esp, esi);
    esi = MEM32(esp + 8);
    for (;;) {
        while (esi) {
            mesh_poll();
            eax = MEM32(esi + 12);
#ifdef NGB_NATIVE_XDK
            if (!eax && render_scene_instance(esi, owns_state, &material)) {
                esi = MEM32(esi + 16);
                continue;
            }
#endif
            PUSH32(esp, eax);
            PUSH32(esp, 0x00308D69u);
            RECOMP_ENTRY(0x00308D50u);
            PUSH32(esp, esi);
            esi = MEM32(esp + 8);
            ++depth;
        }
        POP32(esp, esi);
        esp += 4;
        if (!depth) return;
        --depth;
#ifdef NGB_NATIVE_XDK
        if (render_scene_instance(esi, owns_state, &material)) {
            esi = MEM32(esi + 16);
            esp += 4;
            continue;
        }
        // The next callback can change the guest's material registers, even
        // when it draws nothing. Only successive native instances share them.
        if (material.stages != NGB_SCENE_NO_MATERIAL) ngb_scene_flush_quads();
        material.stages = NGB_SCENE_NO_MATERIAL;
#endif
        ecx = MEM32(esi);
        uint32_t before = esp;
        PUSH32(esp, ecx);
        uint32_t target = MEM32(esi + 4);
        PUSH32(esp, 0x00308D6Fu);
        int model = target == 0x001CB260u || target == 0x001CB510u || target == 0x001CB3B0u;
        int line = target == 0x00318410u;
        if ((model || line) && !g_df && RECOMP_ICALL_IS_CODE(target) &&
            (model || line_can_prepare(ecx))) {
#ifndef NGB_FAULT_ONLY
            g_icall_trace[g_icall_trace_idx & (ICALL_TRACE_SIZE - 1)] = target;
            ++g_icall_trace_idx;
            ++g_icall_count;
#endif
            RECOMP_ICALL_OBSERVE_SITE(0x00308D6Cu, target);
            RECOMP_ICALL_OBSERVE(target, RECOMP_ICALL_SEEN_RESOLVED);
            if (!*owns_state) {
                ngb_d3d_model_scope(1);
                *owns_state = 1;
            }
            if (target == 0x001CB510u) render_lit_model();
            else if (target == 0x001CB3B0u) render_sorted_part();
            else if (model) render_model();
            else render_prepared_line();
        } else {
            if (*owns_state) {
                ngb_d3d_model_scope(0);
                *owns_state = 0;
            }
            RECOMP_ICALL_SAFE_AT(target, before, 0x00308D6Cu);
        }
        esi = MEM32(esi + 16);
        esp += 8;
    }
}

int ngb_direct_render_list(void)
{
    if (g_df || !ngb_native_mesh_enabled || !ngb_d3d_native_enabled()) return 0;
    unsigned parent = ngb_d3d_model_suspend();
    int owns_state = 0;
    render_list_walk(&owns_state);
    if (owns_state) ngb_d3d_model_scope(0);
    ngb_d3d_model_resume(parent);
    return 1;
}
