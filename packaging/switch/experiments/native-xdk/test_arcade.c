/* Test the original board with the same menu and pad entry points as the
 * player. Keep audio and video in memory and drive time without sleeping. */
#include "machine.h"
#include "player.h"
#include "scanout.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const char *disc;
static unsigned opened, jp, input, shown, submitted, audible, resumed;
static int missing, stop, blank;
static uint32_t pixels[NGB_SCAN_W * NGB_SCAN_H];
static uint64_t now;

FILE *ngb_open_arcade_image(int japanese)
{
    char name[4096];
    jp = japanese;
    opened++;
    if (missing) return NULL;
    int n = snprintf(name, sizeof name, "%s/%s", disc, jp ? "NinjaTomoe.xbe" : "NinjaTrilogy.xbe");
    assert(n > 0 && (size_t)n < sizeof name);
    FILE *f = fopen(name, "rb");
    assert(f);
    return f;
}

int ngb_stop_requested(void) { return stop; }
uint64_t ngb_elapsed_ns(void) { return now += 17000000; }
void ngb_resume_guest_clock(uint64_t suspended) { assert(suspended > 0); resumed++; }
int ngb_scanout_is_blank(void) { return blank; }
void ngb_scanout_blank(int value) { blank = value; }
uint32_t *ngb_scanout_movie_buffer(void) { return pixels; }
void ngb_pcm_flush(unsigned stream) { assert(stream < 2); }
void ngb_pcm_submit(unsigned stream, const int16_t *pcm, unsigned count)
{
    assert(!stream && pcm && count == ARCADE_SAMPLES);
    submitted++;
    for (unsigned i = 0; i < count * 2; ++i) audible |= pcm[i] != 0;
}

unsigned ngb_arcade_pad(void)
{
    unsigned t = input++;
    assert(t < 1800);
    if (missing) return t == 4 ? 0x200 : 0;
    if (t < 4) return 0x100; /* A held from the options screen */
    if (t >= 531 && t < 546) return 0x800;
    if (t >= 791 && t < 806) return 0x100;
    if (t == 1280 || t == 1460) return 16;
    if (t == 1283) return 0x800;
    if (t == 1464) return 0x200;
    return t > 1000 ? 8 : 0;
}

void ngb_scanout_publish_movie(void)
{
    assert(!blank);
    shown++;
    if (submitted != 701 && submitted != 1251) return;
    /* Sample each original pixel once, including the top and bottom lines.
     * The two titles differ. After coin and start, both show the first round. */
    uint32_t hash = 0;
    for (unsigned y = 0; y < ARCADE_H; y++) {
        unsigned row = (y * NGB_SCAN_H + ARCADE_H - 1) / ARCADE_H;
        for (unsigned x = 0; x < ARCADE_W; x++) {
            unsigned col = 90 + (x * 540 + ARCADE_W - 1) / ARCADE_W;
            hash = hash * 33 + pixels[row * NGB_SCAN_W + col];
        }
    }
    if (submitted == 701) assert(hash == (jp ? 0x4c247f23 : 0x2d431433));
    else assert(hash == 0x5557448f);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    disc = argv[1];
    FILE *f = ngb_open_arcade_image(0);
    assert(arcade_open(f, 1, 2, 3, NULL) == ARCADE_INVALID);
    fclose(f);
    arcade_close();
    f = ngb_open_arcade_image(0);
    stop = 1;
    assert(arcade_open(f, 0, 2, 3, ngb_stop_requested) == ARCADE_STOPPED);
    fclose(f);
    arcade_close();
    stop = 0;
    opened = 0;
    uint8_t *ram = calloc(1, 0x4000000);
    assert(ram);
    uint32_t *options = (uint32_t *)(ram + 0x800000);
    options[3] = 2;
    options[6] = 3;
    uint32_t *pressed = (uint32_t *)(ram + 0xd219a8);
    *pressed = 0x300;
    assert(!ngb_arcade_options(ram, 0x800000, 0));
    assert(!opened);
    *pressed = 0x100;
    for (unsigned i = 0; i < 2; ++i) {
        ram[0xdb9890] = !i;
        blank = 1;
        input = shown = submitted = audible = 0;
        assert(ngb_arcade_options(ram, 0x800000, 0));
        assert(jp == i && resumed == i + 1 && blank);
        assert(audible && submitted > 1400 && shown == submitted + 3);
        assert(ram[0xdb9568] == 2 && ram[0xdb9569] == 3);
    }
    missing = 1;
    input = shown = submitted = 0;
    ngb_arcade_cabinet(ram);
    assert(shown == 2 && !submitted && resumed == 3 && blank);
    free(ram);
    puts("Arcade: both regions, controls, audio, pause, resume, exit, invalid/missing disc and cancellation passed");
}
