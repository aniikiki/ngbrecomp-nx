/* Compare the accelerated prefix with one guest poll and one scalar
 * load at a time, including the exact stop on a page or ticket boundary. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "span_gate.h"

typedef struct { uint32_t u[4]; } RecompXmm;
static uint32_t reg_ends[1<<20], ngb_poll_mask, ngb_pending_dpcs;
static uint64_t ngb_guest_polls;
static uint8_t storage[8*4096], *ngb_fast_ram = storage;
static uintptr_t scalar_exit(uint32_t va, unsigned n) { (void)va; (void)n; __builtin_trap(); }
/* Keep addresses dynamic and trace every slow access, including aliases. */
static int ngb_static_image_span(uint32_t va, size_t n) { (void)va; (void)n; return 0; }
static unsigned reads, writes;
static uint32_t slow_address;
static void ngb_vector_read_slow(uint32_t va, uint32_t *out) {
    ++reads;
    slow_address = va;
    memcpy(out, storage + (va & 0x7fffffffu), 16);
}
static void ngb_vector_write_slow(uint32_t va, const uint32_t *in) {
    ++writes;
    slow_address = va;
    memcpy(storage + (va & 0x7fffffffu), in, 16);
}
#include "game_spans.h"

static void check_vectors(void) {
    const uint32_t pages[] = {0, 2, 0x7ffff, 0x80002, 0xfffff};
    const uint32_t tags[] = {0, 4090, 4091, 4092, 4093};
    const RecompXmm value = {{0x7fa54321u, 0x80000000u, 0, 0xff803f80u}};
    for (size_t i = 0; i < sizeof pages / sizeof *pages; ++i) {
        uint32_t pg = pages[i], base = pg << 12;
        for (size_t j = 0; j < sizeof tags / sizeof *tags; ++j) {
            reg_ends[pg] = tags[j] ? base + tags[j] : 0;
            for (unsigned off = 0; off < 4096; ++off) {
                uint32_t va = base + off;
                for (unsigned width = 1; width <= 64; ++width)
                    assert(ngb_reg_span(reg_ends, va, width) == (tags[j] && off + width <= 4096));
                if ((pg & 0x7ffff) != 2) continue;
                uint8_t *p = storage + (va & 0x7fffffffu);
                memset(p - 1, 0x55, 18);
                reads = writes = 0;
                unsigned slow = !tags[j] || off + 16 > 4096;
                XMM_STORE(va, value);
                assert(!reads && writes == slow && (!slow || slow_address == va));
                assert(!memcmp(p, &value, 16) && p[-1] == 0x55 && p[16] == 0x55);
                slow_address = 0;
                RecompXmm v = XMM_MEM(va);
                assert(reads == slow && writes == slow && (!slow || slow_address == va));
                assert(!memcmp(&v, &value, 16));
            }
        }
        reg_ends[pg] = 0;
    }
    puts("Span checks passed for 1..64 bytes and 40960 vector read/write pairs");
}

static uint32_t seed=1847;
static uint32_t rnd(void) { return seed=seed*1664525u+1013904223u; }
static uint32_t load(uint32_t address) {
    uint32_t n;
    memcpy(&n, ngb_fast_ram+(address&0x7fffffff), sizeof n);
    return n;
}
static void put(uint32_t address,uint32_t n) {
    memcpy(ngb_fast_ram+(address&0x7fffffff), &n, sizeof n);
}

static void compare(uint32_t start, uint32_t target) {
    uint32_t expected=start;
    uint64_t count=ngb_guest_polls;
    if (!(ngb_poll_mask & (ngb_poll_mask+1)) && !ngb_pending_dpcs) {
        while (expected && ((count+1)&ngb_poll_mask)) {
            unsigned block=expected>>12;
            uint32_t end=reg_ends[block];
            if (end < (block<<12)+4090 || end > (block<<12)+4093 ||
                expected%4096>4080 || load(expected+12)>=target) break;
            uint32_t next=load(expected+4);
            if (!next) break;
            expected=next;
            ++count;
        }
    }
    uint32_t actual=skip_model_nodes(start,target);
    assert(expected==actual && count==ngb_guest_polls);
}

int main(void) {
    check_vectors();
    const uint32_t targets[]={0,1,2,10,24,98,196,400,UINT32_MAX};
    for(unsigned i=0;i<131072;++i) {
        for (unsigned j=0;j<8;++j) {
            uint32_t end=(j<<12)+4090+(rnd()>>30);
            reg_ends[j]=rnd()%31 ? end:0;
            reg_ends[j|0x80000]=rnd()%19 ? end|0x80000000u:0;
        }
        const uint32_t top=7*4096+((i%9==0)?4080:rnd()%4081);
        unsigned defect=rnd()%160;
        for (unsigned j=0;j<160;++j) {
            uint32_t a=top-j*84;
            uint32_t next=(a-84)|(rnd()&0x80000000u), key=j;
            if (j==159 || (j==defect && i%4==0)) next=0;
            if (j==defect && i%4==1) next=0xfffffff0u;
            if (j==defect && i%4==2) key=UINT32_MAX;
            put(a+4,next); put(a+12,key);
        }
        ngb_guest_polls=i%13 ? (uint64_t)rnd()<<32|rnd() : UINT64_MAX-(i%37);
        ngb_pending_dpcs=i%67==0;
        ngb_poll_mask=i%23 ? (1u<<(i%11))-1:0x59u;
        if (i%31==0) ngb_poll_mask=UINT32_MAX;
        compare(top|(rnd()&0x80000000u),targets[i%9]);
    }
    ngb_guest_polls=0; ngb_poll_mask=63; ngb_pending_dpcs=0;
    compare(0,1); compare(UINT32_MAX,1);
    for(unsigned b=0;b<256;++b) {
        unsigned parity=1;
        for (unsigned k=b&0x44;k;k>>=1) parity^=k&1;
        assert(parity==(((b^(b>>4))&4)==0));
    }
    puts("Model lookup prefixes: 131074 cases, 256 parity bytes passed");
}
