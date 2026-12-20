#pragma once
#include <stdint.h>

void ngb_resume_guest_clock(uint64_t suspended_ns);
int ngb_arcade_options(uint8_t *ram, uint32_t menu, uint32_t pad);
void ngb_arcade_cabinet(uint8_t *ram);
