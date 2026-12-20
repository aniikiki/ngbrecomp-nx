#pragma once

#include <stdio.h>
#include <sys/stat.h>

#define NGB_RUNTIME_DIR "sdmc:/switch/ngb-runtime/"
#define NGB_LOG_DIR NGB_RUNTIME_DIR "logs"

static inline FILE *ngb_open_error_log(void)
{
    mkdir(NGB_LOG_DIR, 0777);
    return fopen(NGB_LOG_DIR "/error.log", "a");
}
