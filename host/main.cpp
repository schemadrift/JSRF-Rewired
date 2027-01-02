/* port/host/main.cpp -- the port's entry: what the game's main (JSRF/Jet2.cpp) does, after the host is
   set up. */
#include <stddef.h>
#include <stdlib.h>
#pragma pack(push, 4)   // the game's headers, as its units see them (/Zp4; build_port.sh)
#include "../jet2/src/JSRF/Event/Action.hpp"
#pragma pack(pop)
#include "port_log.h"
#include "host.h"
#include "../os/os.h"

#define PORT_VERSION "p306"   // each build sent is kept with its PDB under this name
extern "C" const char *host_version(void) { return PORT_VERSION; }

extern CActMan * g_lpActMan;
extern "C" void host_watch(void *a, void *b, void *c, void *d);

// The game has stopped at an error's message and shows no frame any more, with which the window's events are
// taken where it has no thread of its own (render/window.c)
#ifdef _WIN32
extern "C" void port_halted(void) {}
#else
extern "C" void window_Pump(void);
extern "C" void port_halted(void) { window_Pump(); }
#endif

// The end, at once: the game's global objects take themselves apart through its action manager, which is
// gone or was never made (the console's program never ends)
static int End(int code) {
	port_log("the process is exiting\n");
	_Exit(code);
}

int main(int argc, char **argv) {
	(void)argc; (void)argv;
	port_log("JSRF native port %s for %s starting\n", PORT_VERSION, os_name());
	host_crash_init();
	host_thread_load_init();   // each thread's processor time (thread_load.cpp)
	if (!host_kernel_init()) return End(1);
	host_paths_init();
	host_settings_init();
	if (host_game_found()) {   // (else the game only gets as far as the message that says so)
		host_files_check();
		host_saves_init();
	}
	// the frames shown in the recomp's window (window.c, opened at the first clear)
	os_setenv("RECOMP_FB_WINDOW", "1");
	g_lpActMan = new CActMan(NULL, 0);
	g_lpActMan->Init();
	if (g_lpActMan->m_InitState < 0) port_log("the game's start-up failed: %08lx\n", (unsigned long)g_lpActMan->m_InitState);
	g_lpActMan->Idle();
	delete g_lpActMan;
	port_log("JSRF native port: the game returned\n");
	return End(0);
}
