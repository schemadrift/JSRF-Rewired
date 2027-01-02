/* host/file_check.cpp -- before the game starts: are its files all there? The game takes that for granted, as its
   disc couldn't lose any: with the title's music gone, say, it waits for it for ever. So the player is told which
   are missing, or empty (a copy that broke off), by a message that ends the game (message.cpp); all are in the log.
   What every release has is in game_files.h (tools/file_list.py). [debug] check_files=0 leaves this out. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port_log.h"
#include "host.h"
#include "../os/os.h"
#include "game_files.h"

namespace {

enum { NAME = 32, FOLDER_FILES = 1024, SHOWN = 8 };
char s_there[FOLDER_FILES][NAME];   // the names in the folder looked at, in order

int ByName(const void *a, const void *b) { return _stricmp((const char *)a, (const char *)b); }

int ReadFolder(const char *folder) {
	char path[MAX_PATH];
	WIN32_FIND_DATAA found;
	int n = 0;
	_snprintf(path, sizeof path, "D:\\Media\\%s\\*", folder);
	path[sizeof path - 1] = 0;
	HANDLE find = FindFirstFileA(path, &found);
	if (find == INVALID_HANDLE_VALUE) return 0;
	do {
		if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || strlen(found.cFileName) >= NAME) continue;
		if (!found.nFileSizeLow && !found.nFileSizeHigh) continue;
		if (n < FOLDER_FILES) strcpy(s_there[n++], found.cFileName);
	} while (FindNextFileA(find, &found));
	FindClose(find);
	qsort(s_there, n, NAME, ByName);
	return n;
}

struct Entry { const char *folder; char file[NAME]; int count; };   // no name: the whole folder

}

void host_files_check(void) {
	static Entry shown[SHOWN];
	int lines = 0, files = 0, unsaid = 0;
	char on[8];
	os_ini_get("debug", "check_files", "1", on, sizeof on);
	if (on[0] == '0') return;
	for (const auto &folder : kGameFiles) {
		static char missing[FOLDER_FILES][NAME];
		const int there = ReadFolder(folder.folder);
		int all = 0, gone = 0;
		for (const char *at = folder.files; *at; ) {
			char name[NAME] = { 0 };
			const size_t length = strcspn(at, " ");
			memcpy(name, at, length < NAME ? length : NAME - 1);
			at += length + 1;
			all++;
			if (!bsearch(name, s_there, there, NAME, ByName) && gone < FOLDER_FILES) strcpy(missing[gone++], name);
		}
		if (!gone) continue;
		port_log("files missing or empty in Media\\%s, %d of %d:", folder.folder, gone, all);
		for (int i = 0; i < gone && gone < all; i++) port_log(" %s", missing[i]);
		port_log("\n");
		files += gone;
		const bool whole = gone == all;
		for (int i = 0; i < (whole ? 1 : gone); i++) {
			const int count = whole ? gone : 1;
			if (lines == SHOWN) { unsaid += count; continue; }
			Entry &entry = shown[lines++];
			entry.folder = folder.folder;
			entry.count = count;
			if (!whole) strcpy(entry.file, missing[i]);
		}
	}
	if (!files) return;
	if (files == 1) host_message_line("A game file is missing or empty");
	else host_message_line("%d game files are missing or empty", files);
	for (int i = 0; i < lines; i++) {
		if (shown[i].file[0]) host_message_line("Media\\%s\\%s", shown[i].folder, shown[i].file);
		else host_message_line("Media\\%s (all %d files)", shown[i].folder, shown[i].count);
	}
	if (unsaid) host_message_line("and %d more, listed in jsrf_rewired.log", unsaid);
	host_message_line(" ");
	host_message_line("Copy the whole Media folder from your disc again.");
}
