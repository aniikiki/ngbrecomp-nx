#pragma once
#include <stdint.h>

/* Describes relocated geometry only. Transforms, colours, commands and lighting
 * belong to the live instance. No renderer thread holds a pointer to a recipe. */
typedef struct {
    uint32_t material;
    uint8_t pass, priority;
} NgbScenePart;

typedef struct {
    unsigned count;
    uint32_t header;
    const NgbScenePart *parts;
    uint8_t priority[5];   /* indexed by the bit number of the pass */
    uint8_t particle_quad;
} NgbSceneRecipe;

/* Last unlit material applied by this ordered traversal. Texture bindings,
 * world matrices and instance colours remain individual draw inputs. */
enum { NGB_SCENE_NO_MATERIAL = 5 };
typedef struct {
    unsigned stages, fade;
    uint32_t fog, fixed[10], sampler[4][12];
} NgbSceneMaterial;

#ifdef __cplusplus
extern "C" {
#endif
const NgbSceneRecipe *ngb_scene_recipe(uint32_t model);
int ngb_scene_draw_instance(uint32_t payload, unsigned weight, int enter_scope, NgbSceneMaterial *material);
void ngb_scene_flush_quads(void);
extern unsigned ngb_scene_enabled;
#ifdef __cplusplus
}
#endif
