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
} NgbSceneRecipe;

#ifdef __cplusplus
extern "C" {
#endif
const NgbSceneRecipe *ngb_scene_recipe(uint32_t model);
extern unsigned ngb_scene_enabled;
#ifdef __cplusplus
}
#endif
