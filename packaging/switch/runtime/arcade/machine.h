#pragma once
#include <stdint.h>
#include <stdio.h>

enum { ARCADE_W = 256, ARCADE_H = 224, ARCADE_SAMPLES = 800 };
typedef struct {
    const uint32_t *pixels; /* Low 12 bits are BGR444, upper bits are layer priority. */
    const int16_t *stereo;
} ArcadeFrame;
enum { ARCADE_READY, ARCADE_INVALID, ARCADE_FAILED, ARCADE_STOPPED };
int arcade_open(FILE *file, int japanese, unsigned difficulty, unsigned lives, int (*stop)(void));
int arcade_step(unsigned buttons, ArcadeFrame *frame);
void arcade_close(void);
