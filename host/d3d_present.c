/* port/host/d3d_present.c -- showing a finished frame (Swap, d3d_native.c).

   The frame waits for its 60 Hz slot first, so frames reach the screen evenly spaced, not whenever
   each one's work ended (RECOMP_FPS_CAP: another rate, 0 for none). Then the renderer reads it back
   (render_present: asynchronous, so what comes back is the frame the previous present started
   reading) and the window shows it. Taken from the recomp's executor (nv2a_pb_exec.c, FLIP_STALL),
   which the port does not build. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "d3d_native.h"
#include "host.h"
#include "wait.h"
#include "../os/os.h"
#include "frame_load.h"
#include "profile.h"
#include "../include/port_spot.h"
#include "../render/spent.h"
#include "../render/present_options.h"
#include "../include/port_info.h"

void window_Set(uint32_t fb_va, uint32_t pitch);
void window_Present(uint32_t fb_va, uint32_t pitch);
void render_quit_hold(void);
void render_prebuild_hold(void);
void render_message_hold(void);

HostWait g_frame_wait;                 /* how its waits go, for the log (thread_load.cpp) */
FrameLoad g_frame_load;

/* The frame's work ends (pace() starts to wait), its slot at `slot`. What it waited for one of the
   window's pictures isn't work: the compositor may hold them for most of a frame */
static LARGE_INTEGER s_work_from;
static double s_held;                       /* ms of it that frame waited for a picture */
static void choose_wait(double ms);
static void count_work(LONGLONG now, LONGLONG slot, LONGLONG freq)
{
    static double waited;
    const double all = (double)(now - s_work_from.QuadPart) * 1000.0 / (double)freq;
    const double ms = all - (s_held = g_render_spent.picture - waited);
    waited = g_render_spent.picture;
    if (g_profile_on)
        host_profile_frame(all, now > slot);
    if (!s_work_from.QuadPart || all > 250.0)   /* the first, a load or the held game */
        return;
    g_frame_load.frames++;
    g_frame_load.late += now > slot;
    g_frame_load.work += ms;
    if (ms > g_frame_load.most) g_frame_load.most = ms;
    g_frame_load.core = os_processor();
    choose_wait(ms);
}

/* How the wait is spent. A processor that is idle part of each frame may be clocked down: on the Steam
   Deck, work that takes 13.8 ms at the full clock took 15.5 with the wait slept away, and a third of the
   frames were late. So while the frames are heavy the wait is yielded, which keeps the processor busy
   and its clock up; light ones sleep, for the battery. The two limits are apart because the work
   itself gets shorter once the clock is up: with one limit it would go back and forth. */
#define HEAVY 14.5                          /* ms a frame, smoothed over about half a second */
#define LIGHT 8.5                           /* at the full clock: at 2 GHz, where it may fall, some 14 */
static void choose_wait(double ms)
{
    static double load;
    load += ((ms < 20.0 ? ms : 20.0) - load) * (1.0 / 30.0);   /* (one long frame doesn't decide it) */
    if (load > HEAVY)
        g_frame_wait.busy = 1;
    else if (load < LIGHT)
        g_frame_wait.busy = 0;
}

/* The window's pictures in line for the screen should be one or none. When the screen stalls for a
   moment while frames keep coming, all of them end up in line, and as both go at the same rate they
   stay there: every frame then waits for a picture to come free and is seen two frames late (on the
   Steam Deck for minutes, until a load or the pause menu let the line run out). So when frames keep
   waiting two of them are left out. Where a wait is how frames are shown at all that changes nothing:
   it is tried twice as rarely each time. 1: leave this one out. */
static int line_full(void)
{
    static unsigned run, clear, since, gap = 60, owed;
    if (present_vsync())
        return 0;
    since++;
    if (s_held > 2.0) {
        run++;
        clear = 0;
    } else {
        run = 0;
        if (++clear > 1200)
            gap = 60;
    }
    if (!owed && run >= 10 && since >= gap) {
        owed = 2;
        gap = gap < 7200 ? gap * 2 : gap;
        since = 30;
    }
    if (!owed || since < 30)
        return 0;
    owed--;
    since = 0;
    g_frame_load.left_out++;
    return 1;
}

/* Held until the frame's slot */
static void pace(void)
{
    static int cap = -1;
    static LARGE_INTEGER freq, next;
    LARGE_INTEGER now;
    long long period;
    if (cap < 0) {
        const char *e = getenv("RECOMP_FPS_CAP");
        cap = e ? atoi(e) : 60;
        QueryPerformanceFrequency(&freq);
        os_exact_sleep();
        if (cap > 0)
            fprintf(stderr, "[GPU] frame rate capped at %d (RECOMP_FPS_CAP)\n", cap);
    }
    if (cap <= 0)
        return;
    period = freq.QuadPart / cap;
    QueryPerformanceCounter(&now);
    count_work(now.QuadPart, next.QuadPart, freq.QuadPart);
    if (!next.QuadPart || now.QuadPart > next.QuadPart + 2 * period) {
        next.QuadPart = now.QuadPart + period;   /* the first frame, or far behind: start over */
        s_work_from = now;
        return;
    }
    if (line_full())
        next.QuadPart = now.QuadPart + period;
    g_profile_waits = 1;
    host_wait_until(&g_frame_wait, next.QuadPart);
    g_profile_waits = 0;
    next.QuadPart += period;
    QueryPerformanceCounter(&s_work_from);
}

void d3dn_present(uint32_t surf_va, uint32_t pitch, uint32_t draws)
{
    static uint32_t last_pitch;
    uint32_t show = surf_va, show_pitch = pitch;
    g_frame_load.draws = draws;
    pace();
    if (render_active()) {
        uint32_t got = show ? render_present(show) : 0;
        if (got && got != show)
            show_pitch = last_pitch ? last_pitch : pitch;   /* the previous frame's */
        show = got;
        render_end_frame();
    }
    if (show) {
        window_Set(show, show_pitch);
        window_Present(show, show_pitch);
    }
    last_pitch = pitch;
    if (render_active()) {
        render_message_hold();              /* a message that ends the game (message.cpp) */
        render_prebuild_hold();             /* the shaders of the known setups, made first */
        host_skip_frame();                  /* the cutscene skip's note */
        host_quit_frame();                  /* the quit window: what it offers this frame */
        host_spot_frame();                  /* the saved spot (spot.cpp) */
        host_info_frame();                  /* the information box (info_view.cpp) */
        host_pause_frame();                 /* the pause menu: whether it may open (pause_menu.cpp) */
        render_quit_hold();                 /* and the hold while it is open (quit_window.cpp) */
    }
}
