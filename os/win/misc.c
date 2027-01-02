/* os/win/misc.c -- Windows' side of os/os.h that has no file of its own. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../os.h"

const char *os_name(void) { return "Windows"; }

void os_start(void)
{
    /* window sizes in real pixels: with display scaling Windows would otherwise stretch the window
       (blurred) and report a smaller screen */
    SetProcessDPIAware();
}

const char *os_program_dir(void)
{
    static char dir[MAX_PATH];
    if (!dir[0]) {
        DWORD n = GetModuleFileNameA(NULL, dir, MAX_PATH);
        char *slash;
        dir[n < MAX_PATH ? n : 0] = 0;
        slash = strrchr(dir, '\\');
        if (slash)
            slash[1] = 0;
        else
            strcpy(dir, ".\\");
    }
    return dir;
}

int os_screen_size(int *w, int *h)
{
    *w = GetSystemMetrics(SM_CXSCREEN);
    *h = GetSystemMetrics(SM_CYSCREEN);
    return *w > 0 && *h > 0;
}

void os_setenv(const char *name, const char *value)
{
    char s[256];
    _snprintf(s, sizeof s, "%s=%s", name, value);
    s[sizeof s - 1] = 0;
    _putenv(s);
}

unsigned os_processor(void) { return GetCurrentProcessorNumber(); }
void os_exact_sleep(void) { timeBeginPeriod(1); }
