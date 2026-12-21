/* Headless player test with the retail streams, pad edge detector and PCM
 * mixer. Only the clock, title caption slot and GPU textures are simulated. */
#include "opening_movie.c"
#include "audio_output.inc"
#include <assert.h>
#include <dirent.h>

enum { START=16, A=256, STACK=0x8000 };
static uint8_t ram[0x1000000];
static uint32_t textures[2][720*480], screen[720*480];
static unsigned skip, intro, active, waits, outputs;
static bool press_on_logo;
static uint64_t now, blocks;

uintptr_t ngb_guest_pointer(uint32_t addr, size_t n)
{
    assert((uint64_t)addr+n<=sizeof ram);
    return (uintptr_t)(ram+addr);
}
uint64_t ngb_elapsed_ns(void) { return now; }
int ngb_stop_requested(void) { return 0; }
void ngb_graphics_wait_until(uint64_t t)
{
    int16_t samples[1024];
    assert(now<=t);
    while (blocks<t*48000/512000000000ull) {
        ngb_pcm_render(samples,512);
        blocks++;
    }
    now=t;
}
/* Startup logos use nanosleep instead of the guest's cooperative wait.
 * Advance the same mixer clock for both players. */
int __wrap_nanosleep(const struct timespec *delay, struct timespec *remaining)
{
    (void)remaining;
    assert(!delay->tv_sec && delay->tv_nsec>0 && delay->tv_nsec<=8000000);
    ngb_graphics_wait_until(now+delay->tv_nsec);
    return 0;
}
FILE *ngb_open_disc_movie(const char *name)
{
    char path[256];
    snprintf(path,sizeof path,"game_files/movie/%s",name);
    return fopen(path,"rb");
}
int ngb_d3d_native_enabled(void) { return 1; }
void ngb_scene_begin_prologue(void) { assert(!active); active=1; }
void ngb_scene_end_prologue(void) { assert(active); active=0; }
void ngb_direct_wait_texture(uint32_t id)
{
    assert(id==prologue_texture(waits%2));
    ++waits;
}
uint8_t *ngb_direct_lock_prologue_texture(uint32_t id, unsigned w, unsigned h, int *pitch)
{
    assert(w==720 && h==480 && active);
    assert(id==prologue_texture(0) || id==prologue_texture(1));
    *pitch=720*4;
    return (uint8_t *)textures[id==prologue_texture(1)];
}
int ngb_settings_skip_intro(void) { return intro; }
int ngb_switch_setting(unsigned k) { return k==34 && skip; }
uint32_t *ngb_scanout_movie_buffer(void) { return screen; }
static void pad(unsigned buttons) { ngb_ohci_pad_sample(buttons,0,0,0,0); }
void ngb_scanout_publish_movie(void) { ++outputs; if (press_on_logo) pad(A); }

static void check_movie_pcm(void)
{
    /* Cross the 32-bit cursor boundary, then leave both a published and
     * an unpublished sample behind when skipping to the next movie. */
    const int16_t samples[]={11,11,22,22,33,33,44,44,55,55};
    int16_t out[8];
    queues[1].read=queues[1].write=UINT32_MAX-2;
    uint32_t origin=ngb_pcm_movie_begin();
    ngb_pcm_submit(1,samples,5);
    ngb_pcm_movie_publish(origin+2);
    ngb_pcm_render(out,4);
    assert(out[0]==11 && out[2]==22 && !out[4] && !out[6]);
    ngb_pcm_movie_publish(origin+4);
    ngb_pcm_render(out,1);
    assert(out[0]==33 && ngb_pcm_movie_position().read==0);
    ngb_pcm_flush(1);
    origin=ngb_pcm_movie_begin();
    ngb_pcm_submit(1,samples,1);
    ngb_pcm_movie_publish(origin+5);
    ngb_pcm_render(out,4);
    assert(out[0]==11 && !out[2] && !out[4] && !out[6]);
    ngb_pcm_flush(1);
    ngb_pcm_submit(1,samples+2,1); /* Startup logos are never staged. */
    ngb_pcm_render(out,1);
    assert(out[0]==22);
}

static void select_file(const char *name)
{
    assert(!ngb_movie_owns_input() && !active);
    snprintf((char *)ram+4096,256,"D:\\movie\\%s",name);
    ngb_select_movie(4096);
}
static void check_buttons(void)
{
    pad(0);
    press_on_logo=true;
    select_file("2_VI_WIDE_B.sfd");
    assert(!ngb_prologue_begin() && ngb_movie_status(1)==3 && outputs==1);
    press_on_logo=false;
    pad(0);
    intro=1;
    select_file("4_VI_STD_B.sfd");
    assert(ngb_movie_status(1)==3 && outputs==1);
    select_file("unknown.sfd");
    assert(!ngb_prologue_begin() && ngb_movie_status(1)==1);
    for (skip=0; skip<2; skip++) {
        pad(START);
        select_file("PRE_MOVIE5.SFD");
        assert(ngb_prologue_begin() && ngb_movie_status(0)==2);
        pad(0); pad(A); pad(0);
        assert(ngb_movie_status(2)==2);
        pad(START); pad(0);
        assert(ngb_movie_status(2)==(skip ? 3 : 2));
        ngb_select_movie(0); /* Title's own early exit or normal teardown. */
        assert(!active && !seq.file && !ngb_prologue_pixels() && !ngb_movie_owns_input());
    }
    assert(waits==4);
    skip=intro=0;
}

static void play_logo(const char *name)
{
    pad(0);
    outputs=0;
    uint64_t start=now;
    select_file(name);
    assert(!ngb_prologue_begin() && ngb_movie_status(1)==3);
    assert(outputs==600 && !ngb_movie_owns_input() && !active && !seq.file);
    printf("%s frames=%u duration=%.3fs\n",name,outputs,(now-start)/1e9);
}

typedef struct { unsigned first, count; } Track;

static uint64_t play(const char *name, unsigned language, unsigned stall,
                     unsigned frames, Track track, int control, int wide)
{
    memset(ram,0,sizeof ram);
    *(uint32_t *)(ram+0xdb9890)=language;
    uint32_t args[4]={0,0x9c2600,256,0x9c271c};
    memcpy(ram+STACK+4,args,sizeof args);
    uint16_t *slot=(uint16_t *)(ram+0x8fa9bc);
    float (*quad)[6]=(float (*)[6])(ram+0x9c2598);
    for (unsigned i=0;i<4;i++) {
        quad[i][0]=(i&1 ? 719.5f : -0.5f);
        quad[i][1]=wide ? (i&2 ? 559.5f : -80.5f) : (i&2 ? 479.5f : -0.5f);
    }
    select_file(name);
    assert(ngb_prologue_begin() && active);
    unsigned count=0, accepted=0, controls=0, max_delta=0;
    uint64_t start=now, last=now, hash=0;
    for (;;) {
        if (stall && count==30) ngb_graphics_wait_until(now+stall);
        int result=ngb_movie_status(0);
        if (result==3) break;
        assert(result==2 && count<frames && seq.count==count+1);
        assert(!count || now-last>=seq.period*3/4);
        last=now;
        const uint32_t *image=ngb_prologue_pixels();
        assert(image==textures[(count+1)%2]);
        for (unsigned i=0;i<4;i++) {
            assert(quad[i][0]==(i&1 ? 719.5f : -0.5f));
            assert(quad[i][1]==(wide ? (i&2 ? 559.5f : -80.5f) : (i&2 ? 479.5f : -0.5f)));
            assert(quad[i][4]==(i&1 ? 720 : 0) && quad[i][5]==(i&2 ? 480 : 0));
        }
        for (unsigned i=0;i<720*480;i+=1799) hash=hash*1000003+image[i];
        const MovieCue *previous=seq.offered;
        int flags=ngb_prologue_caption(STACK);
        assert(flags>=0);
        assert(!!(flags&CAPTION_RETIRE)==(previous && count*1000>=previous->end));
        if (flags&CAPTION_RETIRE) slot[0]=0;
        if (flags&CAPTION_READY) {
            const char *cmd=(char *)ram+0x9c2600;
            if (*cmd=='V') {
                assert(!count && atoi(cmd+1)==control);
                controls++;
            } else {
                assert(*cmd=='M' && cmd[1]==(language?'A':'J') && !slot[0]);
                slot[0]=1; slot[3]=6; slot[4]=atoi(cmd+2);
                assert(seq.offered && slot[4]==seq.offered->id);
                assert(accepted<track.count && slot[4]==track.first+accepted);
                assert(count*1000==seq.offered->start);
                hash=hash*1000003+slot[4];
                accepted++;
            }
        }
        assert(!ngb_prologue_caption(STACK));
        assert(!seq.offered || count*1000<seq.offered->end);
        unsigned pcm=seq_audio_frames();
        unsigned picture=(uint64_t)count*seq.period*48000/1000000000;
        unsigned delta=abs((int)pcm-(int)picture);
        if (delta>max_delta) max_delta=delta;
        if (count>=120) assert(delta<1000);
        assert(!adx.remaining || pcm<adx.output_frames);
        count++;
    }
    printf("%s %s stall=%ums frames=%u captions=%u control=%u duration=%.3fs max-skew=%.1fms\n",
           name,language?"EN":"JP",stall/1000000,count,accepted,controls,(now-start)/1e9,max_delta/48.);
    assert(!active && !ngb_movie_owns_input() && !seq.file && !ngb_prologue_pixels());
    assert(count==frames && accepted==track.count && controls==(control>=0));
    /* At most one mixer block normally, or a picture after a long stall.
     * Allow for conversion between nanoseconds and whole PCM samples. */
    assert(max_delta<=(stall?1603:513));
    return hash;
}

/* MPEG picture counts and consecutive subtitle IDs from retail TIMEDAT. */
static const struct {
    const char *name;
    unsigned frames;
    Track english, japanese;
    int control;
} movies[]={
    {"ninja_gaiden.sfd",2940,{0,42},{100,30},-1},
    {"pre_movie1.sfd",3649,{0},{140,2},0},
    {"pre_movie2.sfd",1559,{130,6},{142,7},1},
    {"pre_movie3.sfd",1420,{0},{0},2},
    {"pre_movie4.sfd",971,{0},{0},3},
    {"pre_movie5.sfd",3027,{42,27},{149,22},4},
    {"pre_movie5_j.sfd",3027,{42,27},{149,22},4},
    {"pre_movie6.sfd",1375,{0},{0},5},
    {"d_aruma.sfd",1020,{0},{0},6},
    {"pre_movie8.sfd",1513,{69,2},{171,3},7},
    {"pre_movie8_j.sfd",1513,{69,2},{171,3},7},
    {"pre_movie9.sfd",2880,{0},{0},8},
    {"pre_movie10.sfd",2771,{71,3},{174,4},9},
    {"pre_movie10_j.sfd",2771,{71,3},{174,4},9},
    {"pre_movie11.sfd",2493,{74,4},{178,4},10},
    {"pre_movie11_j.sfd",2493,{74,4},{178,4},10},
    {"pre_movie12.sfd",3018,{0},{0},11},
    {"pre_movie13.sfd",2484,{78,16},{182,16},12},
    {"pre_movie13_j.sfd",2484,{78,16},{182,16},12},
    {"pre_movie14.sfd",2807,{94,2},{198,2},13},
    {"pre_movie14_j.sfd",2807,{94,2},{198,2},13},
    {"epi.sfd",1736,{0},{0},-1},
    {"cre.sfd",5814,{0},{0},-1},
    {"doa4.sfd",9000,{0},{0},-1},
};

static void check_inventory(void)
{
    DIR *dir=opendir("game_files/movie");
    assert(dir);
    struct dirent *entry;
    unsigned files=0;
    while ((entry=readdir(dir))) {
        const char *ext=strrchr(entry->d_name,'.');
        if (!ext || strcasecmp(ext,".sfd")) continue;
        unsigned matches=0;
        for (unsigned i=0;i<sizeof titles/sizeof titles[0];i++)
            if (is_startup_logo(titles[i]) && !strcasecmp(titles[i],entry->d_name)) matches++;
        for (unsigned i=0;i<sizeof movies/sizeof movies[0];i++)
            if (!strcasecmp(movies[i].name,entry->d_name)) matches++;
        if (matches!=1) fprintf(stderr,"Unexpected movie coverage for %s\n",entry->d_name);
        assert(matches==1);
        ++files;
    }
    closedir(dir);
    assert(files==sizeof titles/sizeof titles[0]);
}

int main(int argc, char **argv)
{
    bool all=argc==2 && !strcmp(argv[1],"--all");
    if (argc!=1 && !all) return 2;
    setbuf(stdout,NULL);
    check_movie_pcm();
    check_buttons();
    if (all) {
        check_inventory();
        for (unsigned i=0;i<sizeof titles/sizeof titles[0];i++)
            if (is_startup_logo(titles[i])) play_logo(titles[i]);
    }
    for (unsigned i=0;i<sizeof movies/sizeof movies[0];i++) {
        const char *name=movies[i].name;
        unsigned frames=movies[i].frames;
        int control=movies[i].control;
        if (!all && strcmp(name,"pre_movie5.sfd") && strcmp(name,"pre_movie8.sfd") &&
            strcmp(name,"pre_movie9.sfd")) continue;
        for (int lang=1;lang>=0;--lang) {
            Track track=lang ? movies[i].english : movies[i].japanese;
            if (!lang && !track.count) continue;
            uint64_t clean=play(name,lang,0,frames,track,control,1);
            /* A late poll must not drop pictures or change caption order.
             * Also exercise the title's alternate screen rectangle. */
            if (all || !strcmp(name,"pre_movie8.sfd")) {
                uint64_t delayed=play(name,lang,250000000,frames,track,control,0);
                assert(delayed==clean);
            }
        }
    }
    puts("Movie checks passed");
}
