#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va, ngb_poll_mask, ngb_pending_dpcs;
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t ends[1 << 20];
static uint8_t ram[0x1100000] __attribute__((aligned(64)));
static uint8_t *pages[16384];
uint8_t **ngb_guest_banks[64] = {[0] = pages, [32] = pages};

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
void ngb_checkpoint(unsigned va) { (void)va; abort(); }
void *ngb_gate_ngb_guest_high_vector(unsigned address) { (void)address; return NULL; }


#define DECL(id) extern void ngb_original_##id(void), ngb_reg_sub_##id(void)
DECL(0003C3D0);
DECL(00015F10);
DECL(002E5820);
#define ROW(id) {#id,{ngb_original_##id, ngb_reg_sub_##id}}
static const struct { const char *name; Call entry[2]; } tests[] = {
    ROW(0003C3D0), ROW(00015F10), ROW(002E5820)
};

static void put(uint8_t *p, unsigned n, uint32_t x) { memcpy(p + n, &x, 4); }

enum { ACTOR = 0x4b4e50, DATA = 0x1020f00 };
static unsigned slot(unsigned n) { return (n * 61535u) & 255u; }

struct result {
    uint8_t regs[512], frame[96], data[320], area[64], controls[640], work[64], output, flags[5][16];
    uint32_t ring[32], last, events;
    uint64_t polls, entries;
};
uint32_t due;
static void input(unsigned op, unsigned n, unsigned sp) {
    memset(g_regs, n, 512);
    memset(ngb_reg_recent, n, sizeof ngb_reg_recent);
    memset(ram + sp - 64, n, 96);
    memset(ram + DATA, n, 320);
    memset(ram + 0x47a550, n, 64);
    memset(ram + 0xdb9c60, n, 640);
    memset(ram + 0xdba5c0, n, 64);
    ngb_poll_mask = n % 73 ? 63 : 3;
    ngb_pending_dpcs = n % 157 == 0;
    ngb_guest_polls = n;
    ngb_reg_entries = 51 + n;
    due = 0;
    put(g_regs, 12, sp);
    if (op == 0) {
        put(g_regs, 24, n%101 == 0 ? 0 : ACTOR);
        ram[ACTOR + 0x278e] = n%17 == 0;
        ram[ACTOR + 0x27f0] = n%37 ? n%32 : 32;
        ram[sp+4] = n % 19;
        unsigned cnt = n%7 ? n%12 : (n%43);
        unsigned want = n%3 ? n%17 : n%67;
        for (unsigned j=0;j<cnt;j++){
            put(ram,0x421cf8+8*j, (n<<16) | j);
            uint32_t address = DATA + 67 + n%5;
            if(n%13==0)address = DATA + 222;
            if(n%31==0)address = sp - 8;
            if(n%11==0)address |= 0x80000000u;
            put(ram,0x421cfc+8*j,address);
            if(n%4==0 && ram[sp+4]<17 && n%31)put(ram,(address&0x7fffffff)+ram[sp+4]*4,0);
        }
        put(ram,0x421cf8+8*cnt,65535);
        put(ram,ACTOR + 0x2774, want);
        uint32_t hdr = DATA + (n&7);
        if (n%5) hdr |= 0x80000000u;
        put(ram, ACTOR + 0x26d8, n%41 ? hdr : 0);
        put(ram, (hdr & 0x7fffffffu)+24, 0x20);
        uint32_t base = DATA+144+(n&7);
        if (n%29 == 0) base = DATA + 251;
        if (n%11) base |= 0x80000000u;
        put(ram, (hdr & 0x7fffffffu)+48, n%23 ? base : 0);
        put(ram, base & 0x7fffffffu, ~0u);
    } else if (op == 2) {
        unsigned owner = slot(n);
        ram[sp+4] = owner;
        ram[0x92eee6 + 0x2f0*owner] = n;
        for (unsigned j = 0; j < 5; ++j) {
            uint8_t *g = ram + 0x554e50 + 0x6030*j;
            g[0x601e] = n % 7 ? j < 2 : n & (1<<j);
            put(g, 0x601a, n % 7 ? (j ? 11 : 2) : (n+j)%16);
            for (unsigned i=0; i<16; ++i) {
                uint8_t *item = g + i*96;
                item[0x5a] = (i+j+n)&1;
                item[0x5d] = i+j;
                put(item, 0x54, 0);
            }
        }
    }
}
static void snapshot(struct result *s, unsigned sp, unsigned n) {
    memcpy(s->regs, g_regs, sizeof s->regs);
    memcpy(s->frame, ram+sp-64, sizeof s->frame);
    memcpy(s->area, ram+0x47a550, sizeof s->area);
    memcpy(s->controls, ram+0xdb9c60, sizeof s->controls);
    memcpy(s->work, ram+0xdba5c0, sizeof s->work);
    memcpy(s->data, ram+DATA, sizeof s->data);
    memcpy(s->ring, ngb_reg_recent, sizeof s->ring);
    s->last = ngb_reg_current_va; s->events = due;
    s->entries = ngb_reg_entries; s->polls = ngb_guest_polls;
    s->output = ram[0x92eee6+0x2f0*slot(n)];
    for(unsigned j=0; j<5; ++j) for(unsigned i=0;i<16;++i)
        s->flags[j][i] = ram[0x554e50+0x6030*j+96*i+0x5a];
}

int main(void) {
    for (unsigned i=8; i<sizeof ram/4096; ++i) {
        ngb_fast_page_bytes[i]=ngb_fast_page_bytes[i|0x80000]=4096;
        pages[i]=ram+(i<<12);
        ends[i]=(i<<12)+4093;
        ends[i|0x80000]=ends[i]|0x80000000u;
    }
    static struct result res[2];
    for (unsigned op=0;op<3;++op) {
        for (unsigned n=0;n<120000;++n) {
            unsigned sp= n%89?0x1010300+(n&15):0x1010010;
            for (unsigned j=0;j<2;j++) {
                input(op,n,sp);
                call_bounds(tests[op].entry[j],ram,ends);
                snapshot(&res[j],sp,n);
            }
            if(memcmp(res,res+1,sizeof *res)) {
                uint8_t *a=(uint8_t*)&res[0], *b=(uint8_t*)&res[1];
                unsigned off=0;while(a[off]==b[off])++off;
                fprintf(stderr,"%s test %u at %u %02x <> %02x\n",tests[op].name,n,off,a[off],b[off]);
                return 1;
            }
        }
        printf("%s passed 120000 cases\n",tests[op].name);
    }
    return 0;
}
