/* os/os.h -- what the host asks of the system it runs on, besides the Win32 functions the game's code calls
   itself: one side in os/win, one in os/linux. */
#ifndef PORT_OS_H
#define PORT_OS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

const char *os_name(void);                        /* "Windows", "Linux" */
void        os_start(void);                       /* first thing, before any window */
const char *os_program_dir(void);                 /* the program's folder, with its separator at the end */
int         os_screen_size(int *w, int *h);       /* the main screen's, 0 when it isn't known */
void        os_setenv(const char *name, const char *value);
unsigned    os_processor(void);                   /* the one this thread runs on */
void        os_exact_sleep(void);                 /* sleeps end near the millisecond asked for, from now on */

/* jsrf_rewired.ini, beside the program (win/ini.c, linux/ini.c). A key's text as it is written after the "=",
   comment and all; set keeps every other line */
void os_ini_start(const char *defaults, int size);          /* made with these when it isn't there */
int  os_ini_ready(void);
void os_ini_get(const char *section, const char *key, const char *otherwise, char *out, int size);
int  os_ini_set(const char *section, const char *key, const char *value);

/* The Xbox's 64 MB of RAM at 0x80000000 (arena.c). watch: with a record kept of the pages written.
   0: it can't be had there; 1: there; 2: with the record */
int  os_arena_map(int watch);
/* pages (from the start of the RAM) written since the last call, at most `most`: ask again when that many
   came back. -1 when the record can't be read */
int  os_arena_written(uint32_t *pages, int most);

/* The program's threads, for the report of what each costs (host/thread_load.cpp) */
typedef void (*OsThread)(void *context, uint32_t id, unsigned long long spent);   /* its processor time so far, in 100 ns */
void os_threads(OsThread each, void *context);
void os_thread_name(uint32_t id, char *out, int size);
int  os_thread_looks(uint32_t id, uint32_t *at, int count);   /* where it is, that many times 2 ms apart; how many worked */
void os_place_name(uint32_t at, char *out, int size);         /* an address as the module's and an offset */
/* a line of a processor's cpufreq folder; 0 where there is none (Windows, but for Wine) */
int  os_cpu_file(unsigned core, const char *file, char *out, int size);

#ifdef __cplusplus
}
#endif
#endif
