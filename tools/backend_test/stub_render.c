/* what the renderer (render.c) asks of the port beside stub.c: no menus, no notes, no write-watch */
#define NONE(f) int f() { return 0; }
#define NO_TEXT(f) const char *f() { return ""; }
NONE(GetTickCount) NONE(InterlockedExchange) NONE(Sleep) NONE(window_Accepts)
NONE(window_PresentPixels) NONE(xbox_DialogOpen) NONE(xbox_HoldClock) NONE(xbox_ListMenuClear)
NONE(xbox_ListMenuCount) NONE(xbox_ListMenuOpen) NONE(xbox_ListMenuPickable) NONE(xbox_ListMenuSel)
NONE(xbox_PhotoShotTake) NONE(xbox_QuitDialogOpen) NONE(xbox_QuitDialogPoll)
NONE(xbox_QuitDialogSel) NONE(xbox_QuitTitleOK) NONE(xbox_SettingsOpen) NONE(xbox_SettingsRestart)
NONE(xbox_SettingsRowCount) NONE(xbox_SettingsSel) NONE(xbox_SettingsTab)
NONE(xbox_SettingsTabCount) NONE(xbox_gw_clean) NONE(xbox_gw_enabled) NONE(xbox_gw_host_write)
NONE(xbox_gw_mark)
NO_TEXT(xbox_ListMenuItem) NO_TEXT(xbox_ListMenuTitle) NO_TEXT(xbox_SettingsHelp)
NO_TEXT(xbox_SettingsRowName) NO_TEXT(xbox_SettingsRowValue) NO_TEXT(xbox_SettingsTabName)
unsigned long long GetTickCount64() { return 0; }
double ws_fill_latch() { return 0.0; }
float xbox_MenuOpacity() { return 1.0f; }
volatile int g_xbox_game_held;
int g_xbox_timer_big;
char g_xbox_message[13][96], g_xbox_legend[10][40], g_xbox_note[96], g_xbox_side_rows[5][48], g_xbox_side_title[32], g_xbox_timer[24];
