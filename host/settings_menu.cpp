/* host/settings_menu.cpp -- the pause menu's Settings: jsrf_rewired.ini's options changed in game, in
   three tabs (Gameplay, Video, Sound). Each change is saved to the ini at once and, where the part
   it belongs to can take it while the game runs, applied at once:
     the right stick's camera and its options      port_camera_set (JSRF/Event/PortCamera.cpp)
     the boost effect and its intensity            port_boost_set (boost.cpp)
     the volume, the sound output                  port_sound_set_gain, port_sound_set_output (sound_out.c)
     the window mode                               window_set_fullscreen (render/window.c)
     anti-aliasing, anisotropic filtering, v-sync  rb_set_aa, render_set_aniso, rb_set_vsync
     the object draw distance and the pop-in fix   port_obj_dist_set, port_stage_fix_set
                                                   (draw_distance.cpp)
     the HUD's size                                port_hud_scale_set (screen.cpp)
     the cutscenes' black bars                     port_letterbox_set (screen.cpp)
     the logos at the start                        port_skip_intro_set (settings.cpp)
     early test runs                               port_early_testruns_set (mission_select.cpp)
     the menus' transparency                       read by the renderer (xbox_MenuOpacity)
   The renderer, scale, MSAA and widescreen are set up once at start (the 3D's targets and the game's screen
   width): changed, they take effect at the next start, and the row shows a "*" while its choice
   differs from the one the game started with.

   Y shows or hides a help box under the page: what the picked setting does.

   The model only: the pause menu reads the controllers and calls the steps here (pause_menu.cpp);
   the renderer draws the page from xbox_Settings* (render/overlay.h). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port_log.h"
#include "../os/os.h"

extern "C" {
void __cdecl port_camera_set(int on, int invertX, int invertY, float speed);   // PortCamera.cpp
void __cdecl port_boost_set(int mode, float strength);              // boost.cpp
void port_sound_set_gain(float gain);                                // sound_out.c
void port_sound_set_output(int chosen);
void __cdecl port_game_volumes_get(float *music, float *effects);    // the game's own (JSRF/Files/SaveData.cpp)
void __cdecl port_game_volumes_set(float music, float effects);
void window_set_fullscreen(int on);                                  // render/window.c
int  window_is_fullscreen(void);
void rb_set_aa(const char *name);                                    // render/present_options.c
void rb_set_vsync(int on);
void render_set_aniso(int n);                                        // render/render.c
void __cdecl port_obj_dist_set(float k);                             // draw_distance.cpp
void __cdecl port_stage_fix_set(int on);
void __cdecl port_hud_scale_set(float k);                            // screen.cpp
void __cdecl port_letterbox_set(int on);
void port_skip_intro_set(int on);                                    // settings.cpp
void __cdecl port_early_testruns_set(int mode);                     // mission_select.cpp
}

namespace {

enum Id {
	CAMERA, CAM_INVERT_X, CAM_INVERT_Y, CAM_SPEED, BOOST, BOOST_STRENGTH, OBJ_DIST, POP_IN, HUD_SCALE, MENU_CLEAR, LETTERBOX, TEST_RUNS, SKIP_LOGOS,
	RENDERER, SCALE, WINDOW, AA, MSAA, ANISO, VSYNC, WIDESCREEN,
	VOLUME, MUSIC, EFFECTS, OUTPUT,
	COUNT
};

struct Option { const char *label, *ini; };

// a choice from a list, or a number from min to max by step
struct Setting {
	const char *section, *key;
	const char *name;
	const Option *options;
	int count;              // options; 0: a number
	float min, max, step;
	const char *format;     // the number as shown (of value * show)
	float show;
	int live;               // 0: from the next start
	// now
	int choice;             // the option, -1 one the list doesn't have (`other`, as in the file)
	float value;
	int started;            // the option the game started with
	char other[24];
};

const Option kOffOn[] = { { "Off", "0" }, { "On", "1" } };
const Option kBoost[] = { { "On", "new" }, { "Smooth", "smooth" }, { "Original", "original" } };
const Option kRenderer[] = { { "Vulkan", "vulkan" }, { "OpenGL", "opengl" } };
const Option kScale[] = { { "Auto", "auto" }, { "1x", "1" }, { "2x", "2" }, { "3x", "3" }, { "4x", "4" },
                          { "5x", "5" }, { "6x", "6" }, { "7x", "7" }, { "8x", "8" } };
const Option kWindow[] = { { "Windowed", "0" }, { "Full Screen", "1" } };
const Option kAA[] = { { "Off", "off" }, { "FXAA", "fxaa" }, { "SMAA Low", "smaa_low" }, { "SMAA Medium", "smaa_medium" },
                       { "SMAA High", "smaa_high" }, { "SMAA Ultra", "smaa_ultra" } };
const Option kMSAA[] = { { "Off", "1" }, { "2x", "2" }, { "4x", "4" }, { "8x", "8" } };
const Option kAniso[] = { { "Off", "1" }, { "2x", "2" }, { "4x", "4" }, { "8x", "8" }, { "16x", "16" } };
const Option kWide[] = { { "Off", "off" }, { "Auto", "auto" } };
const Option kOutput[] = { { "Auto", "auto" }, { "Speakers", "speakers" }, { "Headphones", "headphones" }, { "Surround", "surround" } };
const Option kTestRuns[] = { { "Off", "off" }, { "Story", "story" }, { "Souls", "souls" } };

#define LIST(o) o, (int)(sizeof o / sizeof *o), 0, 0, 0, NULL, 0
Setting g_set[COUNT] = {
	{ "game", "camera", "Rewired Camera", LIST(kOffOn), 1 },
	{ "game", "camera_invert_x", "Camera Invert X", LIST(kOffOn), 1 },
	{ "game", "camera_invert_y", "Camera Invert Y", LIST(kOffOn), 1 },
	{ "game", "camera_speed", "Camera Sensitivity", NULL, 0, 0.1f, 3.0f, 0.1f, "%.1f", 1.0f, 1 },
	{ "game", "boost_effect", "Rewired Boost Effect", LIST(kBoost), 1 },
	{ "game", "boost_strength", "Effect Intensity", NULL, 0, 0.1f, 1.0f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "draw distance", "objects", "Object Draw Distance", NULL, 0, 1.0f, 8.0f, 1.0f, "%.0fx", 1.0f, 1 },
	{ "draw distance", "stage", "Pop-in Fix", LIST(kOffOn), 1 },
	{ "game", "hud_scale", "HUD Scale", NULL, 0, 0.5f, 1.5f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "game", "menu_transparency", "Menu Transparency", NULL, 0, 0.0f, 0.9f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "game", "letterbox", "Black Bars", LIST(kOffOn), 1 },
	{ "game", "early_testruns", "Early Test Runs", LIST(kTestRuns), 1 },
	{ "game", "skip_intro", "Skip Logos", LIST(kOffOn), 1 },
	{ "video", "renderer", "Renderer", LIST(kRenderer), 0 },
	{ "video", "scale", "Scale", LIST(kScale), 0 },
	{ "video", "fullscreen", "Window Mode", LIST(kWindow), 1 },
	{ "video", "aa", "Anti-Aliasing", LIST(kAA), 1 },
	{ "video", "msaa", "MSAA", LIST(kMSAA), 0 },
	{ "video", "anisotropic", "Anisotropic Filtering", LIST(kAniso), 1 },
	{ "video", "vsync", "V-Sync", LIST(kOffOn), 1 },
	{ "video", "widescreen", "Widescreen", LIST(kWide), 0 },
	{ "sound", "volume", "Volume", NULL, 0, 0.0f, 4.0f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "sound", "music_volume", "Music Volume", NULL, 0, 0.0f, 1.0f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "sound", "effects_volume", "Effects Volume", NULL, 0, 0.0f, 1.0f, 0.05f, "%.0f%%", 100.0f, 1 },
	{ "sound", "output", "Sound Output", LIST(kOutput), 1 },
};

// what each setting does, for the help box (Y)
const char *const kHelp[COUNT] = {
	"Turn the camera with the right stick. Off: the original camera.",
	"Inverts the camera's left / right turn (photo mode's too).",
	"Inverts the camera's up / down turn (photo mode's too).",
	"How fast the right stick turns the camera.",
	"On: a radial blur with speed lines, at 60 fps. Smooth: no effect. Original: the game's own trails, at 30 fps.",
	"How strong the boost effect's blur and speed lines are.",
	"How far away people, vehicles, police, spray cans and props are drawn. 1x is the original.",
	"Draws buildings further ahead, so they don't pop in, on Chuo Street, 99th Street, Highway Zero and the Skyscraper District.",
	"The HUD's size, each piece kept in its corner. 100% is the original.",
	"How much of the game shows through the menus' background. The outlines and text stay solid.",
	"The black bars at the top and bottom of cutscenes and conversations. Off: the whole picture.",
	"Roboy's test runs before the end of the story. Story: as each stage's part of the story is done. Souls: once its souls are all held.",
	"When the game starts, goes straight to the title, without the logos and the warning screen.",
	"What draws the game: the picture is the same. Vulkan costs the processor less; where it can't start, OpenGL is used.",
	"The resolution the game is drawn at: 640x480 times this. Auto: the largest that fits your screen.",
	"Play in a window or full screen (F11 or Alt+Enter also switch).",
	"Smooths jagged edges after the picture is drawn. SMAA looks better, FXAA costs less.",
	"Smooths jagged edges while the picture is drawn. Higher is smoother and slower.",
	"Keeps textures sharp on surfaces seen at an angle, such as roads and walls.",
	"Waits for the screen's refresh: no tearing, a little more input delay.",
	"Auto: the game fills your screen's shape. Off: the original 4:3 picture.",
	"The game's overall volume.",
	"The music alone. The same setting as in Roboy's menu.",
	"The sound effects and voices alone. The same setting as in Roboy's menu.",
	"What you listen on, so sounds come from the right place. Auto: surround if your system has it, otherwise speakers. Pick Headphones yourself.",
};

int g_help;   // the help box shown

// a tab's rows: a setting, or a heading (-1 - its index in kHeadings)
const char *const kHeadings[] = { "Camera", "Boost", "Draw Distance", "Menus", "HUD", "Cutscenes", "Missions", "Start-up" };
const int kGameplay[] = { -1, CAMERA, CAM_INVERT_X, CAM_INVERT_Y, CAM_SPEED, -2, BOOST, BOOST_STRENGTH,
                          -3, OBJ_DIST, POP_IN, -5, HUD_SCALE, -6, LETTERBOX, -7, TEST_RUNS, -4, MENU_CLEAR,
                          -8, SKIP_LOGOS };
const int kVideo[] = { RENDERER, SCALE, WINDOW, AA, MSAA, ANISO, VSYNC, WIDESCREEN };
const int kSound[] = { VOLUME, MUSIC, EFFECTS, OUTPUT };
struct Tab { const char *name; const int *rows; int count; };
const Tab kTabs[] = {
	{ "Gameplay", kGameplay, (int)(sizeof kGameplay / sizeof *kGameplay) },
	{ "Video", kVideo, (int)(sizeof kVideo / sizeof *kVideo) },
	{ "Sound", kSound, (int)(sizeof kSound / sizeof *kSound) },
};
const int kTabCount = (int)(sizeof kTabs / sizeof *kTabs);

int g_loaded, g_tab, g_sel;

/* Music Volume and Effects Volume are the game's own settings, which Roboy's menu changes too. The game keeps
   them in the save, so a change would be lost with a game not saved, or undone as it puts an older state back (after a
   test run or the tutorial). Once changed in either menu they are in the ini, and the game is given those
   whenever it has loaded, begun or put back its data. */
int g_volumesKept;

void KeepVolumes(float music, float effects) {
	const float now[2] = { music, effects };
	for (int i = 0; i < 2; i++) {
		Setting &s = g_set[MUSIC + i];
		if (g_volumesKept && now[i] == s.value) continue;
		char v[16];
		s.value = now[i];
		_snprintf(v, sizeof v, "%.2f", now[i]);
		v[sizeof v - 1] = 0;
		os_ini_set(s.section, s.key, v);
	}
	g_volumesKept = 1;
}

// the file's value: trailing blanks and a comment taken off
void Read(const Setting &s, char *out, int n) {
	os_ini_get(s.section, s.key, "", out, n);
	char *e = strchr(out, ';');
	if (!e) e = out + strlen(out);
	while (e > out && (e[-1] == ' ' || e[-1] == '\t')) e--;
	*e = 0;
}

void Write(const Setting &s, const char *value) { os_ini_set(s.section, s.key, value); }

void Load() {
	char v[64];
	for (int i = 0; i < COUNT; i++) {
		Setting &s = g_set[i];
		Read(s, v, sizeof v);
		if (s.count == 0) {
			float d = i == VOLUME ? 0.5f : i == BOOST_STRENGTH ? 0.55f : i == OBJ_DIST ? 2.0f
			        : i == MENU_CLEAR ? 0.05f : 1.0f;
			s.value = v[0] ? (float)atof(v) : d;
			if (s.value < s.min) s.value = s.min;
			if (s.value > s.max) s.value = s.max;
			continue;
		}
		s.choice = -1;
		for (int k = 0; k < s.count; k++)
			if (!_stricmp(v, s.options[k].ini)) s.choice = k;
		if (s.choice < 0) {   // the file's other spellings
			if (s.options == kOffOn || s.options == kWindow) s.choice = v[0] == '1' ? 1 : 0;
			else if (s.options == kMSAA || s.options == kAniso) s.choice = atoi(v) > 1 ? -1 : 0;
			else if (s.options == kWide && !strcmp(v, "0")) s.choice = 0;
			else if (s.options == kWide && !v[0]) s.choice = 1;   // the default, auto
			else if (s.options == kScale && !v[0]) s.choice = 0;
			else if (s.options == kRenderer) s.choice = 0;
			else if (s.options == kBoost) s.choice = !_stricmp(v, "0") ? 2 : 0;
			else if (s.options == kAA || s.options == kOutput) s.choice = 0;
			else if (s.options == kTestRuns) s.choice = !strcmp(v, "1") ? 1 : 0;
		}
		if (s.choice < 0 && (s.options == kMSAA || s.options == kAniso)) {   // the next smaller one
			int n = atoi(v), best = 0;
			for (int k = 0; k < s.count; k++)
				if (atoi(s.options[k].ini) <= n) best = k;
			s.choice = best;
		}
		if (s.choice < 0) {   // kept as written (a widescreen shape such as 21:9)
			strncpy(s.other, v, sizeof s.other - 1);
			s.other[sizeof s.other - 1] = 0;
		}
		s.started = s.choice;
	}
	// camera and boost: the defaults when the file has nothing
	char c[8], e[8];
	Read(g_set[MUSIC], c, sizeof c);
	Read(g_set[EFFECTS], e, sizeof e);
	g_volumesKept = c[0] && e[0];
	Read(g_set[CAMERA], c, sizeof c);
	if (!c[0]) g_set[CAMERA].choice = g_set[CAMERA].started = 1;
	Read(g_set[POP_IN], c, sizeof c);
	if (!c[0]) g_set[POP_IN].choice = g_set[POP_IN].started = 1;
	Read(g_set[LETTERBOX], c, sizeof c);
	if (!c[0]) g_set[LETTERBOX].choice = g_set[LETTERBOX].started = 1;
	g_loaded = 1;
}

void Apply(int id) {
	const Setting &s = g_set[id];
	switch (id) {
	case CAMERA: case CAM_INVERT_X: case CAM_INVERT_Y: case CAM_SPEED:
		port_camera_set(g_set[CAMERA].choice == 1, g_set[CAM_INVERT_X].choice == 1, g_set[CAM_INVERT_Y].choice == 1,
		                g_set[CAM_SPEED].value);
		break;
	case BOOST: case BOOST_STRENGTH: {
		static const int mode[] = { 2, 1, 0 };   // On, Smooth, Original
		port_boost_set(mode[g_set[BOOST].choice < 0 ? 0 : g_set[BOOST].choice], g_set[BOOST_STRENGTH].value);
		break;
	}
	case VOLUME: port_sound_set_gain(s.value); break;
	case MUSIC: case EFFECTS: port_game_volumes_set(g_set[MUSIC].value, g_set[EFFECTS].value); break;
	case OUTPUT: port_sound_set_output(s.choice); break;
	case OBJ_DIST: port_obj_dist_set(s.value); break;
	case POP_IN: port_stage_fix_set(s.choice == 1); break;
	case HUD_SCALE: port_hud_scale_set(s.value); break;
	case LETTERBOX: port_letterbox_set(s.choice == 1); break;
	case SKIP_LOGOS: port_skip_intro_set(s.choice == 1); break;
	case TEST_RUNS: port_early_testruns_set(s.choice); break;
	case WINDOW: window_set_fullscreen(s.choice == 1); break;
	case AA: rb_set_aa(s.options[s.choice].ini); break;
	case ANISO: render_set_aniso(atoi(s.options[s.choice].ini)); break;
	case VSYNC: rb_set_vsync(s.choice == 1); break;
	}
}

int Selectable(int tab, int row) { return row >= 0 && row < kTabs[tab].count && kTabs[tab].rows[row] >= 0; }

void FirstRow() {
	g_sel = 0;
	while (g_sel < kTabs[g_tab].count && !Selectable(g_tab, g_sel)) g_sel++;
}

} // namespace

extern "C" {

// at start (settings.cpp, once the ini is read): the values as the file has them
void host_settings_load(void) {
	if (!g_loaded) Load();
	Apply(OUTPUT);   // (the device opens later, with it)
}

// the game's volumes were changed, in Roboy's menu or here
void __cdecl port_volumes_changed(float music, float effects) {
	if (g_loaded) KeepVolumes(music, effects);
}

// the game has other data now (loaded, begun, put back): the volumes kept, if any were
void __cdecl port_volumes_kept(float *music, float *effects) {
	if (!g_loaded || !g_volumesKept) return;
	*music = g_set[MUSIC].value;
	*effects = g_set[EFFECTS].value;
}

// the menus' boxes' fill (render/overlay.h): opaque less Menu Transparency
float xbox_MenuOpacity(void) {
	return g_loaded ? 1.0f - g_set[MENU_CLEAR].value : 0.95f;
}

// the pause menu opens the page: the values as they are now (the window mode can change by F11)
void host_settings_enter(void) {
	if (!g_loaded) Load();
	g_set[WINDOW].choice = window_is_fullscreen() ? 1 : 0;
	port_game_volumes_get(&g_set[MUSIC].value, &g_set[EFFECTS].value);
	if (!Selectable(g_tab, g_sel)) FirstRow();
}

void host_settings_tab(int d) {
	g_tab = (g_tab + d + kTabCount) % kTabCount;
	FirstRow();
}

void host_settings_move(int d) {
	const Tab &t = kTabs[g_tab];
	for (int i = 0; i < t.count; i++) {
		g_sel = (g_sel + d + t.count) % t.count;
		if (Selectable(g_tab, g_sel)) return;
	}
}

// left (-1) or right (+1) on the picked row: the next choice, saved and applied
void host_settings_change(int d) {
	if (!Selectable(g_tab, g_sel)) return;
	int id = kTabs[g_tab].rows[g_sel];
	Setting &s = g_set[id];
	char v[24];
	if (s.count == 0) {
		float n = s.value + d * s.step;
		n = (float)(int)(n / s.step + (n >= 0 ? 0.5f : -0.5f)) * s.step;   // on the steps
		if (n < s.min) n = s.min;
		if (n > s.max) n = s.max;
		if (n == s.value) return;
		s.value = n;
		_snprintf(v, sizeof v, "%g", n);
	} else {
		int c = s.choice < 0 ? (d > 0 ? 0 : s.count - 1) : s.choice + d;
		if (c < 0) c = s.count - 1;
		if (c >= s.count) c = 0;
		s.choice = c;
		_snprintf(v, sizeof v, "%s", s.options[c].ini);
	}
	v[sizeof v - 1] = 0;
	if (id == MUSIC || id == EFFECTS) g_volumesKept = 0;   // (KeepVolumes writes both)
	else Write(s, v);
	if (s.live) Apply(id);
	port_log("settings: %s %s%s\n", s.name, v, s.live ? "" : " (from the next start)");
}

// what the renderer draws (render/overlay.h)
int xbox_SettingsTabCount(void) { return kTabCount; }
const char *xbox_SettingsTabName(int i) { return i >= 0 && i < kTabCount ? kTabs[i].name : ""; }
int xbox_SettingsTab(void) { return g_tab; }
int xbox_SettingsRowCount(void) { return kTabs[g_tab].count; }
int xbox_SettingsSel(void) { return g_sel; }

// a row's name: "\x01" and the name for a heading; "*" after a setting changed for the next start
const char *xbox_SettingsRowName(int row) {
	static char buf[48];
	if (row < 0 || row >= kTabs[g_tab].count) return "";
	int id = kTabs[g_tab].rows[row];
	if (id < 0) {
		_snprintf(buf, sizeof buf, "\x01%s", kHeadings[-1 - id]);
	} else {
		const Setting &s = g_set[id];
		_snprintf(buf, sizeof buf, "%s%s", s.name, !s.live && s.choice != s.started ? "*" : "");
	}
	buf[sizeof buf - 1] = 0;
	return buf;
}

const char *xbox_SettingsRowValue(int row) {
	static char buf[32];
	if (!Selectable(g_tab, row)) return "";
	const Setting &s = g_set[kTabs[g_tab].rows[row]];
	if (s.count == 0) _snprintf(buf, sizeof buf, s.format, s.value * s.show);
	else _snprintf(buf, sizeof buf, "%s", s.choice < 0 ? s.other : s.options[s.choice].label);
	buf[sizeof buf - 1] = 0;
	return buf;
}

// Y: the help box shown or hidden
void host_settings_help(void) { g_help = !g_help; }

// the picked setting's help, while the help box is shown ("" when hidden)
const char *xbox_SettingsHelp(void) {
	if (!g_help || !Selectable(g_tab, g_sel)) return "";
	return kHelp[kTabs[g_tab].rows[g_sel]];
}

// 1: some setting was changed for the next start ("* Requires game restart to apply!")
int xbox_SettingsRestart(void) {
	for (int i = 0; i < COUNT; i++)
		if (!g_set[i].live && g_set[i].choice != g_set[i].started) return 1;
	return 0;
}

}
