/* host/info_view.cpp -- the debug menu's information box, at the window's top left (the renderer's
   legend box, render/overlay.h, as photo mode's controls, which come before it): the build and the
   renderer, the frame rate, each frame's work, the stage and the mission, and the first player's place, speed, state,
   surface or rail, and zones. The game's part comes each frame from JSRF/Player/PortInfo.cpp; while
   none does (menus, scripted cutscenes) only the rest shows. Not in photos.

   [debug] info=1 in jsrf_rewired.ini, or the Debug page's row, which keeps it there (settings.cpp). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/port_collision.h"
#include "../include/port_info.h"
#include "../include/port_play.h"
#include "frame_load.h"

enum { LINES = 10, WIDTH = 40 };
extern "C" char g_xbox_legend[LINES][WIDTH];
extern "C" const char *host_version(void);            // main.cpp
extern "C" int host_info(void);                       // settings.cpp
extern "C" int host_stage_index(void);                // draw_distance.cpp
extern "C" unsigned long d3dn_draw_count(void);       // d3d_native.c
extern "C" void rb_program_stats(unsigned *hits, unsigned *misses, uint64_t *ticks);   // render/backend.h

static PortInfo s_info;
static int s_fresh;        // flips since the game's part came: 0 this frame's
static int s_ours;         // the box holds these lines

static const char *StateName(unsigned state) {
	static const char *const kNames[] = {   // CPlayer.hpp, MovementState; those without a name there by number
		"None", "Skating", "In the air", "Grinding", "Wallriding", "Half-pipe", "Above a half-pipe", "Handplant", 0,
		"Hit", "Knocked down", "Drowning", "Climbing", 0, 0, "In a pit", "Respawning", "Dropping", "Crawling",
		"Getting up", "Victory", "Dead", "Lost", "Talking", 0, 0, "Unknown", "Event",
	};
	static char number[16];
	if (state < sizeof kNames / sizeof *kNames && kNames[state]) return kNames[state];
	_snprintf(number, sizeof number, "%u", state);
	return number;
}

static void ZoneNames(unsigned zones, char *out, size_t n) {
	out[0] = 0;
	for (int i = 0; i < PORT_ZONES; i++)
		if (zones >> i & 1) {
			size_t at = strlen(out);
			_snprintf(out + at, n - at, "%s%s", at ? ", " : "", port_zone_name(i));
			out[n - 1] = 0;
		}
}

// the last half second's frames: how many a second, the longest, and the main thread's work in one on average,
// without its waits, in ms
struct Half { double fps, longest, work; };

static double Work(double before) {
	static unsigned s_frames;
	static double s_work;
	const unsigned frames = g_frame_load.frames - s_frames;
	const double work = g_frame_load.work - s_work;
	s_frames += frames;
	s_work += work;
	return frames ? work / frames : before;   // (none: a load, or the game held)
}

// that, and the draws of the last frame
static Half Pace(unsigned long *draws) {
	static LARGE_INTEGER freq, last, since;
	static unsigned frames;
	static double most;
	static Half shown;
	static unsigned long lastDraws;
	LARGE_INTEGER now;
	if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&now);
	if (last.QuadPart) {
		double ms = (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart;
		double span = (double)(now.QuadPart - since.QuadPart) / (double)freq.QuadPart;
		if (ms > most) most = ms;
		frames++;
		if (span >= 0.5) {
			shown.fps = frames / span;
			shown.longest = most;
			shown.work = Work(shown.work);
			frames = 0;
			most = 0;
			since = now;
		}
	} else {
		since = now;
	}
	last = now;
	unsigned long d = d3dn_draw_count();
	*draws = d - lastDraws;
	lastDraws = d;
	return shown;
}

// shaders made since the stage was
static unsigned NewShaders(int stage) {
	static int s_stage = -2;
	static unsigned s_before;
	unsigned hits, misses;
	uint64_t ticks;
	rb_program_stats(&hits, &misses, &ticks);
	if (stage != s_stage) {
		s_stage = stage;
		s_before = misses;
	}
	return misses - s_before;
}

static char s_lines[LINES][WIDTH];
static int s_count;
static void Line(const char *format, ...) {
	if (s_count >= LINES) return;
	va_list args;
	va_start(args, format);
	_vsnprintf(s_lines[s_count], WIDTH - 1, format, args);
	va_end(args);
	s_count++;
}

static void PlayerLines() {
	static float s_x, s_y, s_z;
	static unsigned s_crossed;
	static DWORD s_crossedAt;
	char names[WIDTH];
	float dx = s_info.x - s_x, dy = s_info.y - s_y, dz = s_info.z - s_z;
	s_x = s_info.x;
	s_y = s_info.y;
	s_z = s_info.z;
	Line("X %.1f  Y %.1f  Z %.1f", s_info.x, s_info.y, s_info.z);
	Line("Speed %.2f a frame  Facing %.0f", sqrtf(dx * dx + dy * dy + dz * dz), s_info.heading);
	Line("State: %s", StateName(s_info.state));
	if (s_info.state == 3) {   // grinding: the rail as the rails view has it (PortCollisionView.cpp)
		static const char *const kMaterials[] = { "Metal", "Concrete", "Cable" };
		unsigned material = s_info.rail >> 16;
		Line("Rail: %s, %d points%s", material < 3 ? kMaterials[material] : "?", s_info.rail & 1 ? 500 : 10,
		     s_info.rail & 2 ? ", edge flag" : "");
	} else {
		int kind = port_collision_kind(s_info.surface & 0xFFFF);
		if (kind == PORT_COLLISION_KINDS - 1) Line("Surface: Other (0x%X)", s_info.surface & 0xFFFF);
		else Line("Surface: %s", port_collision_name(kind));
	}
	ZoneNames(s_info.inside, names, sizeof names);
	if (names[0]) Line("In: %s", names);
	if (s_info.crossed) {
		s_crossed = s_info.crossed;
		s_crossedAt = GetTickCount();
	}
	if (s_crossed && GetTickCount() - s_crossedAt < 3000) {   // a crossing lasts one frame: kept to be read
		ZoneNames(s_crossed, names, sizeof names);
		Line("Crossed: %s", names);
	}
}

extern "C" {

int __cdecl port_info_shown(void) { return host_info(); }

void __cdecl port_info_set(const PortInfo *info) {
	s_info = *info;
	s_fresh = 0;
}

void host_info_frame(void) {
	unsigned long draws;
	int stage = host_stage_index();
	unsigned shaders = NewShaders(stage);
	const Half half = Pace(&draws);
	if (s_fresh < 100) s_fresh++;
	if (port_photo_want()) {   // the box is photo mode's
		s_ours = 0;
		return;
	}
	if (!host_info()) {
		if (s_ours) memset(g_xbox_legend, 0, sizeof g_xbox_legend);
		s_ours = 0;
		return;
	}
	const char *renderer = getenv("RECOMP_RENDERER");
	memset(s_lines, 0, sizeof s_lines);
	s_count = 0;
	Line("%s  %s", host_version(), renderer && !_stricmp(renderer, "vulkan") ? "Vulkan" : "OpenGL");
	Line("%.1f fps  longest %.1f  work %.1f ms", half.fps, half.longest, half.work);
	Line("%lu draws  %u new shaders", draws, shaders);
	if (s_fresh <= 2) {
		Line("Stage %d  Mission %04u", stage, s_info.mission);
		PlayerLines();
	}
	memcpy(g_xbox_legend, s_lines, sizeof g_xbox_legend);
	s_ours = 1;
}

}
