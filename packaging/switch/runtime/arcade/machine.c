/* The retail arcade emulates its own board. Run its machine constructor and
 * scheduler directly, replacing only the surrounding Xbox host services. */
#include "machine.h"
#include <stdlib.h>
#include <string.h>
#include "guest.h"
#include "arcade_table.inc"

RecompRegs arcade_regs;
ptrdiff_t arcade_offset;
enum { HEAP = 0x400000, PCM = 0x700000, STACK = 0x7ff000, LAST_CALL = 0x4b800 };
static void (**dispatch)(void);
static uint32_t heap, board, controls;
static jmp_buf escape;

_Noreturn void arcade_fault(void) { longjmp(escape, 1); }

void arcade_call(uint32_t address)
{
    if (address >= LAST_CALL || !dispatch[address]) arcade_fault();
    dispatch[address]();
}

uint32_t arcade_in(uint32_t port, int width) { (void)port; (void)width; arcade_fault(); }
void arcade_out(uint32_t port, uint32_t value, int width)
{
    (void)port; (void)value; (void)width;
    arcade_fault();
}

/* All allocations belong to the same board. Reset the arena on exit. */
void sub_000666D7(void)
{
    uint32_t size = MEM32(esp + 4);
    if (size > PCM - heap) arcade_fault();
    eax = heap;
    heap += (size + 31) & ~31u;
    esp += 4;
}
void sub_000666EE(void) { sub_000666D7(); }
void sub_0006662C(void) { esp += 4; }
void sub_000666E9(void) { esp += 4; }

/* CRT floor and x87 pow used to build the board's sound tables. */
void sub_000666FC(void)
{
    g_fp_top = (g_fp_top - 1u) & 7;
    g_fp_stack[g_fp_top] = floor(MEMD(esp + 4));
    esp += 4;
}
void sub_00067728(void)
{
    double exponent = g_fp_stack[g_fp_top];
    g_fp_top = (g_fp_top + 1u) & 7;
    g_fp_stack[g_fp_top] = pow(g_fp_stack[g_fp_top], exponent);
    esp += 4;
}

/* These offsets are paired with the compiled guest. Check the three sections
 * used by the board before following any pointers, including the ROM tables.
 * The XBE header and unrelated XDK sections do not participate in the CRC. */
static int load_image(FILE *file, int japanese)
{
    static const struct { uint32_t offset, address, size; } sections[] = {
        {0x01000, 0x11000, 0x5c2d0}, {0x7d000, 0x8d7e0, 0x2c5c}, {0x80000, 0x90440, 0x290c50}
    };
    char tag[4];
    if (!file || fread(tag, 1, 4, file) != 4 || memcmp(tag, "XBEH", 4)) return 0;
    uint32_t table[256], crc = ~0u;
    for (unsigned i = 0; i < 256; i++) {
        uint32_t v = i;
        for (int j = 0; j < 8; j++) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
        table[i] = v;
    }
    for (unsigned i = 0; i < sizeof sections / sizeof sections[0]; i++) {
        unsigned char *dst = (unsigned char *)XBOX_PTR(sections[i].address);
        size_t n = sections[i].size;
        if (fseek(file, sections[i].offset, SEEK_SET) || fread(dst, 1, n, file) != n) return 0;
        for (size_t j = 0; j < n; j++) crc = (crc >> 8) ^ table[(crc ^ dst[j]) & 255];
    }
    return ~crc == (japanese ? 0xbd798b01u : 0x0b2d3505u);
}

void arcade_close(void)
{
    free(dispatch);
    free((void *)arcade_offset);
    dispatch = NULL;
    arcade_offset = 0;
    board = 0;
}

static void tick(void)
{
    esp -= 8;
    MEMD(esp) = 1.0 / 60.0;
    PUSH32(esp, MEM32(board + 4));
    PUSH32(esp, 0);
    sub_00023DD0();
    esp += 12;
    MEM32(board + 0x64) = 0;
    if (esp != STACK) arcade_fault();
}

int arcade_open(FILE *file, int japanese, unsigned difficulty, unsigned lives, int (*stop)(void))
{
    arcade_close();
    if (!file) return ARCADE_INVALID;
    if (setjmp(escape)) return ARCADE_FAILED;
    arcade_offset = (ptrdiff_t)calloc(1, ARCADE_RAM + 16);
    dispatch = calloc(LAST_CALL, sizeof *dispatch);
    if (!arcade_offset || !dispatch) return ARCADE_FAILED;
    if (!load_image(file, japanese)) return ARCADE_INVALID;
    for (size_t i = 0; i < sizeof entries / sizeof entries[0]; i++)
        if (entries[i].address < LAST_CALL) dispatch[entries[i].address] = entries[i].fn;

    memset(&arcade_regs, 0, sizeof arcade_regs);
    g_fp_control_word = 0x27f;
    heap = HEAP;
    controls = 0;
    esp = STACK;
    eax = 48000;
    PUSH32(esp, 0);
    sub_00026080();
    board = eax;
    if (!board || esp != STACK) return ARCADE_FAILED;
    /* Same DIP tables and clamps as the retail front end at 0x279a0. */
    difficulty = difficulty < 1 ? 1 : difficulty > 4 ? 4 : difficulty;
    lives = lives < 2 ? 2 : lives > 5 ? 5 : lives;
    MEM8(board + 0x68) = MEM8(0x8fe27 + difficulty) | MEM8(0x8fe2a + lives) | 1;
    /* The guest suppresses display and input until its power-on self-test
     * completes. Advance exactly those ticks without presenting empty frames. */
    for (unsigned n = 0; !MEM32(board + 0x94); n++) {
        if (stop && stop()) return ARCADE_STOPPED;
        if (n == 1200) return ARCADE_FAILED;
        tick();
    }
    uint32_t sound = MEM32(board + 12);
    MEM32(sound + 0x2208c) = MEM32(sound + 0x22090) = 0;
    return ARCADE_READY;
}

int arcade_step(unsigned buttons, ArcadeFrame *frame)
{
    if (!board) return ARCADE_FAILED;
    if (setjmp(escape)) return ARCADE_FAILED;
    /* Retail 1P layout. Y adds credit, A also serves as the 1P start button. */
    static const struct { unsigned mask, id; } keys[] = {
        {1,15}, {2,16}, {4,13}, {8,14}, {0x400,17}, {0x100,18}, {0x200,19},
        {0x800,1}, {0x100,5}
    };
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (!((controls ^ buttons) & keys[i].mask)) continue;
        eax = MEM32(board + 8);
        ecx = keys[i].id;
        PUSH32(esp, 0);
        if (buttons & keys[i].mask) sub_00024370();
        else sub_00024740();
    }
    controls = buttons;
    tick();
    PUSH32(esp, ARCADE_SAMPLES);
    PUSH32(esp, PCM);
    PUSH32(esp, MEM32(board + 12));
    PUSH32(esp, 0);
    sub_00025BF0();
    uint32_t video = MEM32(board);
    uint32_t pixels = MEM32(video + 0x34);
    if (esp != STACK || MEM32(video + 0x10) != ARCADE_W || MEM32(video + 0x14) != ARCADE_H ||
        MEM32(video + 0x1c) != 4 * ARCADE_W || !pixels || pixels > ARCADE_RAM - 4 * ARCADE_W * ARCADE_H)
        return ARCADE_FAILED;
    frame->pixels = (const uint32_t *)XBOX_PTR(pixels);
    frame->stereo = (const int16_t *)XBOX_PTR(PCM);
    return ARCADE_READY;
}
