/* Build on a Linux host with the generated runtime headers, from the repository root.
 * gcc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Ipackaging/switch/runtime \
 *    -Ibuild/switch-runtime/gen -Ixboxrecomp/src packaging/switch/experiments/native-xdk/test_quiet_poll.c \
 *    -lm -o /tmp/test_quiet_poll && /tmp/test_quiet_poll
 *
 * Use the actual worker, timer and device state so changes in any of the
 * service conditions exercise the same fast path as the runtime. No title runs.
 */
#define _POSIX_C_SOURCE 200809L
#define NGB_NATIVE_XDK 1
#define NGB_DIRECT3D 1
#include <assert.h>
#include <time.h>
#include <stdint.h>

static uint64_t first, last;
static unsigned reads;
static int test_clock(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    uint64_t ns = reads++ ? last : first;
    ts->tv_sec = ns / 1000000000;
    ts->tv_nsec = ns % 1000000000;
    return 0;
}

#define clock_gettime test_clock
#include "runtime.c"
#include "ohci_boot.c"
#include "audio_boot.c"
#include "timers.c"
#undef clock_gettime

unsigned ngb_pending_disc_reads;
int ngb_scene_active;
uint16_t ngb_fast_page_bytes[1u << 20];
unsigned char *ngb_fast_ram, **ngb_guest_banks[64];
uint8_t *ngb_contiguous_pages[32768];
uint8_t ngb_vertex_dirty[32768], ngb_texture_dirty[32768], ngb_target_pages[32768];
static uint8_t low[0xa000], high[4096];
static int draw_due;

uint32_t ngb_file_wait_status(uint32_t handle) { (void)handle; abort(); }
int ngb_d3d_poll_quiet(uint64_t until)
{
    assert(until == first + 10000 - start_ns);
    return !draw_due;
}

static int probe(unsigned ticket)
{
    reads = 0;
    return quiet_poll(ticket);
}

int main(void)
{
    ngb_fast_ram = low;
    ngb_fast_page_bytes[8] = ngb_fast_page_bytes[9] = 4096;
    g_fs_base = 0x8000;
    usb_interrupt = apu_interrupt = ac97_interrupt = 1;
    start_ns = 1000000000;
    first = last = start_ns + 800000000;
    frame_epoch = first - start_ns;
    regs[CONTROL / 4] = 0x80;
    scanning_ports = true;
    ngb_timers_reset();
    last_idle_scan_frame = last_audio_frame = 1200;
    assert(probe(64) && reads == 1);
    assert(probe(256) && reads == 2);

    /* An input change, an IRQ or an enqueued DPC needs even a short poll. */
    ngb_ohci_pad_present(1);
    assert(!probe(64));
    regs[PORT1 / 4] = 1;
    frame_epoch -= 1000000;
    assert(!probe(64));
    frame_epoch += 1000000;
    ac97[0x130] = 1;
    assert(!probe(64) && !probe(256));
    ac97[0x130] = 0;
    apu_config[NV_PAPU_IEN / 4] = 3;
    apu_config[NV_PAPU_ISTS / 4] = 2;
    assert(!probe(64) && !probe(256));
    apu_config[NV_PAPU_ISTS / 4] = 0;
    ngb_pending_dpcs = 1;
    assert(!probe(64));
    ngb_pending_dpcs = 0;
    assert(probe(64) && probe(256));

    /* No early acknowledgement or dirty notification from a speculative read. */
    uint32_t page = RAM_BYTES, command = 3;
    ngb_scene_active = 1;
    unsigned i = page >> 12;
    ngb_contiguous_pages[i] = high;
    apu_config[NV_PAPU_GPSADDR / 4] = 0x9000;
    dsp_words[0][NV_PAPU_GPRST / 4] = NV_PAPU_GPRST_GPDSPRST;
    memcpy(low + 0x9000, &page, 4);
    assert(!probe(256) && !ngb_texture_dirty[i] && !ngb_vertex_dirty[i]);
    ngb_texture_dirty[i] = ngb_vertex_dirty[i] = 1;
    assert(probe(256));
    memcpy(high + 0x810, &command, 4);
    assert(!probe(256) && !memcmp(high + 0x810, &command, 4));
    memset(high + 0x810, 0, 4);
    ngb_target_pages[i] = 1;
    assert(!probe(256));
    ngb_target_pages[i] = 0;

    /* Use the same expiration boundary as a full service, in 100 ns units. */
    thread_count = 2;
    workers[1].waiting = workers[1].wait_named = 1;
    workers[1].wait_until = first / 100 + 101;
    assert(probe(256) && skipped_event_waits == 1);
    --workers[1].wait_until;
    assert(!probe(256) && skipped_event_waits == 1);
    assert(next_worker(first / 100 + 100) == 1);
    ++workers[1].wait_until;
    events[0].signalled = 1;
    assert(!probe(256));
    events[0].signalled = 0;
    last = first + 10001;
    assert(!probe(256) && skipped_event_waits == 1);
    last = first;
    draw_due = 1;
    assert(!probe(256));
    draw_due = 0;
    assert(probe(256));
    assert(ngb_timer_initialize(0x9000) == 0);
    assert(ngb_timer_arm(0x9000, first / 100, 100, 0, 0) == 0);
    assert(!probe(256));
    return 0;
}
