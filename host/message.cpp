/* host/message.cpp -- a message that ends the game: a box in the middle of the game's window, a title, its lines and
   "Press A to close the game". The game is held at its first frame, shown for this before it reads any file
   (JSRF/Musashi.cpp; render.c, render_message_hold), and never gets further. A message box of the system's would do on a desktop, but the Steam Deck's Game Mode shows those badly
   and a controller can't answer them. Drawn by render/overlay.h. */
#define WIN32_LEAN_AND_MEAN
#include "pad.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "port_log.h"
#include "host.h"

extern "C" char g_xbox_message[MESSAGE_LINES][MESSAGE_WIDTH];   // the first the title (render_host.c)

void host_message_line(const char *format, ...) {
	int n = 0;
	while (n < MESSAGE_LINES && g_xbox_message[n][0]) n++;
	if (n == MESSAGE_LINES) return;
	va_list args;
	va_start(args, format);
	_vsnprintf(g_xbox_message[n], MESSAGE_WIDTH - 1, format, args);
	va_end(args);
	port_log("%s %s\n", n ? " " : "message:", g_xbox_message[n]);
}

extern "C" int port_message_up(void) { return g_xbox_message[0][0] != 0; }

// each frame shown while it is up: A on any controller ends the program, once it was up (the press that
// started the game may still be down)
extern "C" void xbox_MessagePoll(void) {
	static bool s_let[4];
	XINPUT_STATE st;
	for (DWORD p = 0; p < 4; p++) {
		if (!host_pad_connected(p) || host_pad_read(p, &st) != 0) continue;
		const bool down = st.Gamepad.bAnalogButtons[XINPUT_GAMEPAD_A] > 30;
		if (!down) s_let[p] = true;
		else if (s_let[p]) {
			port_log("[EXIT] closed from the message\n");
			TerminateProcess(GetCurrentProcess(), 0);
		}
	}
}
