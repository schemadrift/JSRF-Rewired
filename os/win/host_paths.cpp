/* port/host/host_paths.cpp -- the Xbox's drives on the PC, as the recomp lays them out:
     D:\ (and A:\)  the game folder (the disc's files)
     Z:\            the cache drive: <game>\cache; a read-only open of a file the game folder has
                    is served from the game folder, so the game finds its "cached" copies there
     U:\            saves: <game>\Savegame (host/saves.cpp makes it and fills it)
   The game calls Win32's file functions by name; here they are given in place of kernel32's
   (both the direct name and the import slot), translate the path and call the wide versions.
   The game folder is the program's folder, or JSRF_GAME_DIR. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../../host/port_log.h"
#include "../../host/host.h"

static char g_gameDir[MAX_PATH];
static char g_cacheDir[MAX_PATH];
static char g_savesDir[MAX_PATH];
static DWORD g_titleId;

const char *host_game_dir(void) { return g_gameDir; }
unsigned long host_title_id(void) { return g_titleId; }

// The host's own paths go to the W functions: the A ones are the game's, with Xbox drive letters.
static void Wide(const char *s, WCHAR *w) { MultiByteToWideChar(CP_ACP, 0, s, -1, w, MAX_PATH * 2); }
static int Exists(const char *path) {
	WCHAR w[MAX_PATH * 2];
	Wide(path, w);
	return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

static void MakeDirs(const char *dir) {
	WCHAR w[MAX_PATH * 2];
	Wide(dir, w);
	for (WCHAR *p = w + 3; *p; p++) {
		if (*p == L'\\') { *p = 0; CreateDirectoryW(w, NULL); *p = L'\\'; }
	}
	CreateDirectoryW(w, NULL);
}

// The title id from the XBE's certificate (header at 0x10000: certificate address at +0x118)
static DWORD ReadTitleId(const char *xbe) {
	FILE *f = fopen(xbe, "rb");
	DWORD id = 0;
	if (!f) return 0;
	unsigned char head[0x1000];
	size_t n = fread(head, 1, sizeof head, f);
	if (n >= 0x120 && memcmp(head, "XBEH", 4) == 0) {
		DWORD base = *(DWORD *)(head + 0x104), cert = *(DWORD *)(head + 0x118);
		DWORD off = cert - base;
		if (off + 12 <= n) id = *(DWORD *)(head + off + 8);
		else if (fseek(f, (long)off + 8, SEEK_SET) == 0 && fread(&id, 4, 1, f) != 1) id = 0;
	}
	fclose(f);
	return id;
}

void host_paths_init(void) {
	const char *env = getenv("JSRF_GAME_DIR");
	if (env && *env) {
		snprintf(g_gameDir, sizeof g_gameDir, "%s", env);
	} else {
		GetModuleFileNameA(NULL, g_gameDir, MAX_PATH);
		char *slash = strrchr(g_gameDir, '\\');
		if (slash) *slash = 0;
	}
	size_t len = strlen(g_gameDir);
	if (len && g_gameDir[len - 1] == '\\') g_gameDir[len - 1] = 0;
	char xbe[MAX_PATH];
	snprintf(xbe, sizeof xbe, "%s\\SegaJSRF.xbe", g_gameDir);
	if (!Exists(xbe)) snprintf(xbe, sizeof xbe, "%s\\default.xbe", g_gameDir);
	g_titleId = ReadTitleId(xbe);
	const char *cache = getenv("RECOMP_CACHE_DIR");
	if (cache && *cache) snprintf(g_cacheDir, sizeof g_cacheDir, "%s", cache);
	else snprintf(g_cacheDir, sizeof g_cacheDir, "%s\\cache", g_gameDir);
	snprintf(g_savesDir, sizeof g_savesDir, "%s\\Savegame", g_gameDir);
	MakeDirs(g_cacheDir);
	port_log("game folder: %s (%s, title id %08lx)\n", g_gameDir, Exists(xbe) ? xbe : "no XBE found", (unsigned long)g_titleId);
	if (!Exists(xbe)) port_log("  the game's files are not here: put jsrf_rewired.exe in the game folder or set JSRF_GAME_DIR\n");
}

// Whether the game's files are there: nothing can run without them, so the player is told
int host_game_found(void) {
	if (g_titleId) return 1;
	WCHAR dir[MAX_PATH * 2], text[MAX_PATH * 2 + 128];
	// what is there goes in the log: a file misplaced, misnamed or out of the program's reach
	Wide(g_gameDir, dir);
	wcscpy(text, dir);
	wcscat(text, L"\\default.xbe");
	SetLastError(0);
	DWORD attributes = GetFileAttributesW(text);
	port_log("  default.xbe: attributes %08lx, error %lu; in the folder:\n", attributes, attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0);
	wcscpy(text, dir);
	wcscat(text, L"\\*");
	WIN32_FIND_DATAW found;
	HANDLE find = FindFirstFileW(text, &found);
	int n = 0;
	if (find == INVALID_HANDLE_VALUE) port_log("    it can't be listed (error %lu)\n", GetLastError());
	else {
		do {
			char name[MAX_PATH * 3];
			WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name, sizeof name, NULL, NULL);
			if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
			if (n++ < 60) port_log("    %s%s, %lu KB\n", name, found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? "\\" : "", found.nFileSizeLow / 1024);
		} while (FindNextFileW(find, &found));
		FindClose(find);
		port_log("    %d in all\n", n);
	}
	host_message_line("The game's files are not in this folder");
	host_message_line("%s", g_gameDir);
	host_message_line(" ");
	host_message_line("Put jsrf_rewired.exe in the folder with default.xbe and Media.");
	return 0;
}

// An Xbox path to the PC's (UTF-16, for the W functions). readOnly: the open only reads, so a cache
// drive file may come from the game folder.
static int Translate(const char *xbox, int readOnly, WCHAR *out, int outLen) {
	char host[MAX_PATH * 2];
	const char *rest = NULL, *base = NULL;
	if (xbox[0] && xbox[1] == ':' && (xbox[2] == '\\' || xbox[2] == '/' || xbox[2] == 0)) {
		rest = xbox[2] ? xbox + 3 : xbox + 2;
		switch (xbox[0] & ~0x20) {
		case 'D': case 'A': base = g_gameDir; break;
		case 'Z': case 'X': case 'Y': {
			if (readOnly && *rest) {
				snprintf(host, sizeof host, "%s\\%s", g_gameDir, rest);
				if (Exists(host)) { base = g_gameDir; break; }
			}
			base = g_cacheDir;
			break;
		}
		case 'U': base = g_savesDir; break;
		default: base = NULL;
		}
	}
	if (base) {
		if (*rest) snprintf(host, sizeof host, "%s\\%s", base, rest);
		else snprintf(host, sizeof host, "%s\\", base);
	} else {
		snprintf(host, sizeof host, "%s", xbox);   // not an Xbox drive: as it is
	}
	for (char *p = host; *p; p++) if (*p == '/') *p = '\\';
	return MultiByteToWideChar(CP_ACP, 0, host, -1, out, outLen) > 0;
}

/* ---- the file functions, in place of kernel32's ---- */
#define PORT_WIN32(ret, name, decorated, params) \
	extern "C" ret WINAPI port_##name params __asm__("_" #name "@" #decorated); \
	extern "C" void *port_imp_##name __asm__("__imp__" #name "@" #decorated) = (void *)port_##name; \
	extern "C" ret WINAPI port_##name params

/* Where the game thread's time goes outside drawing (d3d_native.c's slow-frame lines): opening
   files, reading them (the synchronous reads, and issuing the asynchronous ones: MUSASHI's
   AsyncFile reads with ReadFileEx and is called back in an alertable wait), and sleeping or waiting
   (where an asynchronous load's time shows). Counted on the thread that presents frames. */
static volatile DWORD g_ioThread;
static uint64_t g_io[8];              /* opens, open ticks, reads, read bytes, read ticks, waits, wait ticks */
static uint64_t IoNow(void) { LARGE_INTEGER c; QueryPerformanceCounter(&c); return (uint64_t)c.QuadPart; }
static int IoMine(void) { return g_ioThread && GetCurrentThreadId() == g_ioThread; }
extern "C" void host_io_thread(void) { g_ioThread = GetCurrentThreadId(); }
extern "C" void host_io_stats(uint64_t out[8]) { memcpy(out, g_io, sizeof g_io); }
static FARPROC Real(const char *name) { return GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name); }
static HANDLE port_open(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl);

PORT_WIN32(HANDLE, CreateFileA, 28, (LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)) {
	uint64_t t0 = IoMine() ? IoNow() : 0;
	HANDLE h = port_open(name, access, share, sa, disposition, flags, tmpl);
	if (t0) { g_io[0]++; g_io[1] += IoNow() - t0; }
	return h;
}

PORT_WIN32(BOOL, ReadFile, 20, (HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)) {
	static BOOL (WINAPI *real)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
	if (!real) real = (BOOL (WINAPI *)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED))Real("ReadFile");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	BOOL r = real(h, buf, n, got, ov);
	if (t0) { g_io[2]++; g_io[3] += n; g_io[4] += IoNow() - t0; }
	return r;
}

PORT_WIN32(BOOL, ReadFileEx, 20, (HANDLE h, LPVOID buf, DWORD n, LPOVERLAPPED ov, LPOVERLAPPED_COMPLETION_ROUTINE done)) {
	static BOOL (WINAPI *real)(HANDLE, LPVOID, DWORD, LPOVERLAPPED, LPOVERLAPPED_COMPLETION_ROUTINE);
	if (!real) real = (BOOL (WINAPI *)(HANDLE, LPVOID, DWORD, LPOVERLAPPED, LPOVERLAPPED_COMPLETION_ROUTINE))Real("ReadFileEx");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	BOOL r = real(h, buf, n, ov, done);
	if (t0) { g_io[2]++; g_io[3] += n; g_io[4] += IoNow() - t0; }
	return r;
}

PORT_WIN32(void, Sleep, 4, (DWORD ms)) {
	static void (WINAPI *real)(DWORD);
	if (!real) real = (void (WINAPI *)(DWORD))Real("Sleep");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	real(ms);
	if (t0) { g_io[5]++; g_io[6] += IoNow() - t0; }
}

PORT_WIN32(DWORD, SleepEx, 8, (DWORD ms, BOOL alertable)) {
	static DWORD (WINAPI *real)(DWORD, BOOL);
	if (!real) real = (DWORD (WINAPI *)(DWORD, BOOL))Real("SleepEx");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	DWORD r = real(ms, alertable);
	if (t0) { g_io[5]++; g_io[6] += IoNow() - t0; }
	return r;
}

PORT_WIN32(DWORD, WaitForSingleObject, 8, (HANDLE h, DWORD ms)) {
	static DWORD (WINAPI *real)(HANDLE, DWORD);
	if (!real) real = (DWORD (WINAPI *)(HANDLE, DWORD))Real("WaitForSingleObject");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	DWORD r = real(h, ms);
	if (t0) { g_io[5]++; g_io[6] += IoNow() - t0; }
	return r;
}

PORT_WIN32(DWORD, WaitForSingleObjectEx, 12, (HANDLE h, DWORD ms, BOOL alertable)) {
	static DWORD (WINAPI *real)(HANDLE, DWORD, BOOL);
	if (!real) real = (DWORD (WINAPI *)(HANDLE, DWORD, BOOL))Real("WaitForSingleObjectEx");
	uint64_t t0 = IoMine() ? IoNow() : 0;
	DWORD r = real(h, ms, alertable);
	if (t0) { g_io[5]++; g_io[6] += IoNow() - t0; }
	return r;
}

// the file last opened, for what is said of its contents (port_textures.h); the streams, which are
// opened at any time, left out
static char g_lastFile[64];
extern "C" const char *__cdecl port_last_file(void) { return g_lastFile; }
static void NoteFile(LPCSTR name) {
	const char *dot = strrchr(name, '.'), *from = strstr(name, "Media");
	if (dot && (!_stricmp(dot, ".adx") || !_stricmp(dot, ".sfd"))) return;
	strncpy(g_lastFile, from ? from + 6 : name, sizeof g_lastFile - 1);
}

static HANDLE port_open(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl) {
	WCHAR w[MAX_PATH * 2];
	int readOnly = !(access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) && disposition == OPEN_EXISTING;
	if (!Translate(name, readOnly, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return INVALID_HANDLE_VALUE; }
	// No unbuffered reads: the Xbox's sectors are 512 bytes, a PC disk's may be 4096, and the game
	// aligns its reads for the Xbox's
	flags &= ~(DWORD)FILE_FLAG_NO_BUFFERING;
	NoteFile(name);
	HANDLE h = CreateFileW(w, access, share | FILE_SHARE_READ, sa, disposition, flags, tmpl);
	if (h == INVALID_HANDLE_VALUE && getenv("JSRF_PORT_LOGFILES")) port_log("open failed: %s (%lu)\n", name, GetLastError());
	return h;
}

static void FindDataToA(const WIN32_FIND_DATAW *w, WIN32_FIND_DATAA *a) {
	a->dwFileAttributes = w->dwFileAttributes;
	a->ftCreationTime = w->ftCreationTime;
	a->ftLastAccessTime = w->ftLastAccessTime;
	a->ftLastWriteTime = w->ftLastWriteTime;
	a->nFileSizeHigh = w->nFileSizeHigh;
	a->nFileSizeLow = w->nFileSizeLow;
	a->dwReserved0 = w->dwReserved0;
	a->dwReserved1 = w->dwReserved1;
	WideCharToMultiByte(CP_ACP, 0, w->cFileName, -1, a->cFileName, MAX_PATH, NULL, NULL);
	WideCharToMultiByte(CP_ACP, 0, w->cAlternateFileName, -1, a->cAlternateFileName, 14, NULL, NULL);
}

PORT_WIN32(HANDLE, FindFirstFileA, 8, (LPCSTR name, LPWIN32_FIND_DATAA data)) {
	WCHAR w[MAX_PATH * 2];
	WIN32_FIND_DATAW wd;
	if (!Translate(name, 1, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return INVALID_HANDLE_VALUE; }
	HANDLE h = FindFirstFileW(w, &wd);
	if (h != INVALID_HANDLE_VALUE) FindDataToA(&wd, data);
	return h;
}

PORT_WIN32(BOOL, FindNextFileA, 8, (HANDLE h, LPWIN32_FIND_DATAA data)) {
	WIN32_FIND_DATAW wd;
	if (!FindNextFileW(h, &wd)) return FALSE;
	FindDataToA(&wd, data);
	return TRUE;
}

PORT_WIN32(BOOL, CreateDirectoryA, 8, (LPCSTR name, LPSECURITY_ATTRIBUTES sa)) {
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 0, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return CreateDirectoryW(w, sa);
}

PORT_WIN32(BOOL, RemoveDirectoryA, 4, (LPCSTR name)) {
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 0, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return RemoveDirectoryW(w);
}

PORT_WIN32(BOOL, DeleteFileA, 4, (LPCSTR name)) {
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 0, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return DeleteFileW(w);
}

PORT_WIN32(BOOL, CopyFileA, 12, (LPCSTR from, LPCSTR to, BOOL failIfExists)) {
	WCHAR a[MAX_PATH * 2], b[MAX_PATH * 2];
	if (!Translate(from, 1, a, MAX_PATH * 2) || !Translate(to, 0, b, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return CopyFileW(a, b, failIfExists);
}

PORT_WIN32(BOOL, MoveFileA, 8, (LPCSTR from, LPCSTR to)) {
	WCHAR a[MAX_PATH * 2], b[MAX_PATH * 2];
	if (!Translate(from, 0, a, MAX_PATH * 2) || !Translate(to, 0, b, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return MoveFileW(a, b);
}

PORT_WIN32(BOOL, SetFileAttributesA, 8, (LPCSTR name, DWORD attributes)) {
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 0, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
	return SetFileAttributesW(w, attributes);
}

PORT_WIN32(DWORD, GetFileAttributesA, 4, (LPCSTR name)) {
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 1, w, MAX_PATH * 2)) { SetLastError(ERROR_PATH_NOT_FOUND); return INVALID_FILE_ATTRIBUTES; }
	return GetFileAttributesW(w);
}

// The Xbox reports its drives' free space; the PC's disk can be huge, so it is capped at what a
// console's partition could hold (the game does sums with it in 32 bits in places).
PORT_WIN32(BOOL, GetDiskFreeSpaceExA, 16, (LPCSTR name, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER freeAll)) {
	ULARGE_INTEGER a, t, f;
	WCHAR w[MAX_PATH * 2];
	if (!Translate(name, 1, w, MAX_PATH * 2) || !GetDiskFreeSpaceExW(w, &a, &t, &f)) {
		a.QuadPart = t.QuadPart = f.QuadPart = 0;
	}
	const ULONGLONG cap = 4000ull * 1024 * 1024;
	if (a.QuadPart > cap) a.QuadPart = cap;
	if (t.QuadPart > cap) t.QuadPart = cap;
	if (f.QuadPart > cap) f.QuadPart = cap;
	if (avail) *avail = a;
	if (total) *total = t;
	if (freeAll) *freeAll = f;
	return TRUE;
}
