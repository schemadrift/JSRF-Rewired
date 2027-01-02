/* host/render_host.c -- what the renderer (render/: render.c,
   backend_gl.c; window.c) takes from the program around it (render/host.h and the hooks it declares
   where it uses them): guest memory is the port's own (offset 0: the Xbox's addresses are the
   program's); the menus, photo mode and the write-watch are in their own files (quit_window.cpp,
   pause_menu.cpp, photo_mode.cpp, write_watch.c). */
#include <stdint.h>
#include <stddef.h>
#include <windows.h>

/* guest memory */
ptrdiff_t xbox_GetMemoryOffset(void) { return 0; }

/* write-watch: host/write_watch.c */

/* the recomp's clock hold */
volatile LONG g_xbox_game_held;   /* the renderer's hold (quit window): the mixer is silent */

/* The time the game was held (render.c's quit window hold), in performance counter ticks: the
   counter goes on, so a game timer that must not count the hold moves its start on by it
   (FileManager::Exec0Default's slow read, port_hold_shift). */
static volatile LONGLONG s_held_ticks;
static LONGLONG s_hold_t0;
static volatile LONG s_hold_on;
void xbox_HoldClock(int on) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (on) {
        if (!InterlockedExchange(&s_hold_on, 1)) s_hold_t0 = now.QuadPart;
    } else if (InterlockedExchange(&s_hold_on, 0)) {
        InterlockedExchangeAdd64(&s_held_ticks, now.QuadPart - s_hold_t0);
    }
}

/* the game's (include/port_play.h) */
int __cdecl port_game_held(void) { return g_xbox_game_held != 0; }
void __cdecl port_hold_shift(long long *start) {
    static LONGLONG seen;
    LONGLONG held = InterlockedCompareExchange64(&s_held_ticks, 0, 0);
    *start += held - seen;
    seen = held;
}
void (*g_thread_watch_hook)(const char *name);

/* the quit window: quit_window.cpp; the list menu, the pause menu's: pause_menu.cpp; photo mode's
   photos: photo_mode.cpp */

/* what the overlays show */
char g_xbox_legend[10][40];
char g_xbox_note[96];
char g_xbox_message[13][96];   /* host.h, MESSAGE_LINES and MESSAGE_WIDTH */
char g_xbox_side_title[32], g_xbox_side_rows[5][48];
char g_xbox_timer[24];
int g_xbox_timer_big;

/* SDL2's MinGW build probes large stack frames with libgcc's ___chkstk_ms (zig provides only
   _chkstk): touch each 4 KB page below esp down to esp - eax, keeping every register */
__asm__(".globl ___chkstk_ms\n"
	"___chkstk_ms:\n"
	"	pushl %ecx\n"
	"	pushl %eax\n"
	"	cmpl $0x1000, %eax\n"
	"	leal 12(%esp), %ecx\n"
	"	jb 2f\n"
	"1:	subl $0x1000, %ecx\n"
	"	orl $0, (%ecx)\n"
	"	subl $0x1000, %eax\n"
	"	cmpl $0x1000, %eax\n"
	"	ja 1b\n"
	"2:	subl %eax, %ecx\n"
	"	orl $0, (%ecx)\n"
	"	popl %eax\n"
	"	popl %ecx\n"
	"	ret\n");
