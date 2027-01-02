/* os/linux/files.c -- the game's files on Linux: the Xbox's drives as folders, laid out as on Windows
   (os/win/host_paths.cpp), so a game folder works with either build:
     D:\ (and A:\)  the game folder (the disc's files)
     Z:\            the cache drive: <game>/cache; a read-only open of a file the game folder has is
                    served from there
     U:\            saves: <game>/Savegame (host/saves.cpp makes it and fills it)
   The game folder is the program's folder, or JSRF_GAME_DIR.

   Linux tells upper case from lower and the game's code doesn't: a name that isn't there as written is
   looked for in its folder whatever its case. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "objects.h"
#include "../os.h"
#include "../../host/port_log.h"
#include "../../host/host.h"

typedef struct Drives { char game[PATH_MAX], cache[PATH_MAX], saves[PATH_MAX]; } Drives;
static Drives s_drive;
static DWORD s_titleId;
static char s_lastFile[64];

const char *host_game_dir(void) { return s_drive.game; }
unsigned long host_title_id(void) { return s_titleId; }
const char *port_last_file(void) { return s_lastFile; }

/* ---- where the main thread's time goes outside drawing (host/d3d_native.c's slow-frame lines) ---- */
static __thread int t_main;
static uint64_t s_io[8];                  /* opens, open ticks, reads, read bytes, read ticks, waits, wait ticks */
void host_io_thread(void) { t_main = 1; }
void host_io_stats(uint64_t out[8]) { memcpy(out, s_io, sizeof s_io); }
unsigned long long io_clock(void)
{
	LARGE_INTEGER now;
	if (!t_main)
		return 0;
	QueryPerformanceCounter(&now);
	return (unsigned long long)now.QuadPart;
}
static void io_took(int what, unsigned long long from) { s_io[what]++; s_io[what == 2 ? 4 : what + 1] += io_clock() - from; }
void io_waited(unsigned long long from) { io_took(5, from); }

static BOOL fail(DWORD error) { SetLastError(error); return FALSE; }
static DWORD error_now(void)
{
	switch (errno) {
	case ENOENT: return ERROR_FILE_NOT_FOUND;
	case ENOTDIR: return ERROR_PATH_NOT_FOUND;
	case EEXIST: return ERROR_ALREADY_EXISTS;
	case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
	case ENOSPC: return ERROR_DISK_FULL;
	default: return ERROR_ACCESS_DENIED;
	}
}

/* ---- names ---- */
const char *os_program_dir(void)
{
	static char dir[PATH_MAX];
	if (!dir[0]) {
		const ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
		char *slash;
		dir[n > 0 ? n : 0] = 0;
		slash = strrchr(dir, '/');
		if (slash != NULL)
			slash[1] = 0;
		else
			strcpy(dir, "./");
	}
	return dir;
}

/* path (absolute, from the length `from` on whatever its case): each part that isn't there as written is
   looked for in its folder. 1 when all of it is there; else the parts that are have their real names */
static int find_case(char *path, size_t from)
{
	char *part = path + from;
	struct stat st;
	if (stat(path, &st) == 0)
		return 1;
	while (*part == '/')
		part++;
	while (*part) {
		char *end = strchrnul(part, '/'), was = *end;
		*end = 0;
		if (stat(path, &st) != 0) {
			const char before = part[-1];
			struct dirent *e;
			DIR *d;
			int found = 0;
			part[-1] = 0;
			d = opendir(path[0] ? path : "/");
			part[-1] = before;
			while (d != NULL && !found && (e = readdir(d)) != NULL)
				if (!strcasecmp(e->d_name, part)) {
					memcpy(part, e->d_name, strlen(part));
					found = 1;
				}
			if (d != NULL)
				closedir(d);
			if (!found) {
				*end = was;
				return 0;
			}
		}
		*end = was;
		part = end;
		while (*part == '/')
			part++;
	}
	return 1;
}

/* An Xbox path as this computer's. reading: the open only reads, so a file of the cache drive may be the
   game folder's */
static int translate(const char *xbox, int reading, char out[PATH_MAX])
{
	const char *base = NULL, *rest = xbox;
	size_t n;
	char *p;
	if (xbox[0] && xbox[1] == ':') {
		rest = xbox + 2;
		while (*rest == '\\' || *rest == '/')
			rest++;
		switch (xbox[0] & ~0x20) {
		case 'D': case 'A': base = s_drive.game; break;
		case 'U': base = s_drive.saves; break;
		case 'Z': case 'X': case 'Y':
			if (reading && *rest) {
				n = strlen(s_drive.game);
				if (snprintf(out, PATH_MAX, "%s/%s", s_drive.game, rest) >= PATH_MAX)
					return 0;
				for (p = out + n; *p; p++)
					if (*p == '\\') *p = '/';
				if (find_case(out, n))
					return 1;
			}
			base = s_drive.cache;
			break;
		default: return 0;
		}
	}
	n = base != NULL ? strlen(base) : 0;
	if (snprintf(out, PATH_MAX, "%s%s%s", base != NULL ? base : "", base != NULL ? "/" : "", rest) >= PATH_MAX)
		return 0;
	for (p = out + n; *p; p++)
		if (*p == '\\') *p = '/';
	for (p = out + strlen(out); p > out + 1 && p[-1] == '/'; )
		*--p = 0;
	if (base != NULL)
		find_case(out, n);
	return 1;
}
static int name_of(const char *xbox, int reading, char out[PATH_MAX])
{
	return translate(xbox, reading, out) ? 1 : fail(ERROR_PATH_NOT_FOUND);
}

static void make_dirs(const char *dir)
{
	char path[PATH_MAX], *p;
	snprintf(path, sizeof path, "%s", dir);
	for (p = path + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(path, 0777);
			*p = '/';
		}
	mkdir(path, 0777);
}

/* The title id from the XBE's certificate (its address is at +0x118 of the header at 0x10000) */
static DWORD title_id(const char *xbe)
{
	BYTE head[0x1000];
	DWORD base, at, id = 0;
	size_t n;
	FILE *f = fopen(xbe, "rb");
	if (f == NULL)
		return 0;
	n = fread(head, 1, sizeof head, f);
	if (n >= 0x120 && !memcmp(head, "XBEH", 4)) {
		memcpy(&base, head + 0x104, 4);
		memcpy(&at, head + 0x118, 4);
		if (fseek(f, (long)(at - base) + 8, SEEK_SET) != 0 || fread(&id, 4, 1, f) != 1)
			id = 0;
	}
	fclose(f);
	return id;
}

void host_paths_init(void)
{
	const char *env = getenv("JSRF_GAME_DIR"), *cache = getenv("RECOMP_CACHE_DIR");
	char xbe[PATH_MAX];
	size_t n;
	if (realpath(env != NULL && *env ? env : os_program_dir(), s_drive.game) == NULL)
		snprintf(s_drive.game, sizeof s_drive.game, "%s", env != NULL && *env ? env : os_program_dir());
	n = strlen(s_drive.game);
	while (n > 1 && s_drive.game[n - 1] == '/')
		s_drive.game[--n] = 0;
	snprintf(xbe, sizeof xbe, "%.4000s/SegaJSRF.xbe", s_drive.game);
	if (!find_case(xbe, n)) {
		snprintf(xbe, sizeof xbe, "%.4000s/default.xbe", s_drive.game);
		find_case(xbe, n);
	}
	s_titleId = title_id(xbe);
	port_log("game folder: %s (%s, title id %08lx)\n", s_drive.game, s_titleId ? xbe : "no XBE found", s_titleId);
	if (!s_titleId)
		port_log("  the game's files are not here: put jsrf_rewired in the game folder or set JSRF_GAME_DIR\n");
	if (cache != NULL && *cache)
		snprintf(s_drive.cache, sizeof s_drive.cache, "%s", cache);
	else
		snprintf(s_drive.cache, sizeof s_drive.cache, "%.4000s/cache", s_drive.game);
	snprintf(s_drive.saves, sizeof s_drive.saves, "%.4000s/Savegame", s_drive.game);
	/* (one brought from elsewhere may be in another case) */
	find_case(s_drive.saves, n);
	if (s_titleId)
		make_dirs(s_drive.cache);
}

/* Whether the game's files are there: nothing can run without them, so the player is told */
int host_game_found(void)
{
	struct dirent *e;
	DIR *d;
	int n = 0;
	if (s_titleId)
		return 1;
	d = opendir(s_drive.game);
	if (d == NULL)
		port_log("    the folder can't be listed (%s)\n", strerror(errno));
	else {
		while ((e = readdir(d)) != NULL)
			if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && n++ < 60)
				port_log("    %s%s\n", e->d_name, e->d_type == DT_DIR ? "/" : "");
		closedir(d);
		port_log("    %d in all\n", n);
	}
	host_message_line("The game's files are not in this folder");
	host_message_line("%s", s_drive.game);
	host_message_line(" ");
	host_message_line("Put jsrf_rewired in the folder with default.xbe and Media.");
	return 0;
}

/* ---- files ---- */
void file_object_free(FileObject *f)
{
	close(f->fd);
	f->o.kind = 0;
	free(f);
}
static FileObject *file(HANDLE h) { return (FileObject *)object_of(h, OBJ_FILE); }

/* A file of the disc that doesn't open: said once a name, with how far its path was found (the parts that
   are there have their real names) and what is in the folder where it ended */
static void say_not_opened(const char *name, const char *path, int error)
{
	static char said[8][64];
	char dir[PATH_MAX], *slash;
	struct dirent *e;
	struct stat st;
	DIR *d = NULL;
	int i, n = 0;
	for (i = 0; i < 8 && said[i][0]; i++)
		if (!strncmp(said[i], name, sizeof said[i] - 1))
			return;
	if (i == 8)
		return;
	snprintf(said[i], sizeof said[i], "%s", name);
	port_log("file not opened: %s (%s: %s)\n", name, path, strerror(error));
	snprintf(dir, sizeof dir, "%s", path);
	while (d == NULL && (slash = strrchr(dir, '/')) != NULL && slash != dir) {
		*slash = 0;
		d = opendir(dir);
	}
	if (d == NULL)
		return;
	if (stat(dir, &st) == 0)
		port_log("  %s (owner %u, mode %o) has:", dir, (unsigned)st.st_uid, (unsigned)st.st_mode & 07777);
	while ((e = readdir(d)) != NULL)
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && n++ < 40)
			port_log(" %s", e->d_name);
	closedir(d);
	port_log(" -- %d in all\n", n);
}

HANDLE WINAPI CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE like)
{
	const unsigned long long from = io_clock();
	const int writes = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
	const int reads = (access & (GENERIC_READ | GENERIC_ALL | FILE_READ_DATA)) != 0;
	int how = (writes ? reads ? O_RDWR : O_WRONLY : O_RDONLY) | O_CLOEXEC | O_LARGEFILE;
	const char *dot = strrchr(name, '.'), *media = strstr(name, "Media");
	char path[PATH_MAX];
	FileObject *f;
	struct stat st;
	int fd, there;
	HANDLE h;
	(void)share; (void)sa; (void)flags; (void)like;
	if (!name_of(name, !writes && !(access & DELETE) && disposition == OPEN_EXISTING, path))
		return INVALID_HANDLE_VALUE;
	/* the streams, opened at any time, aren't what port_last_file is asked about */
	if (!(dot && (!strcasecmp(dot, ".adx") || !strcasecmp(dot, ".sfd"))))
		snprintf(s_lastFile, sizeof s_lastFile, "%s", media ? media + 6 : name);
	there = stat(path, &st) == 0;
	switch (disposition) {
	case CREATE_NEW: how |= O_CREAT | O_EXCL; break;
	case CREATE_ALWAYS: how |= O_CREAT | O_TRUNC; break;
	case OPEN_ALWAYS: how |= O_CREAT; break;
	case TRUNCATE_EXISTING: how |= O_TRUNC; break;
	}
	fd = there && S_ISDIR(st.st_mode) ? (errno = EACCES, -1) : open(path, how, 0666);
	if (from)
		io_took(0, from);
	if (fd < 0) {
		const int error = errno;
		if (getenv("JSRF_PORT_LOGFILES"))
			port_log("open failed: %s (%s: %s)\n", name, path, strerror(error));
		else if (!strncmp(path, s_drive.game, strlen(s_drive.game)) && ((name[0] & ~0x20) == 'D' || (name[0] & ~0x20) == 'A'))
			say_not_opened(name, path, error);
		errno = error;
		SetLastError(disposition == CREATE_NEW && error == EEXIST ? ERROR_FILE_EXISTS : error_now());
		return INVALID_HANDLE_VALUE;
	}
	SetLastError(there && (disposition == CREATE_ALWAYS || disposition == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
	f = calloc(1, sizeof *f);
	f->o.kind = OBJ_FILE;
	f->o.holders = 1;
	f->fd = fd;
	h = object_handle(&f->o);
	if (h == NULL) {
		object_release(&f->o);
		return INVALID_HANDLE_VALUE;
	}
	return h;
}

BOOL WINAPI ReadFile(HANDLE h, LPVOID buf, DWORD bytes, LPDWORD done, LPOVERLAPPED ov)
{
	const unsigned long long from = io_clock();
	FileObject *f = file(h);
	DWORD got = 0;
	if (done != NULL)
		*done = 0;
	if (f == NULL)
		return FALSE;
	while (got < bytes) {
		const ssize_t n = ov != NULL ? pread64(f->fd, (char *)buf + got, bytes - got, (off64_t)(((ULONGLONG)ov->OffsetHigh << 32 | ov->Offset) + got))
		                             : read(f->fd, (char *)buf + got, bytes - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return fail(ERROR_READ_FAULT);
		if (n == 0)
			break;
		got += (DWORD)n;
	}
	if (done != NULL)
		*done = got;
	if (from) {
		s_io[3] += got;
		io_took(2, from);
	}
	return ov != NULL && got == 0 && bytes != 0 ? fail(ERROR_HANDLE_EOF) : TRUE;
}

BOOL WINAPI ReadFileEx(HANDLE h, LPVOID buf, DWORD bytes, LPOVERLAPPED ov, LPOVERLAPPED_COMPLETION_ROUTINE routine)
{
	FileObject *f = file(h);
	struct stat64 st;
	if (f == NULL)
		return FALSE;
	/* a read from the end on fails at once, as on Windows (CAsyncFile::ReadOverlapped takes that for no error) */
	if (bytes != 0 && fstat64(f->fd, &st) == 0 && ((ULONGLONG)ov->OffsetHigh << 32 | ov->Offset) >= (ULONGLONG)st.st_size)
		return fail(ERROR_HANDLE_EOF);
	if (t_main) {
		s_io[2]++;
		s_io[3] += bytes;
	}
	SetLastError(ERROR_SUCCESS);
	return async_read(f, buf, bytes, ov, routine);
}

BOOL WINAPI WriteFile(HANDLE h, LPCVOID buf, DWORD bytes, LPDWORD done, LPOVERLAPPED ov)
{
	FileObject *f = file(h);
	DWORD put = 0;
	if (done != NULL)
		*done = 0;
	if (f == NULL)
		return FALSE;
	while (put < bytes) {
		const ssize_t n = ov != NULL ? pwrite64(f->fd, (const char *)buf + put, bytes - put, (off64_t)(((ULONGLONG)ov->OffsetHigh << 32 | ov->Offset) + put))
		                             : write(f->fd, (const char *)buf + put, bytes - put);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return fail(error_now());
		put += (DWORD)n;
	}
	if (done != NULL)
		*done = put;
	return TRUE;
}
BOOL WINAPI FlushFileBuffers(HANDLE h)
{
	FileObject *f = file(h);
	return f != NULL && fdatasync(f->fd) == 0;
}
DWORD WINAPI GetFileSize(HANDLE h, LPDWORD high)
{
	FileObject *f = file(h);
	struct stat64 st;
	if (f == NULL || fstat64(f->fd, &st) != 0)
		return INVALID_FILE_SIZE;
	if (high != NULL)
		*high = (DWORD)((ULONGLONG)st.st_size >> 32);
	SetLastError(ERROR_SUCCESS);
	return (DWORD)st.st_size;
}
BOOL WINAPI SetFilePointerEx(HANDLE h, LARGE_INTEGER to, PLARGE_INTEGER now, DWORD from)
{
	FileObject *f = file(h);
	const off64_t at = f == NULL ? -1 : lseek64(f->fd, to.QuadPart, from == FILE_BEGIN ? SEEK_SET : from == FILE_CURRENT ? SEEK_CUR : SEEK_END);
	if (at < 0)
		return f == NULL ? FALSE : fail(ERROR_INVALID_PARAMETER);
	if (now != NULL)
		now->QuadPart = at;
	SetLastError(ERROR_SUCCESS);
	return TRUE;
}
DWORD WINAPI SetFilePointer(HANDLE h, LONG to, PLONG high, DWORD from)
{
	LARGE_INTEGER where, now;
	where.QuadPart = to;
	if (high != NULL) {
		where.LowPart = (DWORD)to;
		where.HighPart = *high;
	}
	if (!SetFilePointerEx(h, where, &now, from))
		return INVALID_SET_FILE_POINTER;
	if (high != NULL)
		*high = now.HighPart;
	return now.LowPart;
}
BOOL WINAPI SetEndOfFile(HANDLE h)
{
	FileObject *f = file(h);
	return f != NULL && ftruncate64(f->fd, lseek64(f->fd, 0, SEEK_CUR)) == 0;
}

/* ---- names of files ---- */
BOOL WINAPI DeleteFileA(LPCSTR name)
{
	char path[PATH_MAX];
	if (!name_of(name, 0, path))
		return FALSE;
	return unlink(path) == 0 ? TRUE : fail(error_now());
}
BOOL WINAPI MoveFileA(LPCSTR from, LPCSTR to)
{
	char a[PATH_MAX], b[PATH_MAX];
	struct stat st;
	if (!name_of(from, 0, a) || !name_of(to, 0, b))
		return FALSE;
	if (stat(b, &st) == 0)
		return fail(ERROR_ALREADY_EXISTS);
	return rename(a, b) == 0 ? TRUE : fail(error_now());
}
BOOL WINAPI CopyFileA(LPCSTR from, LPCSTR to, BOOL keep)
{
	char a[PATH_MAX], b[PATH_MAX], buf[65536];
	int in, out, ok = 1;
	ssize_t n = 0;
	if (!name_of(from, 1, a) || !name_of(to, 0, b))
		return FALSE;
	in = open(a, O_RDONLY | O_CLOEXEC | O_LARGEFILE);
	if (in < 0)
		return fail(error_now());
	out = open(b, O_WRONLY | O_CREAT | O_CLOEXEC | O_LARGEFILE | (keep ? O_EXCL : O_TRUNC), 0666);
	if (out < 0) {
		const DWORD error = keep && errno == EEXIST ? ERROR_FILE_EXISTS : error_now();
		close(in);
		return fail(error);
	}
	while (ok && (n = read(in, buf, sizeof buf)) > 0) {
		ssize_t put = 0;
		while (ok && put < n) {
			const ssize_t w = write(out, buf + put, (size_t)(n - put));
			if (w <= 0) ok = 0; else put += w;
		}
	}
	close(in);
	if (close(out) != 0 || n < 0)
		ok = 0;
	return ok ? TRUE : fail(ERROR_DISK_FULL);
}
BOOL WINAPI CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
{
	char path[PATH_MAX];
	(void)sa;
	if (!name_of(name, 0, path))
		return FALSE;
	return mkdir(path, 0777) == 0 ? TRUE : fail(errno == ENOENT ? ERROR_PATH_NOT_FOUND : error_now());
}
BOOL WINAPI RemoveDirectoryA(LPCSTR name)
{
	char path[PATH_MAX];
	if (!name_of(name, 0, path))
		return FALSE;
	return rmdir(path) == 0 ? TRUE : fail(error_now());
}
DWORD WINAPI GetFileAttributesA(LPCSTR name)
{
	char path[PATH_MAX];
	struct stat st;
	if (!name_of(name, 1, path))
		return INVALID_FILE_ATTRIBUTES;
	if (stat(path, &st) != 0) {
		SetLastError(error_now());
		return INVALID_FILE_ATTRIBUTES;
	}
	return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
BOOL WINAPI SetFileAttributesA(LPCSTR name, DWORD attributes)
{
	(void)attributes;                 /* hidden, system, archive: nothing here has them */
	return GetFileAttributesA(name) != INVALID_FILE_ATTRIBUTES;
}

/* ---- looking for files ---- */
typedef struct Find { Object o; char dir[PATH_MAX], pattern[256]; char **names; int count, next; } Find;

static int matches(const char *p, const char *s)
{
	if (!strcmp(p, "*.*"))
		return 1;
	for (; *p; p++, s++) {
		if (*p == '*') {
			while (*p == '*')
				p++;
			if (!*p)
				return 1;
			for (; *s; s++)
				if (matches(p, s))
					return 1;
			return 0;
		}
		if (!*s || (*p != '?' && tolower((BYTE)*p) != tolower((BYTE)*s)))
			return 0;
	}
	return !*s;
}
static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

void find_object_free(Object *o)
{
	Find *f = (Find *)o;
	int i;
	for (i = 0; i < f->count; i++)
		free(f->names[i]);
	free(f->names);
	f->o.kind = 0;
	free(f);
}
BOOL WINAPI FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA data)
{
	Find *f = (Find *)object_of(h, OBJ_FIND);
	if (f == NULL)
		return FALSE;
	while (f->next < f->count) {
		const char *name = f->names[f->next++];
		char path[PATH_MAX + 256];
		struct stat64 st;
		ULONGLONG t;
		snprintf(path, sizeof path, "%s/%s", f->dir, name);
		if (stat64(path, &st) != 0)
			continue;
		memset(data, 0, sizeof *data);
		data->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
		data->nFileSizeLow = (DWORD)st.st_size;
		data->nFileSizeHigh = (DWORD)((ULONGLONG)st.st_size >> 32);
		t = ((ULONGLONG)st.st_mtime + 11644473600ull) * 10000000ull;   /* 100 ns since 1601 */
		data->ftLastWriteTime.dwLowDateTime = (DWORD)t;
		data->ftLastWriteTime.dwHighDateTime = (DWORD)(t >> 32);
		data->ftCreationTime = data->ftLastAccessTime = data->ftLastWriteTime;
		snprintf(data->cFileName, sizeof data->cFileName, "%s", name);
		return TRUE;
	}
	return fail(ERROR_NO_MORE_FILES);
}
HANDLE WINAPI FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data)
{
	Find *f = calloc(1, sizeof *f);
	char *slash;
	struct dirent *e;
	DIR *d;
	int room = 0;
	HANDLE h;
	f->o.kind = OBJ_FIND;
	f->o.holders = 1;
	if (!name_of(pattern, 1, f->dir) || (slash = strrchr(f->dir, '/')) == NULL) {
		find_object_free(&f->o);
		return INVALID_HANDLE_VALUE;
	}
	snprintf(f->pattern, sizeof f->pattern, "%s", slash + 1);
	*slash = 0;
	d = opendir(f->dir[0] ? f->dir : "/");
	while (d != NULL && (e = readdir(d)) != NULL) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !matches(f->pattern, e->d_name))
			continue;
		if (f->count == room)
			f->names = realloc(f->names, (size_t)(room = room ? room * 2 : 64) * sizeof *f->names);
		f->names[f->count++] = strdup(e->d_name);
	}
	if (d != NULL)
		closedir(d);
	if (f->count)
		qsort(f->names, (size_t)f->count, sizeof *f->names, by_name);   /* the order Windows gives them in */
	h = object_handle(&f->o);
	if (h == NULL) {
		object_release(&f->o);
		return INVALID_HANDLE_VALUE;
	}
	if (!FindNextFileA(h, data)) {
		CloseHandle(h);
		SetLastError(d != NULL ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND);
		return INVALID_HANDLE_VALUE;
	}
	return h;
}
BOOL WINAPI FindClose(HANDLE h) { return CloseHandle(h); }

/* The Xbox's drives are small and the game adds up their space in 32 bits in places: at most what a
   console's partition could hold (as os/win/host_paths.cpp) */
BOOL WINAPI GetDiskFreeSpaceExA(LPCSTR dir, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER all_free)
{
	const ULONGLONG most = 4000ull * 1024 * 1024;
	ULONGLONG a = 0, t = 0, f = 0;
	char path[PATH_MAX];
	struct statvfs64 s;
	if (translate(dir, 1, path) && statvfs64(path, &s) == 0) {
		a = (ULONGLONG)s.f_bavail * s.f_frsize;
		t = (ULONGLONG)s.f_blocks * s.f_frsize;
		f = (ULONGLONG)s.f_bfree * s.f_frsize;
	}
	if (avail != NULL) avail->QuadPart = a < most ? a : most;
	if (total != NULL) total->QuadPart = t < most ? t : most;
	if (all_free != NULL) all_free->QuadPart = f < most ? f : most;
	return TRUE;
}
