/* JSRF Decompilation: JSRF/Musashi.cpp
Object 0x0005F180-0x0005F6AF: CMusashi, the host of the
MUSASHI graphics library and of the input manager.

Init and ReadControllers are defined ahead of the two helpers they call
(CreateControllerManager and MGameGL_Initialize), so they come out last,
behind the scalar deleting destructor.

Init writes the mapped buffer pointer into a stack slot that the compiler
shares with the dead parameter window (VC7 reuses dead parameter slots for
spilled locals), so the source has an ordinary local `float * data`.
*/

#include "Musashi.hpp"
#include "CMusashi.hpp"

extern CMGameGL * g_pMGameGLInterface;
extern CDrawFactory * g_drawFactory;
extern CQuadBatch * g_quadBatch;

// Address: 0x0005F180
// Status: matching
// port: start-up steps logged (diagnostics of the native port; nothing in the original build)
#ifdef JSRF_PORT
extern "C" void port_log(const char * fmt, ...);
#define PORT_TRACE(step, hr) port_log("start-up: %s %08lx\n", step, (unsigned long)(hr))
#include "port_screen.h"   // port: the screen's width
extern "C" int port_message_up(void);   // port: a message that ends the game (host/message.cpp)
#else
#define PORT_TRACE(step, hr) ((void)0)
#endif

CMusashi::CMusashi() {
	g_pMGameGLInterface = NULL;
	g_drawFactory = NULL;
	g_quadBatch = NULL;
	g_lpTimesNewRoman = NULL;
	g_inputManager = NULL;
	g_graphicsCOMChild = NULL;
	g_soundCOM_MAYBE = NULL;
	this->deviceCount = 0;
	this->objectCount = 0;
	this->connectedMask = 0;
}

// Address: 0x0005F1D0
// Status: matching
CMusashi::~CMusashi() {
	ShutdownAdx();
	if (g_soundCOM_MAYBE) {
		while (g_soundCOM_MAYBE->Release()) {}
		g_soundCOM_MAYBE = NULL;
	}
	if (g_drawFactory) {
		while (g_drawFactory->Release()) {}
		g_drawFactory = NULL;
	}
	if (g_pMGameGLInterface) {
		while (g_pMGameGLInterface->Release()) {}
		g_pMGameGLInterface = NULL;
	}
	MMatrix_Uninitialize();
	UninitializeSinCos();
}

// Address: 0x0005F350
// Status: matching
int CMusashi::Init(UINT * instance, UINT window) {
	this->window = window;
	this->instance = instance;
	HRESULT res;
	float * data;
	int ret = MMath_Initialize();
	if (ret >= 0 && (res = MMatrix_Initialize(0x10)) >= 0) {
		MGLCLASS settings;
		memset(&settings, 0, sizeof(settings));
		settings.multiSampleType = 0;
		settings.size = sizeof settings;
		settings.window = window;
#ifdef JSRF_PORT
		settings.width = port_screen_width();   // port: as wide as the picture is shown (host/screen.cpp)
#else
		settings.width = 640;
#endif
		settings.height = 480;
		settings.colorBits = 16;
		settings.backBufferCount = 2;
		settings.depthEnabled = 1;
		settings.stencilBuffer = 1;
		settings.vsync = 1;
		settings.textureSlots = 500;
		settings.materialCount = 0x1000;
		settings.m_MMath = MMath_ExportLibrary();
		settings.m_MMatrix = MMatrix_ExportLibrary();
		res = MGameGL_Initialize(&settings, &g_pMGameGLInterface);
		PORT_TRACE("MGameGL_Initialize", res);
		if (res >= 0 && (ret = this->CreateControllerManager(), PORT_TRACE("CreateControllerManager", ret), ret) >= 0) {
#ifdef JSRF_PORT
			// port: a message that ends the game is shown here, before any of the game's files is needed: the first
			// frame in the window holds it for good (host/message.cpp). No such frame in ten seconds: no picture
			for (int frame = 0; port_message_up() && frame < 600; frame++) {
				g_pMGameGLInterface->clear(-1);
				g_pMGameGLInterface->swapDefault();
			}
#endif
			res = g_pMGameGLInterface->CreateFont(-1, "D:\\Media\\Font\\TNRoman.bin", 2, &g_lpTimesNewRoman);
			PORT_TRACE("CreateFont", res);
			g_lpTimesNewRoman->setSomeThings(0x10, -1);
			if (res >= 0
				&& (res = CreateDrawFactory(g_pMGameGLInterface, &g_drawFactory), PORT_TRACE("CreateDrawFactory", res), res) >= 0
				&& (res = g_drawFactory->createChild(0x10, 0, &g_quadBatch), PORT_TRACE("createChild", res), res) >= 0) {
				this->CreateShaders();
				for (UINT stage = 0; stage < 4; stage++) {
					g_textureOps[stage] = 2;
					g_pMGameGLInterface->setTextureOps(stage, 2);
					g_texIndexPerStage[stage] = -1;
				}
				g_pMGameGLInterface->setFogEnable(FALSE);
				g_fogEnable = FALSE;
				g_pMGameGLInterface->SetAlphaTestEnable(TRUE);
				g_pMGameGLInterface->SetMipFilterLinear(0, 1);
			}
		}
	}
#ifdef JSRF_PORT
	// port: the original goes on with no graphics object when start-up fails; stop here instead
	if (g_pMGameGLInterface == NULL) return res < 0 ? res : 0x80004005;
#endif
	res = g_pMGameGLInterface->createChild(&g_graphicsCOMChild);
	if (res >= 0) {
		g_graphicsCOMChild->setFirstToSecond();
		res = CreateSoundSystem(0, (IUnknown * *)&g_soundCOM_MAYBE, NULL);
		PORT_TRACE("CreateSoundSystem", res);
		if (res >= 0 && (res = StartADX(), PORT_TRACE("StartADX", res), res) >= 0
			&& (res = g_pMGameGLInterface->CreateBuffers(2, 1, 0, 0, &this->buffer)) >= 0
			&& (ret = this->buffer->LockVertices((BYTE * *)&data, 0)) >= 0) {
			data[2] = -1.0f;
			data[1] = -1.0f;
			data[0] = -1.0f;
			this->buffer->UnlockVertices();
		}
	}
	return res;
}

// Address: 0x0005F590
// Status: matching
// Reads the controllers again: the manager reports how many it sees (zero
// when it works); every connected controller of the mask has its state
// copied and its rumble updated. When the manager fails it is released and
// made anew (and g_controllerReconnected_MAYBE is left at 1).
// The result is a local that is E_FAIL without a manager: tested after the
// merge it is compared with the zero register (cmp eax, ebp), where a test of
// the call itself gives test eax, eax. The port argument of openDevice is a
// UINT taking (BYTE)connectedIndex (the original zero-extends it, movzx;
// a BYTE parameter is pushed without it).
void CMusashi::ReadControllers() {
	UINT i = 0;
	g_controllerReconnected_MAYBE = 0;
	HRESULT hr = E_FAIL;
	if (g_inputManager) {
		hr = g_inputManager->PollDevices(&this->deviceCount, &this->objectCount);
	}
	if (hr == S_OK) {
		memset(this->controllers, 0, sizeof(this->controllers));
		UINT connectedIndex = 0;
		PadState * controller = this->controllers;
		for (; i < 4; i++, controller++) {
			controller->hat = -1;
			if (this->connectedMask & (1 << i)) {
				IInputDevice * device;
				if (g_inputManager->FindDevice((void *)4, (BYTE)connectedIndex, &device) >= 0) {
					TrackerInfo info;
					if (device->GetTrackerInfo(&info) >= 0) {
						*controller = *(PadState *)info.state;
					}
					g_rumble.Update(i, connectedIndex, device);
					if (device) {
						device->Release();
						device = NULL;
					}
				}
				connectedIndex++;
			}
		}
		return;
	}
	if (g_inputManager) {
		g_inputManager->Release();
		g_inputManager = NULL;
	}
	this->CreateControllerManager();
	g_controllerReconnected_MAYBE = 1;
}

// Address: 0x0005F250
// Status: matching
int CMusashi::CreateControllerManager() {
	int ret = CreateInputManager((UINT)this->instance, this->window, 0, &g_inputManager, NULL);
	if (ret >= 0) {
		this->connectedMask = XGetDevices(&XDEVICE_TYPE_GAMEPAD_TABLE);
	}
	memset(this->controllers, 0, sizeof(this->controllers));
	for (int i = 0; i < 4; i++) {
		this->controllers[i].hat = -1;
	}
	return ret;
}

// Address: 0x0005F2C0
// Status: matching
// Makes the graphics device and initializes it; on failure the device is
// released and *out is cleared.
HRESULT __stdcall MGameGL_Initialize(MGLCLASS * settings, CMGameGL * * out) {
	CMGameGL * gameGL = NULL;
	HRESULT created = MGameGLCreate(&gameGL);
	if (created >= 0) {
		HRESULT res = gameGL->Initialize(settings);
		if (res >= 0) {
			*out = gameGL;
			return 0;
		}
		while (gameGL->Release()) {}
		*out = NULL;
		return res;
	}
	*out = NULL;
	return created;
}

// Address: 0x0005F330
// Status: matching
// CMusashi::`scalar_deleting_destructor', generated with the vtable.
