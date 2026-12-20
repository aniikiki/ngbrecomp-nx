/* Synchronous hand-off: no Xbox resources are torn down while the independent
 * board owns the worker. The frontend keeps sampling pads and presenting. */
#include "machine.h"
#include "player.h"
#include "audio_output.h"
#include "files.h"
#include "ohci_boot.h"
#include "runtime.h"
#include "scanout.h"
#include "../../../../src/launcher_font.h"
#include <string.h>
#ifdef __SWITCH__
#include <switch/kernel/svc.h>
extern int ngb_settings_standard_aspect(void);
#else
#include <time.h>
#endif

enum { START = 0x10, A = 0x100, B = 0x200, Y = 0x800, FACE = 0xf30 };

static void sleep_ns(uint64_t ns)
{
#ifdef __SWITCH__
    svcSleepThread(ns);
#else
    struct timespec duration = {0, (long)ns};
    nanosleep(&duration, NULL);
#endif
}

static void label(uint32_t *dst, unsigned y, const char *text)
{
    unsigned width = 0;
    for (const char *p = text; *p; ++p) width += launcher_font_w[*p - 32];
    if (width > NGB_SCAN_W || y + 32 > NGB_SCAN_H) return;
    unsigned x = (NGB_SCAN_W - width) / 2;
    for (; *text; ++text) {
        unsigned c = *text - 32, w = launcher_font_w[c];
        const uint8_t *glyph = launcher_font_px + launcher_font_off[c];
        for (unsigned j = 0; j < 32; ++j)
            for (unsigned i = 0; i < w; ++i)
                dst[(y+j)*NGB_SCAN_W+x+i] = 0xff000000u | glyph[j*w+i] * 0x10101u;
        x += w;
    }
}

static void notice(const char *line, const char *hint)
{
    uint32_t *dst = ngb_scanout_movie_buffer();
    memset(dst, 0, NGB_SCAN_W * NGB_SCAN_H * sizeof *dst);
    label(dst, 198, line);
    label(dst, 250, hint);
    ngb_scanout_publish_movie();
}

static void present(const ArcadeFrame *frame, unsigned width, int paused)
{
    uint32_t *dst = ngb_scanout_movie_buffer();
    unsigned border = (NGB_SCAN_W - width) / 2;
    for (unsigned y = 0; y < NGB_SCAN_H; ++y) {
        const uint32_t *src = frame->pixels + (y * ARCADE_H / NGB_SCAN_H) * ARCADE_W;
        memset(dst, 0, border * sizeof *dst);
        memset(dst + border + width, 0, border * sizeof *dst);
        for (unsigned x = 0; x < width; ++x) {
            unsigned p = src[x * ARCADE_W / width];
            uint32_t channels = ((p & 15) << 16) | ((p & 0xf0) << 4) | ((p >> 8) & 15);
            uint32_t rgb = channels * 17;
            dst[border + x] = 0xff000000u | (paused ? (rgb >> 1) & 0x7f7f7f : rgb);
        }
        dst += NGB_SCAN_W;
    }
    if (paused) {
        dst -= NGB_SCAN_W * NGB_SCAN_H;
        memset(dst + 176*NGB_SCAN_W, 0, 128*NGB_SCAN_W*sizeof *dst);
        label(dst, 184, "PAUSED");
        label(dst, 224, "+  Resume      B  Exit arcade");
        label(dst, 264, "Y  Insert coin      A  Start");
    }
    ngb_scanout_publish_movie();
}

static void release_buttons(void)
{
    while (!ngb_stop_requested() && (ngb_arcade_pad() & FACE)) sleep_ns(4000000);
}

static void play(int japanese, unsigned difficulty, unsigned lives)
{
    const uint64_t begin = ngb_elapsed_ns();
    int blank = ngb_scanout_is_blank();
    ngb_scanout_blank(0);
    ngb_pcm_flush(0);
    ngb_pcm_flush(1);
    notice("Arcade Ninja Gaiden", "Y  Insert coin      A  Start      +  Pause");
    FILE *file = ngb_open_arcade_image(japanese);
    int status = arcade_open(file, japanese, difficulty, lives, ngb_stop_requested);
    if (file) fclose(file);

    /* 4:3 on either the standard or anamorphic 720x480 output. */
    unsigned width = 540;
#ifdef __SWITCH__
    if (ngb_settings_standard_aspect()) width = NGB_SCAN_W;
#endif
    unsigned previous = ngb_arcade_pad(), blocked = previous & FACE;
    int paused = 0;
    ArcadeFrame frame = {0};
    uint64_t deadline = ngb_elapsed_ns();
    while (status == ARCADE_READY && !ngb_stop_requested()) {
        unsigned held = ngb_arcade_pad();
        blocked &= held;
        held &= ~blocked;
        unsigned pressed = held & ~previous;
        previous = held;
        if (paused) {
            if (pressed & B) break;
            if (!(pressed & (START | Y))) {
                sleep_ns(4000000);
                continue;
            }
            paused = 0;
            blocked |= held & FACE;
            held &= ~blocked;
            deadline = ngb_elapsed_ns();
        } else if ((pressed & START) && frame.pixels) {
            paused = 1;
            ngb_pcm_flush(0);
            present(&frame, width, 1);
            continue;
        }
        status = arcade_step(held, &frame);
        if (status != ARCADE_READY) break;
        ngb_pcm_submit(0, frame.stereo, ARCADE_SAMPLES);
        present(&frame, width, 0);
        deadline += 16666667;
        uint64_t now = ngb_elapsed_ns();
        if (now < deadline) sleep_ns(deadline - now);
        else if (now - deadline > 16666667) deadline = now;
    }
    arcade_close();
    ngb_pcm_flush(0);
    if (status == ARCADE_INVALID || status == ARCADE_FAILED) {
        notice(status == ARCADE_FAILED ? "Arcade unavailable" :
               japanese ? "Check disc/NinjaTomoe.xbe" : "Check disc/NinjaTrilogy.xbe",
               "B  Return");
        release_buttons();
        while (!ngb_stop_requested() && !(ngb_arcade_pad() & B)) sleep_ns(4000000);
    }
    release_buttons();
    ngb_scanout_blank(blank);
    ngb_resume_guest_clock(ngb_elapsed_ns() - begin);
}

/* The arcade options screen normally starts a 30-frame fade, then destroys
 * the running title. Accept only the same confirm edges, before that fade.
 * Returning zero to the screen's owner takes its ordinary Back path. */
int ngb_arcade_options(uint8_t *ram, uint32_t menu, uint32_t pad)
{
    if (pad >= 4 || !menu || (menu & 3) || menu > 0x4000000 - 0x1c) return 0;
    uint32_t *options = (uint32_t *)(ram + menu);
    uint32_t pressed = *(uint32_t *)(ram + 0xd219a8 + pad * 0x78);
    if (options[2] || (pressed & 0x220) || !(pressed & 0x110)) return 0;
    ram[0xdb9568] = options[3];
    ram[0xdb9569] = options[6];
    play(!*(uint32_t *)(ram + 0xdb9890), options[3], options[6]);
    return 1;
}

void ngb_arcade_cabinet(uint8_t *ram)
{
    play(!*(uint32_t *)(ram + 0xdb9890), 0, 0);
}
