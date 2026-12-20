#include "runtime.h"
#include "audio_output.h"
#include "frontend_input.h"
#include "scanout.h"
#include "direct/display.h"
#ifdef NGB_DIRECT3D
#include "direct/output.h"
#endif
#include "files.h"
#include "ohci_boot.h"
#include <string.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>

#ifdef __SWITCH__
#include <switch.h>
#include "error_log.h"
#ifdef NGB_PLAYER_BUILD
static atomic_uint commands;
#include "settings_panel.inc"
#endif
#include "loading.inc"
static atomic_bool finished;
static int boot_status;
static const char *startup_error;
static atomic_bool input_stop, game_view, gameplay_controls;
void ngb_frontend_menu_controls(void) {
    atomic_store(&gameplay_controls,true);
}
#ifndef NGB_PLAYER_BUILD
static atomic_uint commands;
#endif
static void poll_input(PadState *pad);
static void input_worker(void *arg)
{
    PadState *pad = arg;
    while (!atomic_load(&input_stop)) {
        poll_input(pad);
        svcSleepThread(4000000);
    }
}

static void sample_pad(PadState *pad, bool game_input)
{
    static const uint64_t mapped[] = {
        HidNpadButton_Up,HidNpadButton_Down,HidNpadButton_Left,HidNpadButton_Right,
        HidNpadButton_Plus,HidNpadButton_Minus,HidNpadButton_StickL,HidNpadButton_StickR,
        HidNpadButton_A,HidNpadButton_B,HidNpadButton_X,HidNpadButton_Y,
        HidNpadButton_R,HidNpadButton_L,HidNpadButton_ZL,HidNpadButton_ZR
    };
    /* Before gameplay starts, passing B through can tear down
     * the guest movie while its decoder thread is running. */
    uint64_t held=padGetButtons(pad);
    if (!game_input || !atomic_load(&gameplay_controls)) held &= ~HidNpadButton_B;
    else if ((held & (HidNpadButton_Minus|HidNpadButton_B))==(HidNpadButton_Minus|HidNpadButton_B))
        held &= ~(HidNpadButton_Minus|HidNpadButton_B);
    if (!game_input && !ngb_movie_owns_input()) held &= ~HidNpadButton_Plus;
    uint16_t buttons=0;
    for (unsigned i=0;i<16;i++) if (held&mapped[i]) buttons|=1u<<i;
#ifdef NGB_PLAYER_BUILD
    ngb_switch_sample_quick(buttons);
#endif
    HidAnalogStickState l=padGetStickPos(pad,0), r=padGetStickPos(pad,1);
    /* Saturate the negative extreme so that full stick never wraps. */
    ngb_ohci_pad_sample(buttons,l.x,l.y,
                        r.x <= -32768 ? 32767 : -r.x,
                        r.y <= -32768 ? 32767 : -r.y);
    ngb_ohci_pad_present(padIsConnected(pad));
}
/* Only the input owner reads libnx pad state. Button edges remain available
 * even while the UI is submitting a framebuffer or switching consoles. */
static void poll_input(PadState *pad)
{
    padUpdate(pad);
#ifdef NGB_PLAYER_BUILD
    if (settings_input(pad)) return;
#endif
    bool game = atomic_load(&game_view);
    u64 down = padGetButtonsDown(pad);
    bool stopped = atomic_load(&finished);
    sample_pad(pad, game && !stopped);
    unsigned action = (stopped || (!game && !ngb_movie_owns_input())) && (down & HidNpadButton_Plus) ? EXIT_GAME : 0;
    if (action) atomic_fetch_or(&commands, action);
}
static void guest_worker(void *arg)
{
    (void)arg;
    /* Retail levels read far beyond the attract-mode slices in RomFS.
     * Mount the user's extracted disc directly, without a second copy or
     * a persistent SD cache. ngb_boot checks the XBE's layout for loading. */
    static const char external[]="sdmc:/switch/ngb-runtime/disc";
    struct stat st;
    const char *image="sdmc:/switch/ngb-runtime/disc/default.xbe";
    if (stat(image,&st) || !S_ISREG(st.st_mode)) {
        startup_error = "Copy the extracted game to /switch/ngb-runtime/disc (default.xbe missing)";
        boot_status=NGB_BOOT_ERROR;
    } else if (ngb_files_init_indexed(external, "sdmc:/switch/ngb-runtime/data", "sdmc:/switch/ngb-runtime/cache")) {
        boot_status = NGB_BOOT_ERROR;
        startup_error = "virtual disk initialization failed";
    } else boot_status = ngb_boot(image, NULL);
    atomic_store(&finished, true);
}

/* Retained build version: 0.51.0-rc1 */
static Result open_framebuffer(Framebuffer *surface){
    Result rc=framebufferCreate(surface,nwindowGetDefault(),NGB_SCREEN_W,NGB_SCREEN_H,PIXEL_FORMAT_RGBA_8888,2);
    if(R_SUCCEEDED(rc)){
        rc=framebufferMakeLinear(surface);
        if(R_FAILED(rc))framebufferClose(surface);
    }
    return rc;
}


int main(int argc,char **argv)
{
    (void)argc;(void)argv;
#ifdef NGB_PLAYER_BUILD
    /* Keep driver logging disabled even if the launcher supplied an override. */
    unsetenv("MESA_LOG_FILE_AUTO");
    unsetenv("MESA_LOG_FILE");
    setenv("MESA_SHADER_CACHE_DIR", NGB_RUNTIME_DIR "cache", 1);
#endif
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    padUpdate(&pad);
    sample_pad(&pad, false);
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/ngb-runtime", 0777);
#ifdef NGB_PLAYER_BUILD
    prefs_load();launch_aspect=pref(7);launch_thread=pref(30);
    ngb_quick_set_game_dir("sdmc:/switch/ngb-runtime/disc");
    bow_loaded=ngb_crosshair_picture(bow_art,64);
#endif
    Result rc = romfsInit();
    Framebuffer surface = {0};
    bool surface_open = false, console_open = false;
    if (R_SUCCEEDED(rc)) {
        if (!load_splash()) { startup_error="Loading artwork missing. Replace the game application."; rc=1; }
        else {
            rc=open_framebuffer(&surface);
            if (R_SUCCEEDED(rc)) { surface_open=true; show_loading(&surface,0); }
        }
    }
    Thread worker, input;
    bool input_started = false;
    int audio_open=R_SUCCEEDED(rc) && ngb_audio_device_open();
    bool created = false, started = false;
    if (R_SUCCEEDED(rc)) {
        u64 allowed = 0;
        u32 ui_core = svcGetCurrentProcessorNumber();
        s32 core = -2;
        if (R_SUCCEEDED(svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) {
            u64 other = allowed & ~(1ull << ui_core);
            if (other) core = __builtin_ctzll(other);
        }
        /* Keep input responsive on hosts granting just the main core too. */
        rc = threadCreate(&worker, guest_worker, NULL, NULL, 2*1024*1024, 0x2d, core);
        if (R_FAILED(rc) && core >= 0) {
            core = -2;
            rc = threadCreate(&worker, guest_worker, NULL, NULL, 2*1024*1024, 0x2d, core);
        }
        created = R_SUCCEEDED(rc);
        if (created) { rc = threadStart(&worker); started = R_SUCCEEDED(rc); }
    }
    if (R_SUCCEEDED(threadCreate(&input, input_worker, &pad, NULL, 64*1024, 0x2b, -2))) {
        input_started = R_SUCCEEDED(threadStart(&input));
        if (!input_started) threadClose(&input);
    }
    unsigned displayed = 0, pulse = 0;
    u64 next_pulse = armGetSystemTick();
    bool viewing = false, exiting = false, reported = false;
#ifdef NGB_PLAYER_BUILD
    unsigned previous_panel=0,previous_revision=0;
#endif
#ifdef NGB_GPU_PRESENT
    bool gpu_window=false,display_failed=false;
#endif
    while (appletMainLoop()) {
        if (!input_started) poll_input(&pad);
        bool done=atomic_load(&finished);
        bool failed=!started || (done && (boot_status==NGB_BOOT_ERROR || boot_status==NGB_BOOT_UNSUPPORTED));
#ifdef NGB_GPU_PRESENT
        if(!failed && !done && !exiting && !gpu_window && surface_open &&
           ngb_title_display_enabled() && ngb_scanout_visible() && ngb_display_pending()){
            framebufferClose(&surface);
            surface_open=false;
            gpu_window=ngb_display_open(nwindowGetDefault());
            previous_panel=0;displayed=~0u;
        }
        if(!failed && !gpu_window && !surface_open && !display_failed){
            rc=open_framebuffer(&surface);
            surface_open=R_SUCCEEDED(rc);
            if(!surface_open){
                startup_error="Unable to open the display";display_failed=true;ngb_request_stop();
            }
        }
        failed|=display_failed;
#endif
        if (failed && !reported) {
            reported=true;
            atomic_store(&game_view,false);
            const char *why=startup_error ? startup_error : started ? ngb_boot_reason() : "Unable to start the game";
            FILE *err=ngb_open_error_log();
            if (err) { fprintf(err,"[ERROR] %s (rc=%08x)\n",why,rc); fclose(err); }
#ifdef NGB_GPU_PRESENT
            if (gpu_window) {ngb_display_close();gpu_window=false;}
#endif
            if (surface_open) { framebufferClose(&surface); surface_open=false; }
            consoleInit(NULL); console_open=true;
            printf("Ninja Gaiden Black\n\n%s\n\nPress + to return.\n",why);
            consoleUpdate(NULL);
        }
        if (atomic_exchange(&commands,0)&EXIT_GAME) exiting=true;
        if (exiting) ngb_request_stop();
        if (exiting && (!started || done)) break;
        if (done && !failed) break;
#ifdef NGB_PLAYER_BUILD
        unsigned view=atomic_load(&panel);
        if (view && !failed && !exiting) {
            unsigned changes=atomic_load(&revision);
            if (previous_panel!=view || previous_revision!=changes) {
#ifdef NGB_GPU_PRESENT
                if(gpu_window){
                    int shown=present_screen(view,NULL);
                    if(shown<0){ngb_display_close();gpu_window=false;previous_panel=0;displayed=~0u;}
                    if(shown<=0){svcSleepThread(1000000);continue;}
                }else
#endif
                if(view&EXIT_PANEL) draw_exit_panel(&surface,view); else draw_settings(&surface,view);
            }
            previous_panel=view;previous_revision=changes;
            svcSleepThread(4000000);
            continue;
        }
        if (previous_panel) {previous_panel=0;displayed=~0u;}
#endif
        if (!failed && ngb_scanout_ready() && (viewing || ngb_scanout_visible())) {
            unsigned next=ngb_scanout_generation();
            if (!viewing || displayed!=next) {
#ifdef NGB_GPU_PRESENT
                if(gpu_window){
                    int shown=present_screen(0,NULL);
                    if(shown<0){ngb_display_close();gpu_window=false;displayed=~0u;}
                    if(shown<=0){svcSleepThread(1000000);continue;}
                }else
#endif
                {
                    u32 stride; u32 *dst=framebufferBegin(&surface,&stride);
                    ngb_scanout_blit(dst,stride/4,1280,720);
#ifdef NGB_PLAYER_BUILD
                    game_overlay(dst,stride/4,NULL);
#endif
                    framebufferEnd(&surface);
                }
#ifdef NGB_PLAYER_BUILD
                if (pref(5)) ngb_scanout_displayed();
#endif
                displayed=next; viewing=true; atomic_store(&game_view,true);
            }
        } else if (!failed && !viewing && surface_open && armGetSystemTick()>=next_pulse) {
            show_loading(&surface,++pulse);
            next_pulse=armGetSystemTick()+armGetSystemTickFreq()/4;
        }
        svcSleepThread(4000000);
    }
#ifdef NGB_GPU_PRESENT
    if (gpu_window) ngb_display_close();
#endif
    atomic_store(&input_stop, true);
    if (input_started) { threadWaitForExit(&input); threadClose(&input); }
    ngb_request_stop();
    if (started) threadWaitForExit(&worker);
    if (created) threadClose(&worker);
    if(audio_open)ngb_audio_device_close();
    romfsExit();
    if (surface_open) framebufferClose(&surface);
    if (console_open) consoleExit(NULL);
    return 0;
}
#else
int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s default.xbe scratch-data-directory\n", argv[0]); return 2; }
    char disc_root[1024];
    if (strlen(argv[1]) >= sizeof(disc_root)) return 2;
    strcpy(disc_root, argv[1]);
    char *slash = strrchr(disc_root, '/');
    if (slash) { if (slash == disc_root) slash[1] = 0; else *slash = 0; }
    else strcpy(disc_root, ".");
    if (ngb_files_init(disc_root, argv[2])) { fprintf(stderr, "virtual disk initialization failed\n"); return 2; }
    ngb_ohci_pad_present(1); /* Headless fixture: one attached controller. */
    return ngb_boot(argv[1], stdout);
}
#endif
