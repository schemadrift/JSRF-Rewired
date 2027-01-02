/* port/host/host.h -- what the host's parts share. */
#ifndef PORT_HOST_H
#define PORT_HOST_H
#ifdef __cplusplus
extern "C" {
#endif
void host_paths_init(void);
void host_saves_init(void);      /* the Savegame folder, once the game's files are found (saves.cpp) */
void host_settings_init(void);   /* jsrf_rewired.ini: scale, full screen, volume (settings.cpp) */
void host_crash_init(void);
void host_thread_load_init(void);   // thread_load.cpp
const char *host_game_dir(void);
unsigned long host_title_id(void);
int host_game_found(void);       /* 0 after telling the player they aren't (message.cpp) */
void host_files_check(void);     /* tells the player which of the game's files are missing (file_check.cpp) */
enum { MESSAGE_LINES = 13, MESSAGE_WIDTH = 96 };
void host_message_line(const char *format, ...);   /* the title, then a line each: ends the game (message.cpp) */
int host_kernel_init(void);      /* the Xbox's memory and the GPU's registers (xbox_kernel.cpp) */
void host_quit_frame(void);      /* at each flip, before the quit window's hold (quit_window.cpp) */
void host_pause_frame(void);     /* and the pause menu's: what the game offers (pause_menu.cpp) */
void host_screen_init(const char *setting);   /* [video] widescreen: the game's screen width (screen.cpp) */
void host_skip_frame(void);      /* at each flip: "Skipping cutscenes" off when done (cutscene_skip.cpp) */
#ifdef __cplusplus
}
#endif
#endif
