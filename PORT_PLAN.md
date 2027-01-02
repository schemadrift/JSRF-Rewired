# JSRF native port: the plan

JSRF Rewired (until 2026-12-13 the `port` folder of JSRF-Recomp's `port` branch): Jet Set Radio
Future built from source (the Jet2 decompilation, CC0, from github.com/2Jet2Set/jet2decomp at the
commit in `JET2_COMMIT`, kept in `jet2/` with the port's changes made in the files; only
Microsoft's libraries are fetched, with the port's changes from `xdk.patch`) with Zig/clang, no
Xbox SDK, and as little emulation as possible. Started from the recomp at v316b; the renderer,
window and sound mixer are still the recomp's (`../xboxrecomp`).

## Why

The recomp runs the Xbox's x86 code translated (registers as variables, every memory
access through a translation) and draws by reading back the Xbox GPU's commands
(pushbuffers). The game itself ran on a 733 MHz Pentium III; almost all our cost
beyond that is translation. From source the game's code runs native, and its drawing
can go straight to our renderer.

## Rules

- **A clean port, not spaghetti (decided 2026-12-02).** The port ends up as its own layered
  code, not the recomp's emulation-shaped code bolted on: the game (Jet2) → Direct3D 8 (Xbox),
  DirectSound and XAPI implemented in the port's host → a small renderer interface shaped around
  what Direct3D needs (resources, state, draws), not around OpenGL calls (today's `nv2a_rb.h`:
  uniform locations, texture units) or NV2A registers → native OpenGL and Vulkan backends (no
  OpenGL-on-Vulkan `glvk` layer). Xbox vertex shaders and combiners are translated to GLSL/SPIR-V
  once, when created, not interpreted per draw. The recomp's picture features (widescreen, HUD
  scale, see-through, boost) come over as passes of the renderer, not patches in a decoder.
  Code from the recomp is moved and tidied into this shape, not linked in as it is. The interim
  pieces (push buffer, executor and decoder, `nv2a_bridge`, the shadow compare) are deleted when
  stage 3 is done.
- Build with Zig/clang only, as the recomp does: no Xbox SDK, no Microsoft compiler.
  Our own headers stand in for the XDK's (`xtl.h`, Direct3D 8 for Xbox, XAPI), written
  from what the code uses.
- No game files in the repo; players use their own copy, as with the recomp.
- Jet2 is CC0 and kept in `jet2/` (what the port builds: the game, MUSASHI, CRI; `jet2/README.md`),
  except its Microsoft libraries as decompiled (`src/XDK`), which this repository neither carries
  nor builds since p203 (the port's own Direct3D, `src/D3D`, took their place; until then
  `tools/jet2.sh` fetched them and applied `xdk.patch`). Jet2 is kept apart in `jet2/` so it can be updated
  from upstream (a three-way merge of the port's changes, as for p114). New code goes in `port/include/`, `port/src/` and
  `port/host/`; changes inside `port/jet2/` are kept few and small, each marked
  `// port:` (or under `#ifdef JSRF_PORT` where VC7's version should stay readable),
  and listed below, so an update from upstream can carry them over.

## Stages

1. **The game's code compiles natively** (32-bit x86). The game turns offsets in
   its data into 32-bit pointers in place (the stage files' rail lists, models), so
   it stays a 32-bit program until that is all found and widened. Windows (x86) and
   Linux (i386; the Deck's Steam runtime has 32-bit libraries).
   - Our headers for what the code takes from the XDK.
   - Fixes for what Clang/GCC read differently from VC7 (the decomp is written to
     match VC7's output byte for byte: inline asm, `__thiscall` details, SEH,
     matching-only tricks marked `// Quality: stand-in`).
2. **The Xbox libraries replaced** (`src/XDK` is not built): the kernel and XAPI from
   the recomp's kernel layer (files, threads, saves, the cache layer of v315), the
   game's memory at the addresses it expects (a 32-bit process can map 0x00010000 up,
   so a game pointer and our pointer are the same and the renderer's translation is
   none).
3. **Drawing without the GPU's commands**: Direct3D 8 (Xbox) implemented on the port's
   own renderer interface (see Rules) with OpenGL and Vulkan backends, as Jet2PC does on
   D3D11: no pushbuffer written and read back, no CPU vertex programs where the GPU
   can run them. The recomp's renderer work (widescreen, see-through glass, the sun
   and lens flare, the boost effect, the HUD scale) moves over where it fits.
   - Interim, if it gets running sooner: the decomp's own Xbox D3D library compiled
     natively, writing pushbuffers our NV2A renderer reads (emulation of the GPU only).
4. **Sound**: DirectSound (Xbox) and CRI ADX on the recomp's audio layer.
5. **The launcher** builds and runs the port beside the recomp.
6. Later: 64-bit and ARM (the pointers in data widened), higher frame rates
   (interpolated drawing, logic kept at 60 Hz), modern-compiler optimisation.

## How the game's code is compiled

`port/tools/probe.sh` (Zig's clang, `-target x86-windows-gnu`):

- `-DJSRF_PORT -fms-extensions -w`; C++ with `-nostdinc++` and the C files as `-std=gnu89`
  (CRI's code is C89 with undeclared calls).
- `port/include/`: `xtl.h` (MinGW's `windows.h` and `unknwn.h`, lean, then ours),
  `xbox/xd3d8.h` (Direct3D 8 for Xbox: the resource layouts, the Xbox numbering of
  formats, primitives and states, the flat `D3DDevice_*` API with the signatures of the
  decomp's library, and the state arrays the game writes into: `D3D__RenderState`,
  `D3D__TextureState`, `D3D__DirtyFlags`, `D3DSIMPLERENDERSTATEENCODE`...),
  `xbox/xdsound.h` (DirectSound for Xbox: the C entry points, mix bins, I3DL2, the
  effects image), `xbox/xapi.h` (XInput, memory units, saves, launch data, console
  settings, save signatures), `xgraphics.h`.
- `port/include/vc7/`: `<vector>`, `<list>`, `<string>`, `<stdexcept>`, `<new>` with the
  member layouts of Visual C++ 7's library (an empty allocator word first: vector 16
  bytes, list 12, string 28). The game's structures embed these at fixed offsets and
  check them with size asserts, and its code calls VC7 internals (`_Mynode()`).
- `port/include/port_prelude.h` (`-include`) with clang's `-fno-wchar`: VC7's
  `wchar_t` was `unsigned short`, and the code uses both names for one type.

Changes inside `port/jet2/` (all marked `// port:`):

| File | Why |
|---|---|
| `JSRF/Files/PlayerFileLoaders.cpp`, `JSRF/Stage/CStageObjectSet.cpp` | VC7 kept a `for` loop's variable after the loop; declared ahead (CStageObjectSet relies on `k` being 16 after its loop) |
| `JSRF/Files/FileManager.cpp`, `JSRF/Player/PlayerMethodsTwo.cpp`, `JSRF/Player/PlayerPartSettings.cpp`, `JSRF/Sound/CSoundSources.cpp` | a `goto` jumps past an initialised variable (VC7 allowed it): declaration and assignment split |
| `JSRF/Actor/ThrownPickup.cpp` | a second declaration of `PopMatrix` with `throw()` (a matching trick) left out |
| `JSRF/Mission/CMission.cpp` | `pointer > 0` made an unsigned compare, as VC7 compiled it |
| `MUSASHI/CEventGroup.cpp` | `void *` to `LPSECURITY_ATTRIBUTES` cast for `CreateEventA` |
| `MUSASHI/MGameGL.cpp` | `MultiplyForShader`: the same products in C (the asm takes a global's address with `offset`, which clang's MS asm can't) |
| `JSRF/Event/Action.hpp` | `eACTID_NOTINDEXED` is -1, not `0xFFFFFFFF`: clang makes an enum with no negative value unsigned, so `0 <= id` was always true and unindexed actions went to `m_lpActTbl[-1]` (VC7's enums are int) |
| `JSRF/Stage/CStage.cpp` | `DrawListDefault` marks the map's passes for the native path (`port_native_map_pass`: additive layers don't write depth there) |
| `CRI/cri_ext.h` | three prototypes made unprototyped: the CRI objects define them with their own pointer types |
| `JSRF/Mission/ObjectiveGroup.cpp`, `JSRF/Effect/CLightingAction.cpp`, `JSRF/Player/PlayerHelpers.cpp`, `JSRF/Stage/CPointRegistry.cpp`, `JSRF/Stage/CSysTagManager.cpp`, `JSRF/Hud/CTextRenderer.cpp`, `JSRF/Hud/CMessageWindowManager.cpp`, `JSRF/Menu/VersusTagSaves.cpp` | 17 functions defined `inline` in one unit and called from others (VC7 kept a body; clang inlines every use and keeps none): not inline in the port |

`JSRF/Jet2.cpp` (`void main`) is not compiled: the port has its own entry.

## How the port is linked

`port/build_port.sh [zig] [build dir]` compiles the 476 sources and ours and links
`jsrf_port.exe` (Windows, x86) with lld. Ours:

- `port/src/MUSASHI/MatrixStack.cpp`: the matrix stack of `MatrixStack.asm` and
  `MatrixQuaternions.asm` (34 functions) in C++ with SSE intrinsics, operation for
  operation, so the results are the same to the bit (the game's `LookAt` and
  `InverseMatrix` use the `rsqrtss`/`rcpss` approximations: the host CPU's). Checked
  against plain matrix maths (`MultiMatrix` exact; inverse, rotations, quaternion,
  look-at as expected).
- `port/src/folded.c`, written by `port/tools/folded.py` from `JSRF/aliases.asm`: the
  26 names the original's linker folded onto one body, as `/alternatename` directives
  for lld (as MSVC's link did), the names matched between the two manglings.
- `port/src/MUSASHI/ClassFactory*.cpp`: the shared `QueryInterface` of seven class
  factories, so that their vtables are made (with the Itanium ABI a vtable goes with
  the first out-of-line virtual function).
- `port/host/`: the entry (`main.cpp`, as `Jet2.cpp`), the log (`jsrf_port.log`), the
  data the game takes from the Xbox libraries (`xbox_data.cpp`: D3D's state arrays and
  tables, device tables, interface ids), contiguous memory (`xbox_memory.cpp`) and
  `xbox_stubs.cpp`, written by `port/tools/stubs.py`: a stub for each of the 212 Xbox
  SDK functions not implemented yet, which logs its name the first time and returns 0.
  Implementing one in another file of `port/host` takes it out of the stubs.

## Status

- (2026-11-30) Branch made; Jet2 imported (953 objects: 477 game, MUSASHI and CRI
  sources, 262 XDK).
- First probe (`port/tools/probe.sh`): the 477 game, MUSASHI and CRI sources with Zig
  (x86-windows-gnu, `-fms-extensions`) and a stand-in `xtl.h` that is only MinGW's
  `windows.h` and the PC `d3d8.h`: **100 compile as they are**. What stops the rest is
  nearly all the Xbox's own types, the headers' job:
  - `D3DSurface` (675 errors) and the rest of Direct3D 8 for Xbox (`D3DVBLANKCALLBACK`...);
    the decomp's `src/XDK/D3D/d3d8.h`, `d3d8types.h` cover what its own D3D library needs;
  - DirectSound for Xbox (`DSCAPS`, `LPDIRECTSOUND`, `LPDIRECTSOUNDBUFFER`,
    `DSMIXBINVOLUMEPAIR`, `DSI3DL2LISTENER`): 440;
  - XInput (`XINPUT_STATE`, `_CAPABILITIES`, `_FEEDBACK`), `LD_LAUNCH_DASHBOARD`;
  - then smaller C++ points: `using` declarations clashing with MinGW's C library (119),
    `goto` over an initialisation (17, VC7 allowed it), 11 headers not found.

- (2026-11-30) **Stage 1 done: all 476 game, MUSASHI and CRI sources compile** with our
  headers (the 477th is `Jet2.cpp`, replaced by the port's entry).
- What the objects need that none of them define (`port/tools/missing.sh`), 380 symbols:
  - Direct3D 8 (Xbox): 110 (`D3DDevice_*`, `D3DResource_*`, `Direct3D_*`, the state
    arrays and tables);
  - DirectSound (Xbox): 53; XAPI and XGraphics: 28 (XInput, saves, memory units,
    signatures, launch, `XG*Header`, `XGCompressRect`);
  - Win32 and the C library: 114, which MinGW gives;
  - the game's own C++ that is not in C++ sources (75, less the C++ runtime's):
    - `MUSASHI/MatrixStack.asm` and `MatrixQuaternions.asm` (2,000 lines of MASM: the
      matrix stack, `PushMatrix`, `Rotate*`, `TransformVertices`...): to be written in C;
    - `JSRF/aliases.asm`: names the linker folded onto one body (`LTCG::Nop0Arg`,
      `DWORDGetters::GetFirstDWORDMember`...): to be given as aliases or small bodies;
    - seven factory vtables (`CSoundFactory`, `CStreamFactory`...) to look into.

- (2026-11-30) **It links**: `jsrf_port.exe`, 3.1 MB, Windows x86, from 486 objects. The
  Xbox SDK is stubs, so it does not run the game yet; nothing here can run a Windows
  program (no Wine), so the first runs are on Windows.

- (2026-11-30) p1 on Windows: stopped at once, in graphics start-up
  (`Direct3D_GetAdapterModeCount` gave 0 modes). p2: the start of the host proper:
  - `host/d3d_device.cpp`: the adapter (modes, caps of the Xbox, format checks), the
    device with a window, the frame and depth buffers, resources with the Xbox's
    headers (formats, mip chains and surface layouts from the decomp's `pixeljar.cpp`,
    built as it is), `Clear` into the render target in memory, `Swap` showing the back
    buffer in the window (paced to 59.94 Hz), the vertical blank callback on a thread
    and the beam position. No drawing yet.
  - `host/host_paths.cpp`: the game's file calls (`CreateFileA`... in place of
    kernel32's, by name and import slot) with the Xbox drives laid out as the recomp
    does: `D:`/`A:` the game folder, `Z:` its `cache` (reads served from the game folder),
    `U:` `UDATA\<title id>` and `T:` `TDATA\<title id>` in the game folder (the title id
    from the XBE).
  - `host/xbox_xapi.cpp`: console settings (NTSC, standard AV), controllers through
    XInput (the keyboard on port 1 without one), saves with XAPI's folder names and
    `SaveMeta.xbx`, save signatures as HMAC-SHA1 with zero keys (the recomp's).
  - `host/crash.cpp`: a crash is logged with offsets that the build's PDB turns into
    functions and lines (`llvm-symbolizer --obj=jsrf_port.exe`); each build sent is kept
    with its PDB.
  - Stubs return `E_FAIL` for an `HRESULT`, so the game never uses an object it did not get.

- (2026-11-30) p3-p11, one cause each: `XGSetSurfaceHeader`; a silent DirectSound (the
  game's start-up needs sound); LookAt's matrix pointer; `XGetDevices`/`XGetDeviceChanges`
  as the Xbox counts changes; 16-byte aligned curve tables; `eACTID_NOTINDEXED` as -1.
- (2026-11-30) **p11 runs**: start-up passes every step, the game loop runs and draws
  (into stubs) until the window is closed, no crash, no stall. The window shows only the
  clear colours.

- (2026-11-30) **p12, drawing wired up** (untested): the game's Direct3D calls go to the
  Xbox's own D3D library (decomp, `-mrtd`). Its register accesses are hooked
  (`src/XDK/nv2a_bridge.cpp`); a PUT write runs the push buffer through the recomp's decoder
  and OpenGL renderer (`nv2a_pb_run`) into fb_present's window. Xbox RAM: a 64 MB arena at
  0x80000000, registers at 0xFD000000 (large-address-aware: 64-bit Windows only). A thread
  calls the library's VBlank at 59.94 Hz. The renderer's own output goes into
  `jsrf_port.log`. Build fails on lld's stdcall-to-cdecl fix-ups (one was found: a `-mrtd`
  file calling the renderer's C functions).

- (2026-12-01) p13–p33: the game runs through the title, menus and into play with the Xbox D3D
  library writing NV2A push buffers for the recomp's renderer (the interim path). Fixed on the way:
  the AV pack answer, privileged instructions, physical page 0, `-fno-auto-import` (MS inline asm and
  .refptr), Progress vtable views (two destructor slots), header dependencies in the build, and
  several of the image's adjacent-data layouts the code relies on (D3D__RenderState with its
  deferred tail, MMatrix/MMath export blocks, g_inputs[4]); CRI's priority lock kept per thread.
- **Decided (2026-12-01): the end goal is the game calling the renderer natively, with no middle
  man** (no NV2A push buffers written and decoded). The NV2A path stays only until the game side
  runs cleanly; then Direct3D (Xbox) is implemented on the renderer's backends directly.

- (2026-12-01) p34–p44: white effect textures (the shared effect records are the image's 137,
  not 25: the overflow wrote record pointers into the effect file state). Sound through the
  recomp's host DirectSound mixer (`apu/dsound_host.c`) and SDL's audio device. No music: a
  kernel wait never saw the Direct3D library clear the vertical blank event by writing its
  word, so CRI's server, paced by it, spun and its error check took the waiting decoder for a
  stuck one (p42: a wait follows the KEVENT's word). The sewers' echo: the recomp's I3DL2
  reverb, moved into `apu/i3dl2_reverb.c` and shared (p44). `jsrf_port.ini`: scale, full
  screen, volume. Confirmed on Windows: title, menus, play, controls, music, effects, echo.
- (2026-12-01) Pushed as the `port` branch, with a README marking it experimental. Jet2 is no
  longer in the repository (it includes Microsoft's libraries as decompiled): the build
  fetches it at `port/JET2_COMMIT` and applies `port/jet2.patch` (`port/tools/jet2.sh`).

- (2026-12-01) p45–p55: **native drawing, by steps, checked at every draw** (`host/d3d_native.c`).
  The library's draw, clear and swap entries hand the game's Direct3D state to the port and
  push a NO_OPERATION tag; the executor compares what it decoded with it.
  - Shadow check (p45–p51): render target, clip and scissors, raster state, fog, the pixel
    shader or fixed-function combiners, the four texture stages, the vertex program (packed
    by `nv2a_vsh_pack_program`), constants c[96..191], vertex arrays, fog mode, and the
    fixed-function matrices, texgen and lights (`port_d3d_ff` in `lazy.cpp`). All match over
    200,000 draws; a singular model-view's inverse is undefined in the library and not compared.
  - p52: draws use Direct3D's state; p53: clears too; p55: textures decode from the renderer's
    own description (`nv2a_exec_decode_gl_texture`), and flips are compared (not yet used).
    `RECOMP_D3D_NATIVE_DRAW=0` goes back to the decoded state, `RECOMP_D3D_NATIVE=0` turns it
    all off.
  - Still the executor's: vertex data and constants (streamed to the GPU), fences, the flip's
    pacing, and its own picture adjustments (widescreen, HUD, sun, see-through).
- (2026-12-01) p56–p66: flips show Swap's frame (p56). The reserved vertex constants checked
  (p57). Primitive, count, indices and vertex data checked (p59: the data never changed between
  the call and the executor's draw). p60: DrawVertices/DrawIndexedVertices leave their indices
  with the native path (a ring of its own) and push one NO_OPERATION (0x7C) in place of
  BEGIN_END and the indices. p61–p66: the vertex constants kept natively as a log of the
  library's writes (SetVertexShaderConstant, ShadowVertexShaderState, the fixed-function table,
  CommonSetViewport's c[58]/c[59], the passthrough c[0]/c[1]), applied in order to an image with
  a generation per register (`NvGlVsState.const_changed`); draws use it (p63). Every compared
  field matches over 200,000 draws.
- (2026-12-01) p58: CRI's error check set and cleared a recovered stream's error with the game's
  thread free to read it in between (damaged disc screen); kept local now. The port builds the
  renderer with `RECOMP_NO_SUN`: the game's own sun, no redesign, no lens flare of ours.
- What still goes through the push buffer and the executor: the order of everything (tags), the
  vertex arrays' setup (equal to Direct3D's), the library's own draws (the swap's copy, Begin/End
  and UP draws), fences, and the executor's picture adjustments (widescreen, HUD, see-through).
- (2026-12-01) p54: a cubic curve's point at t = 0 is the curve descriptor read as floats
  (matching code). On the Xbox that is the origin; in a 32-bit Windows process an address above
  1 GB is not, and in some runs the can thrown to the counter showed for a frame by the trick
  counter. Now the origin. **Watching**: no repeat in several runs, not yet called fixed.
- (2026-12-02) The renderer the port uses today: the recomp's OpenGL backend (3.3 core,
  `#version 330 core`); `build_port.sh` does not build the Vulkan backend. `nv2a_rb.h` is
  OpenGL-shaped and the recomp's Vulkan backend sits on `glvk` (OpenGL calls on Vulkan), so
  under the clean-port rule neither is carried over as it is.
- (2026-12-02) p67: step 1, the executor's GPU vertex path takes the draw's arrays, program and
  inputs from Direct3D at the 0x7C tag (need and kind matched the decoder at every draw). p68:
  `CAlertableThread::Suspend` made cooperative (a `SuspendThread` landing inside the heap hung
  the start-up). p69: the attributes' current values (SetVertexData*, the texture coordinate
  stomp) logged with the constants; inputs 3 and 4 still differ at some draws, source unknown.
- (2026-12-02) p71: **cleanup**. The checks of the parts proven equal (observers, comparison
  tables, reports, per-feature switches, the p65/p70 diagnostics, `port_d3d_reserved`) are gone;
  only `RECOMP_D3D_NATIVE=0` remains. `host/d3d_native.c` split by job:
  - `d3d_state.c`: render target, raster state, textures, combiners (`NvGlState`);
  - `d3d_vertex.c`: program cache, vertex arrays, fog, fixed function;
  - `d3d_constants.c`: the constant and attribute log and its image;
  - `d3d_native.c`: the per-draw ring, the library's entry points and the executor's hooks;
  - `d3d_native.h`: what they share.
- (2026-12-02) p73: **stage 3 step 1, the native draw path** (`host/d3d_draw.c`). A vertex buffer
  draw at the 0x7C tag goes from Direct3D's description straight to the renderer: the state, the
  program or fixed-function pipeline, the constants and attribute values, the arrays copied as
  stored (`nv2a_gl_map_native`), `nv2a_gl_draw_raw`. The executor keeps the order and its counts,
  and draws what the native path cannot take (passthrough, programs writing constants,
  SetModelView, unusual formats, points and lines). New from the library: the shader stage
  program and bump environment as sent, and SetVertexShader's default colours for fixed function
  (the p69 difference in inputs 3 and 4). Without the executor's picture adjustments for now
  (widescreen, HUD scale, menu depth); the see-through fix is the renderer's and still applies.
  Confirmed on Windows: the game looks right; 97% of the draws at the tag drawn natively. Known,
  low priority: the graffiti menu's three icons broken (seen before p73 too; the menu depth fix).
- (2026-12-02) p74: the passthrough program's draws (XYZRHW: HUD, 2D) natively too: the program
  CommonSetPassthroughProgram loads, drawn flat with the title's depth. Draws with no triangle
  (points, lines) are counted and not drawn, as the executor did.
  Confirmed: looks the same as p73; at the tag 683,380 of 687,474 drawn natively.
- (2026-12-02) p75: UP draws (DrawVerticesUP, DrawIndexedVerticesUP) natively: the vertices
  copied at the call into a ring of the port's (an indexed draw's in index order), the 0x7C tag
  in place of BEGIN_END and the inline array. The draw tag is cleared after a native draw, so a
  later draw the executor decodes (the swap's copy, Begin/End) no longer takes its state.
- (2026-12-03) p76-p87 reverted: p88 is p75's code again. They chased 99th Street's sign, drawn
  over the walls in front of it from far away since p73 (right with RECOMP_D3D_NATIVE=0 and with
  RECOMP_GL_WDEPTH=0, which brings back the distant flicker; Jet2PC draws it right and flickers).
  What was learnt, for when it is taken up again (the commits stay in the history):
  - the sign is a vertex program draw; the executor draws it flat (title's z, screen space) only
    by accident: its `nv2a_vsh_is_passthrough` answer is cached by decode generation and asked
    before the new program's decode, so the draw after a passthrough draw inherits it;
  - the renderer's depth bands (title's z out to w 128, 1/w beyond) assume w means the same
    distance for every draw; JSRF's projections scale z and w with the field of view (w per eye
    unit 0.62 in play, 0.77 elsewhere, 0.0077 with a near plane at 653 in the menus);
  - p85 (w divided by that scale) kept the flicker away, did not fix the sign and broke other
    things; p87 (w in near-plane units) was not tested.
- (2026-12-03) p89: rcpss and rsqrtss give the Pentium III's results (port/include/port_p3.h,
  port/src/P3Estimates.cpp, with the recomp's tables from jsrf_recomp/src/sse_p3.h). The game's
  code ran the host's instructions, whose low bits differ on AMD CPUs (the recomp's v125 problem):
  normalising, colour / 255, collision planes, shadow volumes, the 2D projections, LookAt and
  InverseMatrix. Jet2's 18 inline-asm sites call an asm helper that keeps every register
  (P3_RCPSS / P3_RSQRTSS); the matrix stack calls the C forms. The helpers were checked against
  the tables over all 2^32 inputs; the exe has no rcpss or rsqrtss left.
  Tested: no visible change.
- (2026-12-03) p90: the Skyscraper District's light pillars no longer hide the chain-link floor
  (the recomp's v237/v239). In the map's passes (`CStage::DrawListDefault`, marked through
  `port_native_map_pass`) an additive layer (destination ONE, source not ZERO) does not write
  depth; `d3dn_state` applies it, so native and executor draws both get it.
  `RECOMP_GL_ADDITIVE_DEPTH=1` keeps the game's writes.
  Confirmed fixed. Also seen: Jazz's skin drawn over other geometry, like the sign; both right
  with `RECOMP_GL_WDEPTH=0`, which brings back the distant flicker.
- (2026-12-03) p91: depth as the console stores it, the title's own 24-bit z, for every draw
  (`RECOMP_GL_WDEPTH=0` and `RECOMP_GL_FRAGDEPTH=1` by default in `main.cpp`; the native path's
  `zdirect_off` 0). The reversed 1/w depth compared w across draws whose projections scale it
  differently. The distant flicker it cured is taken to come from the mix of depth sources: 3D
  draws took GL's z, worked back from the title's screen z through clip space (a few steps
  off), while flat layers took the title's own, so coplanar layers fought. Now every draw takes
  the title's z; a fragment of a triangle with a vertex behind the eye falls back to GL's.
  Tested: the sign right, the flicker still there, so the mix of depth sources was not it.
- (2026-12-03) p92-p97 reverted: p98 is p91's code again (the sign and Jazz's skin right, the
  distant flicker there). They tried fixes for the distant flicker without its cause known; what
  was seen, for when it is taken up again with the cause found first (the commits stay in the
  history):
  - p92 (the depth bias's slope term scaled by `RECOMP_GL_SCALE`): no change seen;
  - p93 (zmax - z, the title's z counted down from the far end, in the float buffer; JSRF-PC's
    approach, github.com/spriteice/JSRF-PC, GPL, read only): the distant flicker gone, but close
    surfaces near the screen's edges flickered in and out;
  - p94/p95 (that depth through GL's own position, 0..w clip range): most of the scene missing,
    cause not found;
  - p96 (perspective-interpolated varyings): the scene drawn, every texture flickering;
  - p97 (rounded to whole steps): not tested.
  The cause of the distant flicker is not known. It is not the mix of depth sources (p91).
  JSRF-PC's notes put it at float precision near the far end of the range (the fixed-function
  sums above all); p93, which changed exactly that, made it go away, which fits but does not
  prove it. Next time: find which draws flicker (the draw log, F9) and what their depths are,
  before changing anything.

- (2026-12-03) Measured, no change made: in the draw log of play (Shibuya Terminal, near Jazz,
  99th Street) every 3D draw, the characters' vertex programs included, has the same depth
  mapping as the map, z = A - B/w with B about 12.85 million and A about 16.7806 million. So
  the game's own numbers for Jazz and the sign are on the map's scale; what puts them in front
  under the 1/w depth happens in the port's native path.
- (2026-12-03) p99, diagnostic only: an F9 draw log also covers the native path's draws, each
  with the executor's reading (CPU transform of its first vertices: z and w ranges) and what
  the native path does with it (pipeline, program size), to compare with the old path's.
- (2026-12-03) p100: the cause of Jazz's skin and 99th Street's sign drawn in front under the
  1/w depth. The native path hands a few draws back to the executor (indices spread over a
  large vertex buffer: "spread"), here a character piece (texture 815A7880) and the sign
  (80B71180). The executor marks a draw screen space (flat) when its loaded program is
  Direct3D's passthrough, and that check (nv2a_vsh_is_passthrough) cached its answer until the
  CPU next rebuilt the program's decode, which the native path almost never makes it do: the
  answer was for the last program run on the CPU, often the HUD's passthrough. Flat draws go to
  the near band, in front of every far-band draw; under the title's z (RECOMP_GL_WDEPTH=0) the
  mark did no harm. p98's log shows them as "pre", w 1; p99's logging ran the CPU transform,
  refreshed the cache and hid it. Fix: the check is keyed on the program's own changes (a
  counter bumped by every program word and start-slot write). The p99 diagnostic is removed
  and the 1/w depth is the default again (the renderer's own; main.cpp no longer sets it).
  Confirmed fixed: the sign and Jazz's skin right, and no distant flicker.
- (2026-12-03) p101: stage 3 step 1 finished, the native path takes the scattered draws too. An
  indexed draw using a scattered few of a large buffer's vertices (indices spread over more than
  twice their count, the executor's "spread" case) has the vertices it uses gathered, in the
  order first used, into a buffer of the port's, and its indices renumbered (`d3d_draw.c`:
  `renumber`, `gather`). The executor no longer draws any of the game's Direct3D draws but
  Begin/End and the swap's copy.
  Confirmed: looks right; at the 0x7C tag every draw drawn natively (1,454,339) or with no
  triangle (83,051, points and lines), none handed back.
- (2026-12-03) p102: stage 3 step 2, the executor's last draws native.
  - Begin/End: after Begin's SetState the native path takes the bracket (`port_native_begin`);
    inside it SetVertexData2f/4f go to the constant log only, and each position adds a vertex
    of every input the draw reads at its current value, kept on the game's thread
    (`d3dn_attributes_now`). End copies them into the UP ring as interleaved float4s and pushes
    the 0x7C tag; nothing else of the bracket is pushed.
  - The swap's copy: SwapCopyBlt's three vertices (position and texture coordinate) go to
    `port_native_swap_copy`, drawn with the passthrough program; its commands give way to the
    0x7C tag.
  - `d3d_native.c`: `record` (a new draw), `up_room`/`up_done` (the UP ring), shared by the UP
    draws, Begin/End and the swap's copy.
  The executor now draws nothing; it still keeps the order, clears, flips and fences.
  Confirmed: everything looks as before (title, menus, play).
- (2026-12-04) p103: stage 3 step 3, first half: the native path works at the game's calls, not
  at the push buffer's tags. Decided instead of a queue of the port's own: the renderer already
  queues its GL calls to its own thread, and the executor only stood between the call and it.
  Like a GPU that runs each command at once; Direct3D's fences make a game wait for the GPU, so
  nothing may rely on data changed between a call and its push buffer's kickoff.
  - A draw goes to the renderer when the library has set it up (`draw_now`: DrawVertices and
    DrawIndexedVertices after SetStateVB, the UP draws after SetStateUP, Begin/End at End, the
    swap's copy); a clear at Clear; the frame is shown at Swap (`port_native_present`, the
    render target it is called with, through `nv2a_present`, the executor's present split out of
    FLIP_STALL). None of their commands are pushed. A draw or clear the renderer cannot take
    (no GPU yet) is pushed as before and the executor makes it.
  - The 0x7C/0x7E/0x7D tags, their hooks and the clear and flip rings are gone; the 0x7F tag
    stays for the executor's own draws' state. The push buffer still carries the rest (state,
    fences, flips), and the executor still runs it for the fences and FLIP_STALL.
  - Not yet: the F9 draw log and the frame trace live in the executor and no longer see the
    native draws; the window title's draw count is the native path's.
  Confirmed: everything looks as before.
- (2026-12-04) p104: no console window. The exe is a Windows program (subsystem 2, set in the PE
  header by `build_port.sh`, as the large-address flag is); it still starts at main, and all its
  output goes to `jsrf_port.log` (stdout is given a descriptor first, as a program without a
  console has none).
  Confirmed: no console, the log as before.
- (2026-12-04) p105: stage 3 step 3, second half: **the executor and the command decoder are out of
  the build**; nothing reads the push buffer.
  - The library runs in its own null-hardware mode (`D3D__NullHardware`, set by the bridge at the
    first kickoff): from then on KickOff sets GET to PUT, the GPU's time to the last fence and the
    flip count to the swap count, and writes no register. That is the native path's model, every
    command done at the call, so fences and flips need nothing of ours. (Its one fence without a
    kickoff, at SwapStart, is followed in the same Swap by SwapFinish's, which kicks off.)
  - The library still writes its commands into the push buffer (its own code, built as it is);
    nothing reads them. That goes when Direct3D itself is the port's (Next, 1).
  - From the executor, moved into the port and tidied: the present (`host/d3d_present.c`: the
    60 Hz pacing, the read-back and the window) and the texture decoding the renderer asks for
    (`host/d3d_texels.c`, `nv2a_exec_decode_gl_texture`). The renderer's two widescreen values
    are shims (no squeeze, no filled sides). `nv2a_pb_exec.c` is back as the recomp has it.
  - Gone with it: `RECOMP_D3D_NATIVE`, the 0x7F tag and `native_state`, the bridge's push buffer
    run and semaphore, the F9 draw log (`RECOMP_GL_DRAWLOG`), the executor's flip statistics
    and frame dumps. A draw the renderer cannot take is not drawn; the minute's counts say why.
- (2026-12-07) p106: the tidy-up after step 3. A draw is made within its call, so what only
  bridged the call and the push buffer's run is gone:
  - the ring of draws, its tags and numbers: one draw at a time (`g_draw`, recorded at the
    start of the call, drawn before it returns);
  - the index ring: a draw reads the call's own 16-bit indices;
  - the UP copy ring: an UP draw's vertices are read where the game has them (an indexed one's
    through its indices, like any indexed draw, gathered when scattered); Begin/End keeps its
    buffer, and the swap's copy reads its three vertices from the library;
  - the constant log: each write goes straight into the image (`d3d_constants.c`), so a draw sees
    every constant written before it, the library's own during its state flush included, as
    the GPU does; Begin/End reads the attributes from the same image.
  A draw of more than 131072 vertices is refused (counted) where it was refused before.
  The F9 draw log is the native path's (`log_draw`, `draw_log_key`): each draw's kind,
  primitive, count, pipeline and program size, render target and depth surface, textures, and
  depth, bias, blend, stencil, alpha and cull state, and why it was not drawn; clears and swaps
  between them. No z or w ranges: the executor's CPU transform is gone.
- (2026-12-07) p101-p105 were lost with a workspace (committed, not pushed) and recovered from
  this plan and the session's edits: each rebuilt build has the same code and data, section by
  section, as the one tested (Zig 0.13.0).
- (2026-12-07; closed 2026-12-27: fixed) A crash in Professor K's cut scene after the tutorial, reported once (p105,
  another user): `CPlayer::DrawPlayer` (PlayerHelpers.cpp:1080) wrote through a model pointer
  that held a float (0x445d26ec), though the same lookup had worked earlier in the call. Cause
  not found; not reproduced. Next time: log the player's model index and table in event scenes.
- (2026-12-12) p107 reverted (the next build is p108): exports for dual-GPU laptops
  (`NvOptimusEnablement`, `AmdPowerXpressRequestHighPerformance`) and a message box without
  OpenGL 3.3, tried on a 2012 laptop (GT 640M, 2nd-generation Core i3, whose Intel HD 2000/3000
  has no OpenGL 3.3). Old laptops are not a target for now. Seen: without OpenGL 3.3 the port
  shows a black window, the renderer's software rasteriser having nothing to feed it since p105.
- (2026-12-12) p108: the Pentium III's tables removed (p89 undone): `rcpss` and `rsqrtss` are the
  host CPU's own again, in Jet2's 18 inline-asm sites (their original instructions, as before
  p89) and the matrix stack's `Rcp`/`Rsqrt` and `InvertStep`. `port_p3.h` and `P3Estimates.cpp`
  are gone. Their low bits differ between Intel and AMD CPUs (and from the console's); p89 had
  shown no visible change.
- (2026-12-12) p109: the F9 draw log says, for a lit fixed-function draw, its lights and where its
  normal comes from (an array, a value set earlier and what it is, or none). For the graffiti
  menu's buttons, darker than on the Xbox, and its first and third icons missing (Roboy's main
  menu right). Candidates from the recomp's notes, not yet confirmed in the port: the icons are
  1-4 steps of 24-bit depth in front of their buttons, below what the near band's 1 - z/2 holds
  in a float between 0.5 and 1 (one step 3.0e-8, the floats there 6.0e-8 apart), so icon and
  button tie (the recomp's v207b stored the menus' depth over the whole range); and the buttons
  are lit with no normal array (the recomp's v313s faced such a batch to the viewer), where the
  port takes an attribute value once ever set.
  Tested: `RECOMP_GL_WDEPTH=0` changes nothing, so not the near band's precision; every lit
  draw on both menus has a normal array, so not a stale normal. Seen in the log: the graffiti
  menu draws its buttons (2-21) and two pairs of icon parts (26-29) fixed-function and lit, and
  two more pairs (22-25) with a 12-instruction vertex program; every draw is drawn; blending is
  on (source alpha). (p109's mode names were one off: "program" was fixed function.)
- (2026-12-12) p110, diagnostic: the F9 log's mode names corrected; each draw's cull face and front
  face; a lit draw's colour material, material alpha and its colour's source (array, a value set
  earlier, or none). Two switches for one test each, to be removed: `RECOMP_DBG_NO_CULL=1` (no
  culling), `RECOMP_DBG_NO_LIGHT=1` (fixed function unlit).
- (2026-12-12) p110's runs: no culling changed nothing; unlit, which icons showed changed as the cursor
  moved. The cause is the depth after all, the recomp's own v207b/v207d: an icon is one to four
  24-bit steps in front of its button or at its depth (the later draw wins), and the usual depth
  (1 - z/2 near) loses the last step; `WDEPTH=0` loses it to rounding too, so that test said nothing.
  The renderer keeps menu depth exactly with `bg_far 2`; the port never set it.
- (2026-12-12) p111: menu screens keep exact depth. Jet2's menu code reports each frame it runs
  (`port_menu_screen()`, `include/port_menu.h`, under `JSRF_PORT`): `CActSequence::WaitEndGraffitiMenu`
  and `WaitEndVsMenu`, `CPauseScreen::DrawListCoveredPause` (also Roboy's menu) and
  `CCharacterSelectOverlay::DrawListDefault`, the four the recomp used. A report holds for its frame
  and the next; `d3dn_state` sets `bg_far 2` while it holds (`RECOMP_GL_MENU_DEPTH=0`: off). p110's
  test switches removed; its log fields kept.
- (2026-12-12) p111's run: every unselected icon shows; the first and third icons vanish while their
  button is selected. Seen: the icons are drawn with the game's depth bias (`SetDepthBias(-9)`, in
  the projection), and an animated icon (the selected one) goes through a 12-instruction vertex
  program (`CVertexShader::SetShaderConstant` mode 1, `MultiplyForShader`) instead of fixed function.
- (2026-12-12) p112, diagnostic: F9 also writes the first frame's draws to `jsrf_drawdump.txt` (the
  program and its constants, or the composite matrix, and the vertex bytes), to work out offline
  where the selected icon lands in depth against its button. To be removed.
- (2026-12-12) p112's dump, worked out offline: the selected first button is drawn by a vertex
  program, icon then face. Exactly, the icon is 1.8 depth steps in front (16763252.4 against
  16763254.2); rounded after every multiply and add, as GLSL's float arithmetic does, both come out
  16763254 and the face, drawn later, wins; rounded once per instruction the icon is at 16763253, in
  front. z/w near the far end of the range is only good to about two steps in float.
- (2026-12-12) p113: on menu screens (`bg_far 2`) the renderer builds vertex programs in an exact
  variant: each instruction in double precision, rounded to float once (`gen_vsh`, `VSH_EXACT`,
  `GL_ARB_gpu_shader_fp64`; `NvGlVsState.exact`, `nv2a_gl_prepare_vsh(..., exact)`; the recomp's
  executor passes 0). Gameplay programs are unchanged; a GPU without fp64 keeps the old ones;
  `RECOMP_GL_EXACT_VSH=0` turns it off. Both variants checked with glslangValidator. p112's dump
  removed. Fixed function is left as it is (it rounds the same way, but works here).
  Tested: fixed; every graffiti menu icon shows, selected or not.
- (2026-12-13) p114: Jet2 updated to jet2decomp `a99f368` (176 commits: names, types and stand-in
  marks; the build still matches the original byte for byte, so no behaviour changes). The port's
  changes were carried over by a three-way merge (the zero-context patch would have put pure
  insertions at stale line numbers), 23 files by hand: where Jet2 now does what the port changed
  (va_list in CRI's error functions, no gotos past declarations, `Progress` as the event part's and
  particle's class, MMath's and MMatrix's export blocks, the shared-records array of 137) Jet2's
  form is kept. New for our build: the game's units are compiled with `-fpack-struct=4` (Jet2 now
  sets `/Zp4` as a flag instead of the `#pragma pack(4)` Action.hpp left open; `main.cpp` wraps its
  include of Action.hpp in pack 4); `include/xbox/xd3d8.h` gains the Direct3D names MUSASHI now
  uses (the deferred and other render states, dirty flags, the Xbox's blend, stencil, shade, fog,
  filter, texture op and argument values, and the caps bits), the values from the library's own
  defines, the numbers the code used before and Direct3D 8's documented values (not checked by
  comparing the compiled code); `src/cri_commons.c` (from `tools/commons.py`) gives CRI's commons,
  now a MASM unit in Jet2; `src/folded.c` regenerated (42 names); `fold.h`'s stand-ins build to
  nothing in the port; FRNG's constructor and `CMiniport::ReserveInstMem` stay out of line, as VC7
  compiled them; the new jump and spare blend curve tables are 16-byte aligned.
- (2026-12-13) A character in shade with a piece lit (an arm, while the speed marks were up; in
  earlier builds too). The F9 log: characters write the stencil; the second shadow pass's volumes
  (stencil only) and its darkening quad come after them. The see-through fix held a character
  piece back and drew it at the darkening quad (screen space), after the volumes, so it wrote over
  their stencil count. `RECOMP_SEETHRU=0` and `RECOMP_SEETHRU_TINT=0` both put it right.
- (2026-12-13) p115: the renderer draws the held pieces before a stencil-only draw (stencil test and
  writes, a stencil op other than keep, no depth writes, colour masked or blended zero/one), as it
  already did before effects and overlays (`see_before`, nv2a_render.c).

## Next

As of p296 (2026-12-29). Stages 1 to 4 are done, and the native Linux program is out; stage 6 is not started.

Open faults:
1. Vulkan: black and white borders on logos and 2D pictures, OpenGL fine (issue 3). Needs the graphics card, the
   driver and a picture.
2. People behind glass, and OpenGL's late frames: open at p274, to be looked at again.

To test:
- p296's cutscene voices: the terror drones' cutscene, and the others (the log names each line that waited).
- Linux on the Deck: missions, cutscenes and photo mode.

Later:
1. Languages (issue 1). The European files have French, German, Spanish and Italian. To do: a setting (`XGetLanguage`
   always says English), the `PTE` talk files, Italian (the sixth language, taken out by `PortTextLanguages.cpp`), and
   the menus looked at in each.
2. More than 60 pictures a second, the game's logic kept at 60.
3. 64-bit, then ARM: the pointers in the game's data widened (stage 6).

## Done, by date

- (2026-12-13) Moved to its own repository, JSRF Rewired: the `port` folder's history alone (131
  commits, a stray compiler output removed from p114). Jet2 is now kept in `jet2/` at `a99f368`:
  first untouched, then the port's changes made in the files; Microsoft's libraries are still
  fetched, with `xdk.patch` (21 files). Built from the new layout, the exe's code and data are
  identical to p115's. Still outside the repository: the recomp's `xboxrecomp/` (renderer, window,
  sound mixer), found at `../xboxrecomp`.
- (2026-12-13) The way off the XDK and xboxrecomp, keeping the recomp's visuals and menus: (1) the
  sound mixer into the port; (2) the renderer and the window code into this repository as the
  port's own (a second copy, fixes go to the right one), `../xboxrecomp` gone; (3) the recomp's
  menus switched on, the sun back; (4) widescreen and the HUD scale at source level; (5) the
  port's own Direct3D, in stages, the XDK gone; (6) the renderer's Xbox GPU emulation trimmed.
- (2026-12-13) p116, step 1: the DirectSound mixer (`dsound_host.c/.h`, from andeecollard's
  jsrf-recomp, MIT, `NOTICE`) and the I3DL2 reverb (`i3dl2_reverb.c/.h`) moved from xboxrecomp's
  `src/apu` into `host/`, unchanged but for their notes. Their objects are byte-identical to
  p115's; the exe differs only by where the linker places them.
  Tested: sound fine.
- (2026-12-13) p117, step 2: the renderer and the window are the port's own, in `render/`, and
  the build no longer looks outside the repository (`../xboxrecomp` gone). From JSRF-Recomp's
  xboxrecomp, with no file or identifier named for the GPU: `nv2a_render.c` is `render.c`
  (`nv2a_gl_*` `render_*`, `NvGl*` `Rd*`, `NV_GL_*` `RD_*`), `nv2a_gl.h` `render.h`, `nv2a_rb*`
  `backend*`, `nv2a_combiner` `combiner` (`nv2a_rc_*` `combiner_*`), `fb_present.c` `window.c`
  (`xbox_FramebufferWindow*` `window_*`), `d3d8_swizzle.h` `swizzle.h`, `nv2a_gl_quit.h`
  `overlay.h`, `nv2a_tm.h` `timing.h`; glad, stb, SMAA and the font in `third_party/`. Left out or
  removed: the Vulkan mirror (`XBOXRECOMP_HAVE_VK`), the window's Vulkan frames, the executor's
  entry points nothing in the port calls (its CPU vertex drawing, mapped vertices, stats, probes,
  traces, visibility tests, read-backs to guest memory) and what only they used; the memory
  layout header (`render/host.h` declares the two things the renderer takes: the memory offset
  and the write-watch, both off in the port). `vertex_program.c` is new: only the decoding and
  packing the GPU path needs, not the CPU interpreter. Kept for the coming steps: the texture
  stand-ins, the boost effect, the window's menu, widescreen and title hooks, the overlay.
  `tools/gen_backend.py` (JSRF-Recomp's generator) writes `backend_ops.h`, `backend_names.h` and
  `backend.c` from `backend.h` and reproduces them; `gl_thread.h` is kept as written (its
  generator's output today would route more GL calls through the thread). `host/recomp_shims.c`
  is `host/render_host.c`. NOTICE carries xboxrecomp's licence and the third-party files'.
  Not yet trimmed: the backend's 23 unused entry points (wrappers, kept with the interface for a
  second backend).
  Tested: everything working.
- (2026-12-13) p118, visual improvements and menus, step 1 (settings, quit window, cutscene skip):
  - `jsrf_port.ini` gains `[video] aa` (off, fxaa, smaa_low..smaa_ultra), `msaa` (1/2/4/8),
    `anisotropic` (default 16) and `vsync`, and `[game] quit_window` and `hold_skip` (default on);
    each becomes the renderer's or the module's environment variable unless that is already set,
    and is added to an existing file when missing. Borderless DXGI presentation stays an
    environment variable (it can cost speed).
  - `host/quit_window.cpp`: L3 + R3 (keyboard F + G, new) opens the quit window the renderer
    draws (`render/overlay.h`) and holds the game at the flip (`render_quit_hold`); Quit Game,
    Quit to Title (offered while a mission runs) or Return. While it is open, and afterwards until
    each button is let go, the game reads a controller at rest; the mixer outputs silence while the
    game is held. Quit to Title is the game's own way back from a stage (as a game over's quit):
    `CMission::Exec0Default` under `JSRF_PORT` offers it each frame and, when taken, sets global
    0x199 to the title (10) and the mission's state to 0x63. `xbox_xapi.cpp`'s read is split into
    `host_pad_read` (the host's own reads, `host/pad.h`) and the game's `XInputGetState`.
  - `host/cutscene_skip.cpp`: START held 1.3 s ends a scripted event (`CEventPlayer::Exec0Event`
    under `JSRF_PORT` calls `port_cutscene_skip`, then `endEvent_MAYBE`), as the recomp's rule:
    START let go once since the event began, only playing time counts, once per event. Works on
    events not yet seen, where the game's own A/START skip doesn't.
  - The renderer's dialog stubs left `render_host.c` (the list menu and photo mode stay stubs).
- (2026-12-13) p118's run: the quit window offered Quit to Title on the title screen; with it open
  for 5 seconds or more the music stopped; the hold skip ended only the first part of the
  opening cutscene.
- (2026-12-13) p119, three fixes:
  - Quit to Title only while the sequence is in a story or versus mission
    (`CActSequence::Exec0Default` reports `eSEQUENCE_WaitEndStoryOrVsMission`,
    `port_quit_title_stage`): the title screen runs a mission behind it too. As the recomp.
  - No ADX server while the game is held (`ADXXB_ExecServerEx`, `port_game_held`): the silent
    mixer left a stream's play position still while the server, on the vertical blank's thread,
    kept counting, and after about 5 seconds ADXT took the stream for an error and stopped it (the
    recomp's v313t). The hold's time is kept (`xbox_HoldClock`, `host/render_host.c`) and
    `FileManager::Exec0Default` moves a read's start on by it, so a hold during a load is not a
    disc error (the recomp's v312d).
  - A cutscene of several events: a mission made of cutscenes has command 0xF9
    (`CMission::startBlockingCall`), which ends the mission on A or START once its first event is
    seen; a hold skip makes it go as well for half a second (`port_cutscene_skip_all`), so the
    whole cutscene goes, the first time too. Elsewhere an event beginning within a second of a
    skip is armed while START stays held, so holding on skips each part. A skipped event is still
    marked seen, as the game does (`endEvent_MAYBE`).
- (2026-12-13) p119's run: the game has no cutscene skip of its own (0xF9's seen check never holds
  in the released game, as the recomp's notes say), so its hook did nothing; holding START on
  through the parts is no way either, as some controllers turn off when START is held 2-3 s. The
  music lasted through five quit-window holds.
- (2026-12-13) p120: p119's 0xF9 hook removed. A cutscene of several events is skipped whole on
  one hold: an event beginning within 3 s of a skip is ended at once and counts as a skip in turn.
  Each event's beginning is logged with its number and the time since the last event played, to
  set the 3 s by.
- (2026-12-13) p120's run: events 200-204 of the opening went on one hold (each about 850 ms
  after the last), 205 played whole and 206 needed a hold of its own: 205's player took the freed
  204's address, and a new event was told by its address alone.
- (2026-12-13) p121: an event is told by its address and its number.
  Tested: the whole opening goes on one hold; black between the parts while they are skipped
  (each gap about 51 frames, the game's own fade and wait). Fast-forwarding them was turned down.
- (2026-12-13) p122: "Skipping cutscenes" at the bottom while parts are skipped, in the
  renderer's note box (`g_xbox_note`, as "Building Shaders"), from the first skip until 1.5 s
  after the last (`host_skip_frame` at each flip); a cutscene that plays takes it off at once.
  Tested: works.
- (2026-12-13) Step 2, widescreen, decided: the view widened (the same height, more across), the
  recomp's v187 design: the game keeps its 4:3 maths; the renderer squeezes the draws into the
  screen by k = (4/3) / the shown shape and the window stretches the frame back, so what lay past
  the 4:3 edges is shown; the game's view volume is widened by the same k so nothing there is
  culled (models, pickups and the player all go through it). Widening the projection itself (the
  recomp's v187-v187c) stretched menus and the HUD drawn through other projections. In order:
  the squeeze and culling (p123), the HUD at the edges, 4:3 screens held at 4:3, then HUD scale,
  wide menus and a wider internal frame (no loss of detail across).
- (2026-12-13) p123: `[video] widescreen` (off, auto, 16:9, any w:h; default auto) sets
  `RECOMP_WIDESCREEN` / `RECOMP_ASPECT` for the window (render/window.c). `host/d3d_wide.c`: a draw
  into the 640x480 screen is squeezed about its drawing area's middle; a 2D draw (pass-through,
  pre-transformed, or fixed function without perspective) keeps its edges, so full-screen layers
  still cover the width. Other render targets are left alone. `setSomeGlobals` (JSRF_PORT): the
  view volume's left and right sides opened to tan(fov/2) / k (`port_wide_k`,
  `include/port_wide.h`). Known, for the next steps: the HUD in the 4:3 middle; boost's copy of the
  screen holds the 4:3 view; 4:3-only screens shown wide.
- (2026-12-13) p123's run: shadows ended at the 4:3 edges. The darkening quad
  (`CMGameGL::DrawScreenQuad`, Begin/End, pre-transformed, stencil-tested) was squeezed: the
  renderer's shader no longer keeps a 2D draw's edge vertices in place (the recomp moved that
  decision to its executor, ws_k_for).
- (2026-12-13) p124: a flat full-screen layer is left full width (`d3d_wide.c`, `full_layer`): a 2D
  draw of at most 6 vertices, untextured or stencil-tested, reaching both edges within 2% (a
  triangle up to 4 widths past them), its screen x read from its vertices (pre-transformed, or
  through the fixed-function composite).
- (2026-12-13) **The port's objective, restated by its director: the game rebuilt as if made for
  modern hardware; changing the game's own code is fine as long as it plays like the original.**
  So widescreen is redone at source, without the recomp's renderer squeeze (p123/p124 replaced).
- (2026-12-13) p125, widescreen at source:
  - `host/screen.cpp`: `[video] widescreen` gives the game's screen width W (480 x the shape,
    to a multiple of 32: 864 at 16:9, 768 at 16:10, 1120 at 21:9; 640 when off); the window shows
    W:480 (`RECOMP_ASPECT`).
  - `CMusashi::Init` creates the device W x 480 (`port_screen_width`).
  - `CMGameGL::setViewport`: drawing into the screen, a region of the 640 layout across its whole
    width, or a split-screen half, stretches to the wide screen and its view widens (W/640); any
    other box is placed in the middle at its own shape. `SetProjection` widens the half angle's
    tangent by that factor (the vertical view kept; the focal length is unchanged), and
    `setSomeGlobals` takes the sides' secant from that tangent, so the game's own culling covers
    the wide view. Projected points (`g_viewportCentreX`) are given in the 640 layout.
  - The 2D (pre-transformed draws, laid out for 640) is drawn in the middle: the passthrough
    program's offset constant adds (W - 640) / 2 when drawing into the screen
    (`CommonSetPassthroughProgram`, XDK/D3D/vshader.cpp; SetRenderTarget reloads it); the swap's
    copy takes it back (present.cpp). `CMGameGL::DrawScreenQuad` across the whole viewport (the
    shadows' darkening) is drawn across the wide screen (`port_screen_2d_full`).
  - `host/d3d_wide.c`, `include/port_wide.h` and the renderer squeeze gone; the frame is drawn at
    W x 480 times the scale, so no detail is lost across.
  Next: fades and other full-screen layers drawn with 640 written in; boost's copy of the screen;
  the HUD at the screen's edges; screens made for 4:3.
- (2026-12-13) p125's run: no graphics. `CMGameGL::FindDisplayFormat` looks for a display mode of
  the screen's size among the console's modes, and there is no 864x480.
- (2026-12-13) p126: a screen wider than 640 takes the format of the 640x480 mode (JSRF_PORT). The
  miniport finds no display mode for 864x480 and simply sets none, which the port doesn't use.
- (2026-12-13) p126's run: the game runs wide, but the picture was the frame's left 640 columns at
  1x, stretched. The window takes frames from the GPU only at its own frame size, 640x480
  (`window_Accepts`), so the 864-wide frame went through the CPU path, which copies 640 columns.
  Also seen: the title animation's black bars, resting just past the 4:3 edges, now in view.
- (2026-12-13) p127: the window's frame size is the game's (`window_SetFrameSize`, from
  `host_screen_init`).
- (2026-12-13) p127's run: right shape, but still 1x. p128/p129 (diagnostics, removed again): the
  frame's GL surface was 896 wide, not 864, so the window turned it down and the CPU path showed
  it. The renderer took a target's width as pitch / bytes per pixel, and the screen's rows are
  rounded up to one of the GPU's tiled pitches (864 pixels of 16 bits in 1792 bytes; the "multiple
  of 32" in p125 did not avoid that).
- (2026-12-13) p130: a render target's width is its own (from its size), the pitch only spacing
  its rows (`d3d_state.c`).
  Tested: the wide frame shown at full resolution.
- (2026-12-13) p131, widescreen: the game's full-screen 2D layers across the wide screen, at
  source (each draws with `port_screen_2d_full` and its right edge at the screen's width): the
  fades (`CFadeManager::DrawListDefault`, which also fades the boot logos, whose cards clear the
  whole screen; `CEventCamera`'s cutscene fade; the camera's fade overlay in PlayerCameraModes),
  the shadow volumes' darkening (`CShadowVolumes::Draw`), and the cutscene bars
  (`CScreenBars::DrawListDefault`, their x stretched to the screen). The title animation (the black
  bars sweeping across and resting just past the 4:3 edges) is drawn with the 4:3 view stretched
  across the screen (`CTitleScreen::DrawAnimationStretched`, `port_screen_stretch`: SetProjection
  leaves the view unwidened), so the bars rest past the edges at any width.
  Tested: the fades and boot logos right. The title screen wrong (the logo and menu moved to the
  top left, the bars in the middle): DrawAnimationStretched called SetView again, and its LookAt
  multiplies into the current matrix. The loading screen 4:3 with black sides; the save menu's
  art shows past its 4:3 edges.
- (2026-12-13) p132: the title's stretched draw sets only the projection again. The loading screen
  (`CProgress::DrawListDefault`, `DrawListUncoveredPause`): its panel and band (sprite0) drawn
  with the 4:3 view stretched across the screen, its text (sprite1) at its own shape.
  Tested: the title and loading screen enlarged, not stretched (the logo and menu huge, the
  loading text gone): with the tangent left at the 4:3 one, the matrix's y scale (viewport width
  over height) grew with the screen too.
- (2026-12-13) p133: a stretched projection keeps the 640 layout's proportion: its y scale, focal
  length and top and bottom culling sides use the 640 layout's width (`PortLayoutWidth`), only x
  covering the wide viewport.
  Tested: the stretch right, but layers out of order in the title (the menu and PRESS START
  behind the logo), the loading screen (the text behind the panel) and the save menu (the slots'
  text over the message box); all right at 4:3. Cause: the view was widened through the
  projection's tangent, which also sets its depth and w (_33, _34, _43: the depth bias's share of
  z/w shrank by W/640, and w grew by it, moving draws across the renderer's depth bands), so
  layers set apart by depth bias changed order.
- (2026-12-13) p134: the projection keeps the game's tangent, depth and w at any width; only its x
  scale changes (`_11` = 640 / W for more across, 1 when stretched; `_22` from the 640 layout's
  width). The culling sides take the tangent across (`PortTangentAcross`), the focal length the
  640 layout's.
  Tested: the layers in order again (title, loading, save menu). The title's radio, logo and
  copyright lines came out stretched with the bars: they are all parts of the one animation.
- (2026-12-13) p135: the title animation drawn with the normal wide view; only the parts whose
  bounding sphere rests outside the 4:3 view at its last frame (the bars) have their view x spread
  by W/640, the whole time, so they cross the wide screen and rest past its edges
  (`CTitleScreen::DrawAnimationStretched`). `DrawMeshTreeAtKeys` gains a per-node hook
  (`g_portMeshAdjust`) and `PortVisitAnimated` walks the tree at a frame without drawing
  (KeyframeAnimation.cpp). The log says how many parts were found.
  Tested: the radio and logo more stretched (about 1.8x: spread twice, a group and its part).
- (2026-12-13) p136: only drawn parts with no parts below them are spread; the title logs every
  part of the animation at its last frame (centre and origin x/z against the 4:3 edge, radius,
  whether spread), to check the choice.
  Tested: still stretched but for the copyright line. The log: every part's node sits at the
  layout's corner (view x/z -0.0082, the 64 x 48 plane's corner: the eye is at (32, -24)), its
  bounding sphere centred there, so neither tells where a part is drawn; 46 of 47 were taken.
  The radii set the bars apart: 20 parts of 29.5 (two groups of 10), the rest 0.7 to 12.8.
- (2026-12-13) p137: the title's bars are told by their size (leaf parts with a bounding radius at
  least 3/4 of the largest), and only they are spread.
  Tested: right, but only the first time: back at the title the bars stayed on screen.
- (2026-12-13) p138: the title's bars are found again whenever the animation's meshes are other
  ones (the title file is loaded again, at other addresses, on each return to the title).
  Tested: the bars leave the screen on every return to the title.
- (2026-12-13) p139: the line along the left and the top. The library adds the console's
  pixel-centre bias (KELVIN_BORDER, 0.53125) to every position (the viewport and the passthrough
  offset); drawn larger than 640 x 480, a layer from 0 to the edge then starts half a pixel in,
  over the colour cleared. The port takes positions as pixel edges, as a modern GPU does:
  KELVIN_BORDER is 0 (XDK/D3D/d3dbase.cpp, JSRF_PORT). Also the bars at the top and bottom at
  16:9: W is now the even width nearest 480 x the shape (854; the tiled pitch no longer matters
  since p130) and the window shows the frame at the shape itself.
  Tested: fixed.
- (2026-12-13) p140, boost on a wide screen. While boosting the scene is drawn only into two
  512 x 512 textures (`PlayerCamera::DrawListDefault`, phase 0x13), then put on the screen by a
  3D quad (the bump-distorted copy) and a 2D quad (the blend), both at the 640 layout's corners
  (phase 0x14): the picture was the 4:3 view, in the middle. Now the texture's view is as wide as
  the screen's (`port_screen_copy_next`: the next viewport set on a texture takes the screen's
  widening; `setViewport` keeps the width each viewport was laid out for, `g_portLayoutW`, so a
  square texture's projection keeps its own proportion), the 3D quad's corners are the wide
  screen's (in the 640 layout, past 0 and 640) and the 2D quad covers the wide screen.
  Pushed.
- (2026-12-13) p141, the HUD at the wide screen's edges (the pieces of JSRF-Recomp's list, after
  Piaka's widescreen patch). Each piece's `DrawListDefault` anchors itself to its side for its
  scope (`PortHudAnchor`, JSRF/Hud/PortHud.hpp): `port_hud_anchor` moves Direct3D's screen-space
  offset by (W - 640) / 2, which moves its quads and its 3D models alike, and `drawText` /
  `drawTextEx` shift the text it adds (drawn later by the text renderer) by as much
  (`port_hud_text_x`). Right: the health bar (`CTickGauge`), the gauge at the lower right
  (`CFillBar`), the spray can and count (`CCanCounter`), the boost icon (`CEntryPictures`), the
  versus race position and lap count (`CSlotGlyphs_MAYBE`, `CSummaryGlyphs_MAYBE`). Left: the
  trick count and score (`CCounterWindow`), the trick name's counter (`CDigitCounter`) and the trick
  name (`CTrickName`). Not in split screen.
- (2026-12-13) p142, the race's FINAL LAP banner (`CEffectModel::DrawType2`): dark while fully
  shown, bright only while fading in or out, and right of the middle. Its layers are set apart by
  depth biases half a depth step apart (-25, -25.5, -26), which tie at the port's depth, so the
  last-drawn dark layer won; fading, the layers are drawn blended in their order. The biases are
  spread eight times as far, in the same order (`PortLayerBias`). The banner is centred during a
  race (38 pixels of the 640 layout to the left, as JSRF-Recomp's v305; a race is told by the lap
  count having drawn in the last half second, `port_race_hud_drawn`), through `port_hud_shift`.
- (2026-12-13) p143, FINAL LAP's colour, the cause: p142's spread changed nothing. Past w 128 the
  renderer orders depth by 1/w (its far band, render.c), and a depth bias moves only z, not w, so
  every layer of the banner tied and the last drawn (the dark one) won. p142's spread is undone (the
  game's own biases again); while `DrawType2` draws, the game asks the renderer to keep the title's
  own z (`port_depth_title_z`, include/port_menu.h → render state `bg_far` 3: the near band's
  1 - z/2 at any w), which the bias moves, so the layers order as on the console and stay in front
  of the world as the bias meant.
- (2026-12-13) p143's run: FINAL LAP dark again (p142's had vanished once shown: the spread biases
  put its top layer out of view). So the depth band is not the whole cause. Seen in the F9 log:
  the shadow volumes (pass 10) come after the effects; their darkening quad darkens wherever the
  volumes leave the stencil at 1 — the "shadow on top" may be just that.
- (2026-12-13) p144, diagnostic: the F9 log gives each draw's depth band (`bg_far`) and stencil ops
  and write mask; the game adds notes between draws (`port_drawlog_note`): each of `DrawType2`'s
  models (kind, state, alphas, near, far, tangent, depth bias, position) and the shadow volumes and
  their darkening. The log starts by itself the first time a race's banner is fully shown
  (`port_drawlog_start`, 600 draws). To be removed.
- (2026-12-13) p144's run: the banner (kind 0x2C) is one model of three parts, drawn in the HUD's
  pass after the shadows, through Jet2's plain vertex program 0 (`DrawMesh5`): oD0 = c[1] (the
  part's material colour, alpha from `alphaOverride` when set), oT0 from v2, oFog = view z; no
  lighting, no texture bound (stage 0 empty: the port's combiner then passes diffuse). Depth band 3
  as p143 asks. So not the shadows and not the layers' depth; the colour is what c[1] and the
  combiner make of it.
- (2026-12-13) p145, diagnostic: the F9 log adds the combiner's control, stage 0's colour and alpha
  inputs and output, the final combiner (fog, specular) and constant c[1]; the banner's notes add
  `alphaOverride`. The log also starts by itself once while the banner fades in (400 draws), and
  once fully shown (400). To be removed.
- (2026-12-13) p145's run, the cause: the banner's three parts are flat colours (c[1]): dark teal
  (0, 0.27, 0.23), the letters' face yellow-green (0.59, 1, 0.18) and a black backing (part 2,
  drawn last), a step or two of depth behind the face. At the banner's depth (z about 0.18 of the
  range, view z 1220 with the bias -25) p143's band 3 (1 - z/2) rounds them together, and before it
  the 1/w band did too, so the backing won; fading in (alpha 0.35 to 0.85, kept at 0.85 once shown:
  the game's own `alphaOverride`, not reset for kind 0x2C) it is see-through and the face shows. The
  "shadow on top" was the backing.
- (2026-12-13) p146: while `DrawType2` draws, the renderer keeps the title's exact depth, as on menu
  screens (`bg_far` 2: (zmax - z) / zmax over the whole range, vertex programs in the exact
  variant); band 3 removed. The banner stays in front of the world (its depth, about 0.82, is above
  the far band's 0.5). The p144/p145 diagnostics stay until it is confirmed.
- (2026-12-13) p146's run: still dark, every part drawn with the exact depth (band 2). So the black
  part is not tying with the face: it is in front where it shows, or culling or something else
  puts it there. Its 846 vertices are the other two parts' 453 + 393: a copy of the whole letter
  (an outline shell, or a shadow copy). Culling for all three parts is the game's (back faces,
  clockwise front), the same as the library would send.
- (2026-12-13) p147, diagnostic: while the banner draws and the draw log runs, each of its vertex
  program draws is worked out on the CPU as the program does (`probe_banner`, d3d_draw.c): the
  triangles facing each way on the screen and their screen z range and mean. To be removed.
- (2026-12-13) p147's run: worked out on the CPU, the banner's geometry is right for the console's
  culling: the letters' front face (flat, nearest, clockwise on screen) is kept, and the black part
  is an outline shell wound inside out (its near side anticlockwise, culled). The stutter when the
  banner showed was the diagnostics' logging (two 400-draw traces and the probe). With
  `RECOMP_SEETHRU=0` the banner showed right: **the cause was the renderer's see-through fix.**
  Once shown, the banner stays at alpha 0.85 (the game's own `alphaOverride`), it is blended with
  depth writes and the alpha test, so the fix took every pixel for glass and drew it without depth
  writes; its parts, which hide each other only by depth, were then drawn in order, the shell last
  on top. Fading in, everything was faint enough for the face to show.
- (2026-12-13) p148: the see-through fix leaves draws with `bg_far` 2 as the game makes them (the
  title's exact depth: menu screens and, through `port_depth_title_z`, `CEffectModel::DrawType2`).
  The p144-p147 diagnostics are removed; the F9 log keeps each draw's depth band and stencil ops
  and write mask. p142-p146's depth reasoning was wrong (the layers were never tied); exact depth
  for the banner is kept as the console orders it.
- (2026-12-13) p148 was not sent; p149 carries it. Also seen with `RECOMP_SEETHRU=0`: the orange
  arrow to a stage's entry no longer fades to black. It is `CFlagMarker` (made by `CMissionWindow`
  for the entry), a model drawn over the scene with a depth bias (-24.9) and faded as a whole by
  `alphaOverride`: the same split.
- (2026-12-13) p149: `PortExactDepth` (JSRF/Hud/PortHud.hpp, RAII over `port_depth_title_z`) for a
  model drawn over the scene whose parts hide each other only by depth and which fades as a whole:
  its draws keep the title's exact depth and the see-through fix leaves them alone. Used by
  `CEffectModel::DrawType2` (the banner, CLEARED) and `CFlagMarker::DrawListDefault` (the arrow).
- (2026-12-13) p149 tested: FINAL LAP and the entry arrow right. Seen next: in versus, a player
  made invisible (`ITEM_INVISIBLE`: `CPlayer::opacity` down to 0.25, applied to its model, parts and
  speed trail through `alphaOverride`) cuts off the light rays drawn after it (with
  `RECOMP_SEETHRU=0` too, so not the see-through fix): the ghost still writes depth as when solid.
- (2026-12-13) p150: while an invisible player's phase 5 draws (`CPlayer::DrawPlayer`, opacity
  below 1), draws wrote no depth (`port_depth_no_write`, cleared `depth_mask` in `d3dn_state`).
- (2026-12-13) p150's run: the invisible player came out black: the character's outline is a black
  shell around the body whose inside only the body's depth hides, so with no depth written the
  shell covered it. And the light rays are the sun's lens flare (`CLensFlare::DrawListDefault`:
  billboard quads, additive, no depth writes, the depth test on so that what stands before the sun
  hides them); the game makes no exception for an invisible player, so the console most likely
  cuts them at the ghost too.
- (2026-12-13) p151: p150 reverted; an invisible player is drawn as the game draws it.
- (2026-12-14; closed 2026-12-27: fixed) Known, left as the game draws it: in versus an invisible player (a faded ghost)
  still hides the sun's light rays behind it, as a solid one does (it writes depth; the lens flare
  is depth-tested). Most likely the same on the console, not checked there. If it is to change:
  draw an invisible player after the lens flare (keeps its outline right; p150's no-depth way made
  it black). Not to be taken up until the console's look is known.
- (2026-12-14) Widescreen, the screens made for 4:3, from JSRF-Recomp's `jsrf_widescreen.c` (v209-v235):
  there, (a) most menus were shown wide as they are, their sides filled row by row from the colour
  just inside the 4:3 edge (the renderer's row fill, kept in `render/` as `rbg_row_fill`, latched
  per frame by `ws_fill_latch`, which the port stubbed to 0), and (b) four were laid out wide part
  by part (by call site): the map, the GG notebook, the start menu's character select and the start
  menu in battles (background grid and bars stretched across, buttons and their text to the edges,
  the notebook's rows widened with their text). The recomp's addresses in Jet2: 0x11DD10
  `CSaveSlots`, 0x11C070 `CMainPage` (Roboy), 0x11FEB0 `CSaveSettingsPage_MAYBE` (system), 0x11CF10
  `COptionsPage`, 0x11D740 `CTutorialPage` (practice), 0x11F7D0 `CGarageMusicPage`, 0x127080
  `CGraffitiMenu`, 0x11C750 `CStageListPage` (test run), 0x11A490 `CStageScores` (its course
  screen), 0x1129E0 `CSoulCounters::DrawListCoveredPause` (map), 0x115030 `CPausePage` (notebook),
  0x115A40 `CCharacterPortraits` (start menu character select), 0x1133A0 `CStageCounters` (battle
  start menu), 0x77730 `CPauseScreen` (the menu frame start), 0x11AC50 `CCharacterSelectOverlay`
  (the garage's character select), 0x124BD0 `CGraffitiEditor` (graffiti select's 3D scene).
- (2026-12-14) p152, step (a) for all of them: each of those screens reports itself every frame it
  draws (`port_screen_row_fill(1)`), graffiti select's 3D scene reports that the sides are its own
  (`port_screen_row_fill(0)`, which wins); at the flip the renderer takes the frame's answer
  (`ws_fill_latch`, host/screen.cpp: 640 / W when filled) and fills the sides row by row. The four
  of (b) are filled for now; laying them out wide is the next step.
- (2026-12-14) p152's run: the fill looks bad: the save/load and Roboy's menus' bars sweep along the
  top, and where they cross the 4:3 edge the fill carried them out to the corner, which blinked. (The
  recomp kept such strips off the fill's columns with a per-draw cut worked out on the CPU,
  `ws_cut_for`.) Wanted instead: menus actually laid out wide, not edges carried outwards.
- (2026-12-14) p153: menus laid out wide at source, as the title (p135-p138). `PortDrawWide`
  (JSRF/Menu/PortWide.cpp, declared in JSRF/Hud/PortHud.hpp) draws a menu's framing animation with
  its large parts (leaf parts with a bounding radius at least half the largest: background, panels,
  the sweeping bars) spread across the screen (view x times W / 640); the menu's buttons, slots and
  text stay in the middle. The sets of parts are found once per loaded animation and logged
  (`wide menu: ...`, each part's radius, * spread). Used for the save/load menu (`CSaveSlots`: its
  background and header; `CSaveFileMenu`), Roboy's garage, system, options, practice and test run
  menus and the music menu; they report their sides as their own (`port_screen_row_fill(0)`). The
  others keep p152's fill for now (the map, notebook, start-menu and garage character selects,
  battle start menu, graffiti menu, test run course screen).
- (2026-12-15) p153's run, compared with the recomp's screenshot of the same menu: spreading the large
  parts moved the panels and bands while the console, the arrow and the circle stayed, so they sat
  out of place. The recomp's look is p152's fill with only the background layers colouring the
  fill's columns: the menu in the middle as laid out, each side carrying its rows' colours (yellow,
  the black bar, the orange bands), the scanning stripes kept off the edge. The save menu's
  animation: 13 parts, two of them large (radius 40.2 and 34.0), the rest 2.7 to 5.0; its header (the
  stripes along the top) one part of 8.3.
- (2026-12-15) p154: the recomp's v217c at source. `PortDrawFilled` (was `PortDrawWide`,
  JSRF/Menu/PortWide.cpp) draws a menu's framing animation as laid out, marking each part as it is
  drawn (`g_portMeshAdjust`): its background layers (radius at least half the largest) may colour
  the fill's columns, every other part is kept off them (`port_screen_fill_cut`, host/screen.cpp →
  `ws_cut` in the draw's state: the renderer clips it to the 4:3 middle). `PortDrawCut` keeps a
  whole sprite off them (the save menu's header). The save/load and Roboy's menus report fill again.
- (2026-12-15) p154 tested: the save/load menu right, as the recomp's.
- (2026-12-15) p155: the four menus JSRF-Recomp laid out wide part by part (its `wsm_*_parts` /
  `wsm_*_text` tables, by call site), in Jet2 by draw order: `PortMenuPart` (JSRF/Hud/PortHud.hpp)
  places a part for its scope: left or right as the HUD (`port_hud_anchor`), across the width (its
  view x stretched by W / 640, as the title's bars), or with a widened column's left edge
  (`port_hud_shift`); `PortMenuTextX` moves a string likewise (or spreads it about the middle with
  its rows). These menus report their sides as their own (`port_screen_row_fill(0)`).
  - The map (`CSoulCounters::DrawListCoveredPause`): background grid, top bar and the bottom bar with
    its marks (`counterIcon`) across; the RETURN TO GAME bar, the four buttons, the TOTAL panel and
    the soul count right; the counter box and its lines, ROTATE MAP's stick and CHANGE MAP's L and R
    with their labels left; RETURN TO GAME's text right. `extraSprite_MAYBE` as it is (not in the
    recomp's table).
  - The start menu in battles (`CStageCounters`, the map's twin): the same, its two buttons right.
  - The start menu's character select (`CCharacterPortraits`): background grid and bars across, the
    B button's bar (`frames[0]`) and text right; the characters' grid as it is.
  - The GG notebook (`CPausePage`): grid, bars and arrows across, its rows (graffiti and challenges,
    every state) across with their text spread about the middle, the headings with the rows' left
    edge (x 86), the B button's bar and text right; the cleared marks as they are.
- (2026-12-15) The versus menu's screens (mode, character and graffiti select) showed black sides;
  they are drawn on a solid colour to their 4:3 edges. p156: they are filled
  (`CActSequence::WaitEndVsMenu`, which runs every frame the versus menu is open, reports
  `port_screen_row_fill(1)`).
- (2026-12-15) p156 tested: the versus menu right. Asked next: the bar naming a stage's entry
  ("Garage") further left.
- (2026-12-15) p157: the stage entry's marker is a HUD piece at the 640 layout's left: `CFlagMarker`
  (made by `CMissionWindow::SetEffectPart`) draws the orange arrow at a fixed screen point, turned
  towards the entry, and owns the bar naming it (a `CEffectModel` of kind entry + 15). Both are
  anchored to the screen's left edge (`PortHudAnchor(-1)`): the marker in its draw, the effect when
  its parent is a live marker (`PortHudMarker` / `PortIsHudMarker`, JSRF/Menu/PortWide.cpp, kept by
  the marker's constructor and destructor).
- (2026-12-15) p157's run: the bar moved to the left edge (as the recomp's), the arrow did not: it
  stayed where it was, off the bar's end (in the recomp it sits on it). Its draw was in the
  anchored scope; why the screen-space offset did not reach it is not known (it moved the bar).
- (2026-12-15) p158: the arrow is moved in view space instead, where the game places it (32 right of
  its point, `TranslateX`): by half the width the screen gains, through the current projection's
  focal length at the arrow's depth (`PortHudLeftViewX`, JSRF/Menu/PortWide.cpp). Its
  `PortHudAnchor` removed.
- (2026-12-15) p158's run: the arrow where it was. What the recomp did (its v232/v297, in
  `sub_000FD190` = `CEffectModel::DrawType0Or1`): only the sign (the bar naming where a path leads,
  effect kinds 0xF-0x25) to the left with the HUD and 28 pixels down, clear of the trick counter;
  the arrow left as the game draws it, in the middle (the two screenshots differ only by the
  arrow's turn); the capture-the-flag marker's "FLAG" (kind 0x27, under its arrow in the middle)
  14 pixels up.
- (2026-12-15) p159: that, at source: `CEffectModel::DrawListDefault` anchors kinds 0xF-0x25 left
  (`PortHudAnchor`) and moves them down 28 (`PortHudShiftY`, `port_hud_shift_y`: the screen-space
  offset's y), and kind 0x27 up 14. p157's marker list and p158's arrow move removed.
- (2026-12-15) Pushed (`0b9e72c`, p152-p159).
- (2026-12-15) Added to the plan, with step 3 (the recomp's features in the port, at source): the
  recomp's new camera and new boost effect.
  - **The camera on the right stick** (the recomp's v265/v266/v306; the way of it from JuMatt's
    JetSetRadioFuture-Unleashed, MIT, sp00nz: its notice goes into NOTICE when the code comes over): the eye turned about the point
    looked at after the game's camera is published (`sub_000A28B0`), the heading turned with it,
    both put back before the game's next update, so the game's camera moves as it always did. Let
    go while moving, the view stays turned and its height eases back; L puts it behind; not in
    conversations, the first-person look or split screen. Settings: on, invert x / y, speed.
  - **The camera kept out of walls** (v312z; JSRF-PC's "default cam fix" findings, GPL, ideas
    only): the near plane's rectangle tested with the game's own line test, the eye moved sideways
    then in when a surface cuts the view; in at once, out after a third of a second, eased; the
    skater's fade distance kept with it.
  - **The new boost effect** (v312c-v312g; ReJet's finding, Rossybergg/ReJet, no code): the game
    draws as when not boosting (its boost count reads 0 for the passes 0x13/0x14), at 60 fps, and
    where it would lay its 30 fps trails the renderer draws a radial blur clear around the player
    with speed lines, fading in over 8 frames and out over 14 (`render_boost_fx`, still in
    render/render.c). Settings: new / smooth (no effect) / original, strength (default 0.55).
  At source in the port: the camera in `PlayerCamera` (Jet2's names for `sub_000A5070` /
  `sub_000A28B0`), the boost in `PlayerCamera::DrawListDefault` (phases 0x13/0x14, p140), the
  settings in `jsrf_port.ini`.
- (2026-12-15) p160, the new boost effect: `PlayerCamera::DrawListDefault` (JSRF_PORT) makes the
  player's `boostTimer` read 0 for the phases 0x13 and 0x14 (put back at the end), so the game draws
  as when not boosting, at 60 fps; at the end of 0x14, where its trails were laid, `port_boost_fx`
  (host/boost.cpp) eases a level (in over 8 frames, out over 14, smoothstep) and calls the
  renderer's `render_boost_fx` (the radial blur with speed lines, kept from the recomp in
  render/render.c), "boosting" being the game's own test (timer, mission flag 0x80, movement
  state). `[game] boost_effect` (new / smooth / original) and `boost_strength` (0.1-1, 0.55) in
  jsrf_port.ini (RECOMP_BOOST_EFFECT, RECOMP_BOOST_STRENGTH). Original keeps p140's widened trails.
- (2026-12-15) Tested: p160's boost effect right; every menu right (p155's map, notebook, character
  select and battle menu, p156's versus menu, p159's sign).
- (2026-12-15) p161, the new camera, at source (jet2/src/JSRF/Event/PortCamera.cpp, called from
  `PlayerCamera::Exec0Default` at its start and `Exec1Default` before and after the publication):
  - the right stick (the recomp's v265-v306, its timings and limits): after the publication the
    eye (`cameraPosition`) turned about `cameraTarget` and `viewYaw` with it, put back before the
    next update and publication; let go while moving, the left / right turn handed to the game's
    camera itself (`pos` about `target`, `trackingCameraPos` about `fpCameraPos`), height eased
    back; setting off, the view follows the skater's way; L behind; not in modes 12 / 14 or split
    screen. The host keeps the stick (dead zone out) and the left trigger from the game's reads and
    hides the stick from the game while the camera has it (`port_cam_stick`, `port_cam_take`,
    host/xbox_xapi.cpp), so its first-person look doesn't start.
  - the walls (v312z): in the follow modes (3, 4, 5, 9) the near plane's rectangle (`nearZ`,
    `halfFovTangent`, as wide as the screen) tested with the game's own line test
    (`g_collisionManager.TraceSegment` over the camera's `stageQuery`, `NearestContact`); the eye
    moved across, then in; in at once, out after 20 frames, eased; `eyeDistance` kept with it.
  - `[game] camera`, `camera_invert_x`, `camera_invert_y`, `camera_speed`, `camera_walls` in
    jsrf_port.ini. NOTICE gains JetSetRadioFuture-Unleashed's (MIT).
- (2026-12-15) p161's run: near a passage to another stage the camera should hold still (the game's
  camera placed in the stage, mode 10, `cameraRegionActive`), but the right stick still turned it.
  p162: the right stick turns only the game's follow camera (modes 3, 4, 5, 9, as the walls);
  modes 10 (the stage's cameras), 13 (the big graffiti's), 12, 14 and the rest are left alone.
- (2026-12-15) Seen with the right stick's camera: the sun's rays held their place in the sky while
  the game's camera moved, but turned with the view when the stick turned it. `CLensFlare` builds
  its view from the game's own pair (`trackingCameraPos` / `fpCameraPos`), which the turn leaves
  alone (put back each frame); the scene is drawn from the published copies (`cameraPosition` /
  `cameraTarget`), which the turn and the wall test change. Equal in the original. p163: the flare
  takes the drawn pair (`DrawListDefault`'s LookAt and `DrawPointSprites`' fixed sun).
  Also on the game's pair (closed 2026-12-27: fixed): the graffiti lock-on's search direction
  (`PlayerMethodsTwo.cpp`, `lockOnQuery`) goes by the game's camera, not the turned view.
- (2026-12-15) Tested: p161-p163, the camera on the right stick, the walls and the sun right.
- (2026-12-15) Seen: choosing NEW GAME, LOAD GAME or VS MODE at the title, the bars flashed at their
  old 4:3 places. After a choice the title's state 7 (`DeleteDemoWhenReady`) draws the animation
  at rest (`DrawAnimationAtStart`, no animation), where `Progress::Animate` gives every part the
  current matrix and the per-part hook never ran. p164: `Progress::Animate` calls
  `g_portMeshAdjust` for each part at rest too; `DrawAnimationStretched` spreads the bars at rest
  as when animated (`FindTitleBars`, which draws nothing, finds them from the title's animation).
- (2026-12-15) p164's run: still flashing. At rest the draw modes draw each part through
  `Progress::DrawMeshes` at the current matrix and call `Animate` only after, so p164's hook in
  `Animate` came too late. (The recomp did it in its renderer for any draw: a flat, screen-tall
  rectangle in the title's 640 x 480 frame was stretched with the picture, `ws_title_bar`.)
  p165: the hook runs in `DrawMeshes`, around each part's draw (PushMatrix, the hook, the draw,
  PopMatrix); p164's change to `Animate` removed.
- (2026-12-15) Draw distance, objects (the recomp's v233 and v312l, `RECOMP_OBJ_DRAW_DIST`).
  p166: `host/draw_distance.cpp` `port_obj_dist()` (1-20, default 2; `[draw distance] objects` in
  jsrf_port.ini). The game's own distances multiplied by it (a fade's 1 / length divided):
  `CMissionGeometry::GetVisibility` (fade start and end, when they are a sensible set; the near
  model's distance kept), `CActBase::GetFadeInView` (spray cans, 450/500),
  `CFlagListAllocated::GetFlagFade` (checkpoints, 300/400), `TestModelVisible` and `DepthFade`
  (props, 400/500), `CPathThrower_MAYBE`'s draws (600), the crowd's `CScatterEffect_MAYBE::
  GetVisibility` (300/400), its fade in `Draw` and the list's updates (`CEffectList`, 400). Unlike
  the recomp, which kept the crowd's depth divided by the factor so those checks passed, the depth
  stays real: the crowd's shadow and detail pass (50) and near fade stay at their distances.
  Next: the stage's draw distance (the recomp's `RECOMP_DRAW_AREAS`: hops, game, all, skip/add
  lists and the area picker).
- (2026-12-15) Draw distance, stage (the recomp's `RECOMP_DRAW_AREAS=hops`, v201c-e), only on 99th
  Street, Highway Zero and the Skyscraper District (StageIndex 9, 12, 13), as asked: no "all" mode,
  skip/add lists or area picker. p167: `CMission::TearDown` tells `port_stage_made(StageIndex(...))`
  (host/draw_distance.cpp); `CStage::DrawListDefault` widens `g_stageRegions.visible` twice by the
  regions' visible lists for phases 0, 1 and 7 (static, transparent, sorted; own-matrix left to the
  game, as the recomp's pass mask 11) and puts the game's set back after (`PortWideRegions`).
  `StageBin::DrawStatic`'s backdrop layers go to the far plane there (`port_depth_backdrop`,
  bg_far 1 in the renderer, the recomp's v200d/e). `[draw distance] stage=0`
  (`RECOMP_DRAW_AREAS=game`) turns it off.
- (2026-12-15) The pause menu. p168: `host/pause_menu.cpp`: Back (keyboard Esc / Backspace) while a
  story or versus mission runs (the quit window's test, `host_stage_running`) holds the game and
  shows "Paused": Resume Game, Photo Mode, Settings, Quit. Drawn by the renderer's list menu
  (render/overlay.h, the recomp's; its stubs in render_host.c removed), held by
  `render_quit_hold` (`xbox_DialogOpen` covers it; `xbox_QuitDialogPoll` reads the controllers for
  it). Up / down picks, A takes, B or Back resumes. Photo Mode, Settings and Quit are placeholders
  (logged, nothing done). The game no longer sees Back in a stage. `[game] pause_menu=0`
  (`RECOMP_PAUSE_MENU=0`) turns it off.
- (2026-12-15) The pause menu only when the player has control or a cutscene plays. p169: the game
  offers it each frame (`port_pause_offer`, kept 2 flips, `host_pause_frame` at the flip):
  `CPlayerInput::Exec0Default` when it reads a human player's pad (states 0 and 2) or a camera
  animation has a human player's controls (`cutsceneActive_MAYBE`), and `CEventPlayer`'s play
  state (scripted cutscenes). CPlayerInput has no covered-pause exec, so not over the game's own
  pause screen; still only in a story or versus mission.
- (2026-12-15) p170: in a scripted cutscene the pause menu's Photo Mode is Skip Cutscene
  (`CEventPlayer` offers with `port_pause_offer_cutscene`; the menu notes it when it opens). It
  asks `host_cutscene_skip_request` (host/cutscene_skip.cpp), taken at the event's next frame and
  skipping its parts as the hold-START skip does, whether hold_skip is on or not; a request left
  when the event ended by itself is dropped when the next one begins.
- (2026-12-15) p170's run: the pause menu didn't open in a scripted cutscene (event 36, 99th
  Street). Its stage test was the quit window's, which also needs `CMission::Exec0Default`'s
  offer; in a cutscene the mission runs `Exec0Event`, which doesn't make it. p171:
  `host_stage_running` is only the sequence's story-or-versus test (`CActSequence::Exec0Event`
  runs its Default). The quit window's Quit to Title is unchanged.
- (2026-12-15) p172: the list menu's hint has no "n / m" count when there is nothing to page
  (render/overlay.h). The pause menu's Quit opens the quit window (`host_quit_window_open`,
  quit_window.cpp: Return picked, the A kept from it until let go), opened before the pause menu
  closes so the game stays held. Quit to Title there follows the window's own test (greyed in a
  scripted cutscene, where the mission doesn't offer it).
- (2026-12-15) p173: the shortcuts removed now that the pause menu has them: holding START no
  longer skips a cutscene (cutscene_skip.cpp keeps the menu's request, the parts' chaining and the
  note; `host_pad_start_held` removed) and L3 + R3 no longer opens the quit window (opened only
  from the pause menu; its filter only keeps a press from the game after it closes). The ini's
  `quit_window` and `hold_skip` (RECOMP_QUIT_COMBO, RECOMP_HOLD_SKIP) are gone; an older file's
  keys are ignored.
- (2026-12-15) The pause menu's Settings. p174: `host/settings_menu.cpp` (the model: a table of
  14 settings with their ini key, options or number range, and whether they apply live), its
  input in `pause_menu.cpp` (page 1: LB / RB = White / Black tabs, up / down rows, left / right or
  A change, repeated after 400 ms every 80 ms; B / Back back to the list) and its page drawn in
  render/overlay.h (title, tabs between LB and RB, name left / value right, "< >" round the
  picked value, Gameplay's "Camera" and "Boost" headings, restart note below the box). Each change
  is written to jsrf_port.ini at once (`host_ini_path`, settings.cpp). Live: the camera
  (`port_camera_set`, PortCamera.cpp; turned off, the turn is put back at the next update), the
  boost effect and intensity (`port_boost_set`), the volume (`port_sound_set_gain`), the window
  mode (`window_set_fullscreen`, posted to the window's thread), anti-aliasing (`rb_set_aa`: the
  programs rebuilt at the next frame on the GL thread, targets and lookups kept), anisotropic
  filtering (`render_set_aniso`: each texture set again at its next use, back to 1 too) and
  v-sync (`rb_set_vsync`: the swap interval set again before the next swap, in each present
  path). From the next start ("*" while the choice differs from the start's): scale, MSAA,
  widescreen (a shape such as 21:9 in the file is shown as written).
- (2026-12-15) p175: Settings' Gameplay tab gains "Draw Distance": Object Draw Distance (1x-8x,
  `[draw distance] objects`) and Pop-in Fix (Off / On, `stage`), both live
  (`port_obj_dist_set`; `port_stage_fix_set`, which works the running stage's hops out again from
  its index). The page's box is 11 rows high; numbers are saved with %g (2, 0.55).
- (2026-12-15) The stage's backdrop drawn over far geometry. The recomp put the backdrop layers
  (StageBin::DrawStatic's first loop) at the far plane on every map (its v200e, on with its
  default hops everywhere); p167 did it only where the pop-in fix runs. p176: on every stage.
- (2026-12-15) p177: no Settings in the pause menu during a cutscene: the list is made when it
  opens (`s_items`), without Settings when a scripted cutscene (`port_pause_offer_cutscene`) or a
  camera animation with a player's controls (`port_pause_offer_scene`, CPlayerInput) offered it.
- (2026-12-15) Photo mode (the recomp's v313). p178: the pause menu's Photo Mode asks for it
  (`host_photo_request`, host/photo_mode.cpp: the controls from every pad merged, the legend,
  `xbox_PhotoShotTake` for render.c's existing photo_save, the game's reads at rest meanwhile and
  until let go). The game's side, JSRF/Event/PortPhoto.cpp, at the player camera's draw (phase
  0x13, before the view): starts when the game holds nothing and one player plays, holds the
  world with `CActMan::setUncoveredPauseNextFrame` (asked again if the game lets it go), places
  cameraPosition / cameraTarget from its own eye (point 64 ahead) and eyeDistance 100, flies at 2
  units a frame (RB x4, LB x0.25, turn inverted as the right stick's camera: PortCameraInvert),
  and puts the camera back on leaving. `CActMan::drawSub` skips its sorted 2D cameras (phase 4:
  HUD, message windows, fades) while it holds (`PortPhotoHides2D`); the boost effect is off.
  Controls: left stick move, right stick look, RT / LT up / down, A photo (Screenshots/, PNG), Y
  back to the start, B or Back leave. The recomp's Yaris bounce is not brought over.
- (2026-12-15) p179: the Settings page's box 5 rows high (208 units, from 340); the rows scroll
  with the pick (the list menu's way: the pick in the middle, clamped to the ends), a small arrow
  at the right edge where there are more above or below.
- (2026-12-15) p180: Settings' help. Y (keyboard C) shows or hides a help box under the page with
  what the picked setting does (`kHelp`, settings_menu.cpp; `xbox_SettingsHelp`), its words wrapped
  to the box (three lines at most), the restart note below it; the hint line says
  "Y = show/hide help".
- (2026-12-15) p181: the Settings box 6 rows high.
- (2026-12-15) p182: Settings' Gameplay tab gains "Menus": Menu Transparency (0-90%, by 5;
  `[game] menu_transparency`, default 0.05), live. The renderer's menu boxes (the pause list,
  Settings, its tabs' fill, the help box, the restart note, the quit window) take their fill's
  alpha from `xbox_MenuOpacity`; outlines, text and the picked row's highlight stay solid. The
  settings are now read at start (`host_settings_load` from settings.cpp), so the renderer has
  the value before the menu is first opened.
- (2026-12-15) p182's run: Menu Transparency turned the menus grey, not see-through. `qd_frame`
  drew the border as a whole box in the edge's light grey and the fill over it, so a see-through
  fill showed the grey. p183: the border is a ring round the fill (the outer and inner cut-corner
  outlines joined by eight quads), the fill alone inside it.
- (2026-12-15) The mission select and its missions' fixes (the recomp's v276-v301, v292b, v298,
  v313d). p184:
  - host/mission_select.cpp: the 29 missions under chapter headings ("Location - Objective"),
    those not on the disc left out; LB + RB at the title (`port_mission_title_offer` from
    CActSequence at WaitEndTitle) opens it as pages 2 and 3 of the pause menu (missions, with
    left / right a chapter and the personal bests panel; "Start with" No / 20 / Max cans); the
    pick armed for the next NEW GAME ("... ready: choose NEW GAME"), dropped if a game starts
    without it (LOAD GAME). The start plan from the disc's files (`port_mission_plan`: parents'
    entry or the clear's spawn, the chapter flags the parent writes, the clear's flags three steps
    back, 0360's, start spots for 0451 / 0751). Timer text and personal bests (pbtimes.dat, the
    recomp's format).
  - JSRF/Mission/PortMissionSelect.cpp: `PortMissionNewGame` (CActSequence::
    PrepareStoryOrVsMission at 1:1: chapter change, chapter 1 opening flags, chapter 7's held-souls
    clear, every character unlocked, mssnCC95 first for chapters 1-9, the plan); `PortMissionLoaded`
    (FileManager, after resolveMissionBinPtrs: the 18 endings as mission_cleared, 0812's three and
    0122's first start cutscenes given a never-true condition, 0750's write, the start spot);
    `PortMissionUpdate` (CMission::Exec0Default, before and after: cans, timer, cleared, the end
    back to the title, the character select's exit on to the pick); `PortMissionSequence` (title:
    reset, the countdown's hold let go); `PortMissionHideClock` (CMissionClock, picked races).
  - NT 3000's own voice bank (38, pv_yoyob.dat, as PAL): g_PlayerSoundFileMap, the two voice lists
    and the bank's sound table; ends Yoyo's lost voice after the chapter 7 garage.
  Not brought over: RECOMP_CHAPTER_SELECT, RECOMP_SHOW_MISSION / RECOMP_MISSION_SPAWN (developer
  tools), the early test runs (v311).
- (2026-12-15) p185: the mission select's box solid (`xbox_ListMenuClear`: Menu Transparency only
  for the pause list), and the title not held while it is open (`host_pause_open` only for pages
  0-1): it reads the controllers from the game's reads (`host_pause_filter` calls the poll), the
  game seeing them at rest.
- (2026-12-15) p185's run: a crash right after the character select went on to mssn0112, in
  `ClearedCheck` (PortMissionSelect.cpp), reading 0x18F: the mission's `layout` is only set in its
  setup (`setupFromBin`), and before that it is whatever was there. p186: the check reads the
  script only when `layout` is the pick's script as the loader made it (kept by
  `PortMissionLoaded`).
- (2026-12-16) The sun. The game draws it (CLensFlare, style 0: a sprite per layer, from each area
  group's effect file: group 1 a little past noon, group 2 a sunset; night stages none) 10 units
  from the eye, in front of the whole stage. Asked: keep the original sun, hidden behind buildings.
  p187: `CLensFlare::DrawPointSprites` places it on the same line 3000 units away, 300 times
  larger (the same on screen), fog off for it: behind the stage (~2100) and objects (2400 at most),
  in front of the backdrop (far plane). The flare's elements stay as drawn; group 4's fixed sun
  is left as it is. The recomp's own sun picture and lens flare (v315d-v316b) not brought over.
- (2026-12-16) HUD scale (the recomp's v312k). p188: Settings' Gameplay tab, heading "HUD": HUD
  Scale 50-150% by 5 (`[game] hud_scale`, RECOMP_HUD_SCALE), live. Each piece anchored with
  PortHudAnchor (health, gauge, can and count, boost icon, trick name and count, score, VS
  position and laps; not the path sign: `PortHudAnchor(side, false)`) is scaled about its corner:
  what it draws now by the renderer (`port_hud_scale_state` into RdState.hud, d3d_state.c; the
  shaders' u_hud, its y 0 now meaning each vertex's own corner, top above the middle, bottom
  below), its text, drawn later, in drawText / drawTextEx (`port_hud_text_scale`: place and size).
  Pieces are anchored in 4:3 too now (no offset there), so it works at any width; not in split
  screen.
- (2026-12-16) Part 4 of the plan's list (the recomp's v308, v311, v310), one build each.
  p189: the cutscenes' black bars can be turned off (the recomp's v308): Settings' Gameplay tab,
  heading "Cutscenes": Black Bars (`[game] letterbox`, RECOMP_LETTERBOX=0), live
  (`port_letterbox_on`, screen.cpp). `CScreenBars::DrawListDefault` draws nothing when off; the
  bars still move, so the game goes on as before.
- (2026-12-16) p190: Early Test Runs (the recomp's v311-v311g): Settings' Gameplay tab, heading
  "Missions": Off / Story / Souls (`[game] early_testruns`, RECOMP_EARLY_TESTRUNS), live (the next
  time Roboy's menu is built). `CRoboyMenuFull::FillStageItems` builds the test run pages before
  chapter 9 too when on, a stage counting as complete when its souls are held and its test runs
  may be played (`TestRunOpen`: Story's rules: 99th Street after chapter 2, the Sewage Facility and
  its Bottom Point after 3, Sky Dinosaurian Square after 6, Dogenzaka Hill / the Skyscraper
  District / Hikage Street after 7 with their battle won, global flags 15 / 17 / 16; the rest at
  the end as before; Souls: any chapter). The kinds and the Test Run button follow the open rows,
  as the game marks them. `CStageScores` gives the character rewards before chapter 9 too when on.
  In source, so no "told 9" trick: the rows are decided where they are built.
- (2026-12-16) p191: bigger graffiti (the recomp's v310-v310k), JSRF/Files/PortGraffiti.cpp, on by
  default (`[game] hires_graffiti`, RECOMP_HIRES_GRAFFITI=0 off). `FileManager::CopyTagToImage`:
  a .prs 2, 4 or 8 times its slot (g_tagRects) kept, the game's copy made its slot's size in place
  (render_dxt3_shrink); not a custom slot; a .grf beside the .prs (read with the game's own
  CreateFile, its A: path) at 2-8 times used instead, lossless. `WriteCombinedImage0` and `1`
  (the recomp hooked only the first): the bigger sheet built from the game's (DXT3 blocks spread
  out, the pieces over it; uncompressed with a .grf, up to 4 times) and handed to the renderer's
  existing stand-ins (render_tex_standin / _bgra). `readMarkTex`: the graffiti select's .grf at 2-8
  times made its slot's size in place, the big picture a stand-in for the menu's texture
  (render_tex_standin_rgba, both row orders). Part 4 done.
- (2026-12-17) Step 5, the port's own Direct3D (Xbox), `src/D3D/`. The game takes 111 functions
  and 7 arrays/tables from the library (all through MUSASHI, one from CRI), and the drawing path
  reads the library's device by offsets, its streams, slot mapping and fixed-function math. In
  stages, each taking over a group of calls: the port's function keeps its own state and hands the
  call on to the library, built with those exported names prefixed XDK_ (`src/D3D/xdk_names.h`,
  `-include`d into its build; `xdk_calls.h`), which still draws; each stage is checked at every draw
  against the library before the drawing path uses it, as p45-p59 were. Then the library goes:
  5.1 transforms, viewport, material, lights, the render target's scales; the fixed function.
  5.2 render and texture states, textures, the render target and depth buffer, scissors.
  5.3 resources: creation, headers (XGSet*Header), locks, Register, contiguous memory.
  5.4 vertex shaders (declarations, programs, slots, passthrough, fog), pixel shaders, constants,
      streams and indices.
  5.5 the device: creation, modes, caps, swap and present, the vertical blank, gamma, tiles; the
      draws and clears; the library out of the build and `xdk.patch` down to what is left (XAPI and
      the rest of src/XDK are not built already).
- (2026-12-17) p192, 5.1: `src/D3D/d3d_device.h` (the device as the port keeps it),
  `d3d_transform.cpp` (Direct3D_CreateDevice, Reset, SetRenderTarget, the two multisample modes,
  SetViewport, SetTransform / GetTransform (answered by the port), SetMaterial, SetLight,
  LightEnable), `d3d_ff.cpp` (`port_ff_build`: model-view, composite to the screen with the
  viewport, anti-aliasing scale and depth range, the inverse for normals, texture generation and
  matrices, lights in eye space with the material). `host/d3d_vertex.c` builds it beside the
  library's `port_d3d_ff` at every fixed-function draw and logs "d3d check: fixed function: N draws
  compared, M differ" (at 1000, 10000, ... draws) and the first 12 differences; the library's is
  still drawn. The vertex shader's flags and dimensions still come from the library (5.4).
  build_port.sh rebuilds every object when the flags change (`flags.txt`).
- (2026-12-17) p192's run: "d3d check: fixed function: 100000 draws compared, 0 differ" (title, menus,
  a stage, a cutscene).
- (2026-12-17) p193: the fixed function is the port's: `port_ff_build` is what the drawing path draws
  with, and the library's `port_d3d_ff` is gone from lazy.cpp (`xdk.patch`). 5.2's first part: the
  port keeps the textures per stage (SetTexture handed on, GetTexture2 answered), the scissors (a
  new viewport puts them around it, as the game sets no others), the mip bias of the render
  target's scale, and `port_d3d_view` gives what the drawing path reads of the device
  (`include/port_d3d.h`: textures, palettes, render target, depth buffer, back buffer, the shown
  size, the anti-aliasing and supersampling scales, the mip bias, the scissors; the pixel shader
  fields stay the library's until 5.4). `host/d3d_state.c` now reads that view instead of the
  device's offsets; it is filled from the library and checked against the port's at every draw:
  "d3d check: device: N draws compared, M differ", the first 12 differences.
- (2026-12-17) p193's run: looks as before (the port's fixed function drawn). The device check:
  209 of 983865 calls differ; the 12 lines logged were all one call, a clear the library makes
  while the device is being made (Direct3D_CreateDevice clears before it returns, so before the
  port has its buffers), which hid the rest.
- (2026-12-17) p194: the device check waits until the port's device is made (`ready` in the view),
  logs each value's first difference (up to 40) with the kind of call (draw, clear, swap: a
  `why` argument to `d3dn_state`) and its number, and counts calls, not draws.
- (2026-12-17) p194's run: after the device is made only three values ever differ, all first at the
  same call: texture 0 (the library's: the back buffer), the render target (the library's: the
  shown buffer) and the depth buffer (the library's: none). That is the swap's copy, which the
  library draws inside Swap with its own state (SetRenderTarget(frame buffer 1, NULL),
  SetTexture(0, frame buffer 0), restored afterwards); 3823 of 2,000,000 calls.
- (2026-12-17) p195: the drawing path reads the port's device view (textures, render target, depth
  buffer, scales, mip bias, scissors) for every draw, clear and swap, except the swap's copy (`why`
  "swap copy", draw kind 6), which keeps the library's until the port's Swap (5.5). The library's
  view is still read and checked against the port's at every other call; the pixel shader fields
  stay the library's (5.4).
- (2026-12-17) p195's run: "d3d check: device: 1000000 calls compared, 0 differ"; looks as before.
- (2026-12-17) p196, 5.3: resources are the port's, `src/D3D/d3d_resource.cpp`: CreateTexture,
  CreateVolumeTexture, CreateImageSurface, CreateVertexBuffer, CreateIndexBuffer,
  D3DTexture_GetSurfaceLevel, XGSetSurfaceHeader / VertexBuffer / IndexBuffer, D3DResource_Register,
  GetType, AddRef, Release (the device's own references in Common bits 19-22 respected, as the
  library still sets them), D3DSurface_GetDesc, D3DTexture_GetLevelDesc, the three LockRect/LockBox,
  D3DVertexBuffer_Lock, D3D_Alloc/FreeContiguousMemory. The port's own format table, Format/Size
  encoding, level layout and descriptions. Headers come from GlobalAlloc and memory from the
  kernel's contiguous allocator, as the library's, so either can free what the other made while
  both are built. Checked per call (`d3d_check.cpp`): a creation is first made by the library,
  compared (Common, Format, Size, Data and Parent for a level surface) and released, then made by
  the port (one allocation at a time: memory is short); locks and descriptions are compared with the
  library's on the same resource; on a difference the library's result is used and logged ("d3d
  check: resources: ..."), with "N calls compared, M differ".
- (2026-12-17) p196's run: "d3d check: resources: 1000 calls compared, 0 differ" (every texture,
  surface and lock of the title, menus, a stage and a cutscene), no difference logged.
- (2026-12-17) p197: resources are the port's alone (the library's calls in d3d_resource.cpp gone;
  its functions still built under XDK_ names until the library goes, for its own internal use).
- (2026-12-17) p197's run: as before; device check 0 of 1,000,000.
- (2026-12-17) p198, 5.4's first part: `src/D3D/d3d_shader.cpp` keeps the vertex shaders (the
  port's own objects, each holding the library's handle while it is built: declarations parsed
  into 16 slots, FVF codes, programs and declared constants), SetVertexShader (a program loaded at
  0 with its constants), SetVertexShaderConstant (+96), SetShaderConstantMode (fixed function's
  c[60]-c[62]), SetStreamSource, SetIndices, SetVertexData2f/4f, SetTextureState_TexCoordIndex
  (slot mapping and the (0,0,0,1) reset of a generated stage's input), SetScreenSpaceOffset, and
  a new device's set-up as the library makes it (ShaderReset). Direct3D's own constants are worked
  out at the draw from the state they depend on, not refreshed at every change as the library
  does: the viewport's c[58]/c[59] (c[59] alone for fixed function) and the passthrough program's
  c[0]/c[1] (with the port's 2D centring). `port_d3d_vertex_view` gives the flags,
  dimensionality, slots, mapping, streams, index base, program memory and start, and the 208 rows
  of constants and attributes; `d3dn_vertex_check` (host/d3d_vertex.c, after the library's state
  flush) compares them all with the library's at every draw: "d3d check: vertices: ...". The
  library's still drawn; the pixel shaders, the passthrough programs' choice, the stage program
  and bump environment come next (5.4's second part).
- (2026-12-17) p198's run: 667305 of 1,000,000 draws differ, every logged kind explained: the swap's
  copy (draws 1, 12, 306, 1883: the library's own XYZRHW|TEX1 shader, constants and white
  diffuse, set inside Swap), stale places of unused slots (the library's FVF shader keeps them),
  and constants refreshed by the library at state changes but read by no draw in between (c[0]/c[1]
  outside passthrough: c[1].y 28 left from a screen offset; c[58] outside programs).
- (2026-12-17) p199: the vertex check compares only what the draw reads (see the comment at
  d3dn_vertex_check): no swap copy; a slot's stream and offset only when it is used; c[0]/c[1]
  for passthrough, c[58] for programs and passthrough, c[59]-c[62] always, the other constants for
  programs; the attributes always.
- (2026-12-17) p199's run: 1426 of 1,000,000 draws differ, all one thing: diffuse (attribute 3)
  white in the library's, the game's last value in the port's. The swap's copy sets an XYZRHW|TEX1
  shader without colours (SwapSetState), which resets the four colour attributes; setting the
  game's shader back after (SwapRestoreState) leaves them so.
- (2026-12-17) p200: D3DDevice_Swap is wrapped (handed on) and resets them as the copy does.
  The drawing path takes the vertex layout from the port: `d3dn_vertex` reads one
  PortD3DVertexView, the port's (`port_d3d_vertex_view`) for every draw but the swap's copy, the
  library's (`vertex_view_library`) for that; shader flags, texture coordinate sizes, slots, slot
  mapping, streams, index base, program memory and start. The constants are still the library's
  image (they go with the swap, 5.5), checked against the port's as before.
- (2026-12-17) p200's run: device and vertex checks 0 of 1,000,000; looks as before.
- (2026-12-17) p201, 5.4's second part, `src/D3D/d3d_pixel.cpp`: pixel shaders are the port's
  objects (holding the library's handle while it is built; their combiners still reach render
  states 0-56 through the library's SetPixelShader / SetPixelShaderConstant); the stage program
  (from the textures and the stage before's bump op, or the shader's texture modes, fitted to the
  textures with TEXMODE_ADJUST) and the bump environment (unit = stage + 1, = stage with a pixel
  shader) are worked out at the draw, in the device view; the passthrough programs are the port's
  own three (specular-alpha, z and 1/w fog), written in the GPU's encoding (`Encode`) and checked
  here by decoding them against the library's: the same operations, fewer paired. The drawing path
  uses all of them for every draw but the swap's copy; the pixel shader's presence and spec/fog are
  checked in the device check, the stage program and bump environment against the library's after
  its flush ("d3d check: stages: ...").
- (2026-12-17) p201's run: device, vertices and stages 0 of 1,000,000; the port's passthrough
  programs drawn without a difference seen.
- (2026-12-17) p202, 5.5's first part: the draws are the port's (`src/D3D/d3d_draw.cpp`:
  DrawVertices, DrawIndexedVertices, the two UP draws, Begin/End; SetVertexData2f/4f give the
  bracket's vertices), each handed to the drawing path at once, without the library's state flush;
  the vertex constants and attribute values reach the drawing path from the port
  (`port_d3d_constants_write`, an unchanged write not passed on), the library's
  `port_native_constants` a no-op. With no flush per draw the library's stage program and bump
  environment are left stale between swaps, so the stages check is gone (p201: 0 differences); the
  swap's copy still flushes and draws with the library's own. `D3D__DirtyFlags`' direct-input bit
  is no longer read (nothing clears the flags now; the game sets no direct input).
- (2026-12-17) p203, 5.5's second part: Microsoft's Direct3D library is out of the build, and with it
  every comparison. The port's Direct3D is the whole of it: `src/D3D/d3d_device.cpp` (the device:
  frame and depth buffers as the console's library lays them out, display modes, format checks,
  capabilities, Swap with the console's swap count, Clear, CopyRects, tiles, gamma, the vertical
  blank at 59.94 Hz with BlockUntilVerticalBlank, the title's callback and the raster status; the
  first Swap opens the window, as the first flip did) and `src/D3D/d3d_state.cpp` (the render and
  texture state arrays the game writes itself, the complex setters, ZBias' polygon offsets, a new
  device's states). Pixel shaders copy their combiners into render states 0-56 and pack their
  constants into the registers their mappings name; the device holds its own reference on a
  texture, stream, index buffer, render target and depth buffer while set. The drawing path reads
  only the port's views (the library's device offsets, the swap copy and the stage/bump hooks are
  gone); the GPU register block, the null-hardware bridge (`src/XDK/nv2a_bridge.cpp`) and the kernel
  calls only the library made (events, HAL, AV pack, instance memory) are removed, as are
  `src/D3D/xdk_names.h`, `xdk_calls.h`, `d3d_check.cpp`, `tools/jet2.sh` and `xdk.patch`: no
  Microsoft code is fetched or built.
- (2026-12-17) p203's run: everything works without the library (title, menus, stages, cutscenes,
  music, pause and quit). Seen at one shop front: its glass blinked, hiding the people and the
  shadows behind it for about 2 s, then showing them for about half a second, over and over (gone
  once the glass is broken). The see-through fix's learning: a draw is glass when at least a quarter
  of what it draws is see-through (v314a); this window is drawn in one draw with its solid frame, so
  it came out under a quarter, was drawn whole for 90 frames, then asked again (split while asked,
  shown right) and judged solid again. Not from p203.
- (2026-12-17) p204: a draw is also glass when its see-through part is a pane's size, 1/64 of the
  640x480 screen at the render scale, whatever the rest (render.c, `see_learn_frame`; the first 16
  such draws logged "kept as glass for its area"). Cut-outs' soft edges stay far below it.
- (2026-12-17) p204's run: three draws kept as glass by the new rule (16-21% see-through), but the
  shop window still blinks: it is another draw, whose answers are not known.
- (2026-12-17) p205, diagnostic (to be removed): each learning answer for a draw of at least 1/256
  of the screen is logged ("[SEEDBG] frame, kind: see-through and solid pixel counts -> decision"),
  the first 400.
- (2026-12-17) p205's run, at the shop front (stage 1): two large kinds (9526A5ED, 7-10 million
  samples; 49056FF9, 2.6 million) are asked again every ~102 frames, answer see-through 0 three
  times and go back to solid for 90: about 1.7 s whole, 0.2 s split, the blink's rhythm. Why
  splitting a draw with no see-through pixels changes the picture is not known yet.
- (2026-12-17) p206, diagnostic (to be removed): each answer also logs the draw (texture, size,
  format, other stages, index count, blend, alpha test, stencil, depth writes, band, surface);
  `RECOMP_SEEDBG_SPLIT=kind,kind` (hex) always splits those kinds, to test which one shows the
  glass right.
- (2026-12-17) p206's runs: the sky (9526A5ED: untextured, 765 indices, band 1) and stage 1's backdrop
  layer (49056FF9) forced split: still blinks, so not them. The shop window is 23EBF7E8 (a 512x512
  texture, 678 indices, 1-2 million samples): judged glass at one view (99k see-through of 446k, the
  p204 rule), solid at others when asked again after 30 s (2-5k see-through of 1.2-1.9 million),
  and so whole for 90 frames, split while asked: the blink, coming and going with the view.
- (2026-12-17) p207: a kind found to be glass stays glass, never asked again (render.c, state 4).
  Until a window has once been seen well enough to be judged glass it can still be judged solid.
- (2026-12-17) p207's run: the shop window (23EBF7E8) counted exactly 0 see-through pixels at every
  question while standing in front of it, yet showed the people behind it while split. The learning
  could not judge it, so the guessing was set aside and the game's own order read instead.
- (2026-12-17) How the game draws glass (`CActMan::drawMany`, `drawFuncArgs`): pass 0 the stage's
  static objects, pass 1 its transparent objects (type 3: windows, glass; `StageBin::DrawTransparent`),
  the first shadow volumes, pass 5 the characters, ..., passes 7/8 the sorted objects (type 1). The
  glass is blended with depth writes on (nothing turns them off; the game's own translucent states
  enable them), so whatever is drawn behind a window afterwards, the characters and the crowd, fails
  the depth test: hidden, on the console too. The recomp's see-through fix undid that per draw by
  guessing which draws were glass from pixel counts (the blinking).
- (2026-12-17) p208: the stage's transparent objects are drawn in pass 8, after the characters and the
  crowd and before the sorted objects (`CStage::DrawListDefault`, JSRF_PORT), as a modern renderer
  draws what can be seen through last; the widened regions (pop-in fix) apply to it there too. The
  renderer's see-through fix is off (`RECOMP_SEETHRU=1` turns it on); the p205/p206 diagnostics are
  removed.
- (2026-12-17) p208's run: the crowd and some other things still hidden behind glass. Pass 8 is shared
  with the actors flagged 0x100 (the crowd's CEffectList, the walkers, CPathEnemy, CBounceMachine...),
  some drawn after the stage, and thrown objects are pass 12/13 (0x1000).
- (2026-12-17) p209: the transparent objects in the world's last pass, 14 (flag 0x2000, added to
  CStage under JSRF_PORT; the only other user is CRibbonTrail), pass 8 back to the sorted objects alone.
- (2026-12-17) p209's run: nothing changed, the window still drawn and still hiding the crowd: so it is
  not one of the stage's type 3 objects.
- (2026-12-17) p210, diagnostic (to be removed): each F9 draw log line starts with its source: the
  draw pass (phase), the actor's ActID and object (`port_draw_source`, from CActBase::drawManyDefault)
  and which of the stage's lists (`port_draw_sub` in StageBin: backdrop, static type 0, transparent
  type 3, sorted type 1, own matrix type 2). p209's move kept.
- (2026-12-17) p210's run, screenshots at the shop front with the glass whole and broken: with it whole,
  the people and some walls behind it (a tiled building) are missing, though the F9 log shows the
  window (stage type 3, 678 indices, 820F1A80) drawn last in pass 14, after the crowd (pass 6), the
  walkers (3, 8) and the stage's shadow volumes (17/18). So it is not hiding them by depth: either
  something else covers them or the game does not draw them while the glass stands.
- (2026-12-17) p211, test (to be removed): `RECOMP_GLASS` 0 glass last (default), 1 not drawn, 2 last
  without depth writes, 3 in pass 1 as the game; p210's draw sources kept.
- (2026-12-18) p211's run (glass not drawn): glass still on screen and the building behind the booth
  still missing, so neither is the stage's type 3 draw alone. The building behind is most likely the
  game's region culling (the glass's painted, opaque reflection covers it on the console); the people
  are not known. Set aside for now.
- (2026-12-18) p212: the stage's glass back in pass 1 as the game draws it (p208-p211's moves, the draw
  sources and RECOMP_GLASS removed); the renderer's see-through fix stays off (`RECOMP_SEETHRU=1` on).
  To take up again: the waterfall on 99th Street shows the crowd behind it (compare how it is drawn),
  and the regions behind glass (the pop-in fix's widening on Chuo Street).

## 2026-12-18 — Step 6: trim the renderer's Xbox GPU emulation

The game now draws through the port's own Direct3D (step 5), so the renderer no longer has to guess
what the game did from GPU-side memory. Step 6 takes out what it did as a GPU emulator, one stage at
a time, each checked against the old output:

- **6.1** Written pages instead of hashing texture and surface memory.
- **6.2** Render targets kept on the GPU; no readback into Xbox memory except where the CPU reads it.
- **6.3** Shaders translated when they are created, not found by their bytes at draw time.
- **6.4** A Direct3D-shaped `RdState`: no guest addresses or Xbox register formats.
- **6.5** A Direct3D-shaped `backend.h`, ready for the Vulkan backend.

### p213 — 6.1: written pages

- `host/write_watch.c` (new) implements the renderer's `xbox_gw_*` (until now stubbed off, so every
  bound texture was hashed once a frame). The Xbox RAM arena is mapped with `MEM_WRITE_WATCH`
  (`xbox_kernel.cpp`); `GetWriteWatch` gives the pages written since the last call, by anyone. Each
  call is a generation; a mark keeps the generation it was made at, and its range is clean while no
  page in it has a later one.
- The record is asked for at each frame's first check (Swap hints it), after any texture or surface
  lock (`d3d_resource.cpp`: `port_ww_hint`), and after the renderer's own writes into the memory
  (`xbox_gw_host_write`).
- The log's minute report adds a `watch:` line (checks answered unhashed / hashed, page writes, polls).
  The renderer still hashes one watched texture a frame and logs `[GW] missed a write` if the record
  missed a change.
- `RECOMP_WRITEWATCH=0` turns it off (every texture hashed as before) for comparison.
- (2026-12-18) Seen while testing p213: the start menu's souls and graffiti box (bottom left) black
  since p202. F9 logs of p201 and p202 at the menu differ only in its five lit fixed-function draws
  (no normal array): normal "none" in p201, "set 0 0 0" in p202. p202's ShaderReset passed all 208
  rows to the drawing path, the 16 attribute rows too, so every attribute counted as given (0,0,0,1);
  the renderer lights a draw with a given zero normal by ambient alone (dark), one never given faces
  the viewer. p214: the reset passes on the 192 constants only, and an attribute set by the game or
  Direct3D is always passed on (even unchanged), as the library's image had it.
- (2026-12-18) p214's run: the start menu's box right. p213's write-watch: 1,778,472 texture and
  surface checks answered without hashing, 556 hashed, 44,996 page writes in 3,617 polls, no missed
  write. 6.1 done.
- (2026-12-18) 6.2, first the facts. The renderer already keeps a drawn target on the GPU until
  something on the CPU side needs it (the frame goes to the window from the GPU; a texture made
  exactly from a target is copied on the GPU). It still reads a target back into guest memory when
  its address is drawn in another shape (reshape), when its slot (16) goes to another target
  (evict), when a texture overlaps a target in a way the GPU copy can't stand for (texture), and
  with `RECOMP_GL_EAGER_READBACK` (eager). p215: each cause counted, the first six of each logged
  (`[GL] read back (...)`, and the texture and target for the texture cause), and the minute report
  adds a `targets:` line (read back by cause, uploads, GPU copies, the CPU's copy taken or the GPU's
  dropped, frames read). Which of these JSRF meets decides what 6.2 changes.
- (2026-12-18) p215's run (title, menus, Roboy's garage, graffiti select, a stage with boosting, a
  cutscene; one minute's report): targets read back 0 times by any cause; 148 textures made from
  targets, all copied on the GPU; 3 uploads into targets; 1 target dropped because the CPU reused its
  memory (graffiti select's previews, as known); 2 frames read before the window took them. So JSRF's
  targets already stay on the GPU. What 6.2 lacked was the one case the plan names: the CPU reading
  a target it drew, which got stale memory (nothing read the GPU's copy back on a lock).
- (2026-12-18) p216, 6.2: Direct3D's LockRect (texture and surface levels; volumes are never targets)
  tells the renderer the range the CPU is about to touch (`render_cpu_access`), and a target drawn
  there is read back first (the `lock` cause in the `targets:` line). Otherwise a target's pixels
  never leave the GPU for the game. The old fallbacks that read back or stored into guest memory are
  gone: `RECOMP_GL_EAGER_READBACK` (every target on leaving it), `RECOMP_GL_TEX_READBACK` (no GPU copy
  for textures) and `RECOMP_GL_PRESENT_GUEST` / `RECOMP_FB_DUMP_FLIPS` (the frame through guest
  memory). Reshape, eviction and a texture the GPU copy can't stand for still read back (none seen).
- (2026-12-18) p216's run: as before; the one `lock` read-back was graffiti select's preview target
  (81C56900), locked by the game to load the garage's textures over it (p215 counted it as dropped).
  176 textures from targets, all on the GPU. 6.2 done.
- (2026-12-18) 6.3, vertex programs. Until now every program draw packed the program out of an image
  of the GPU's program memory (136 slots, as SetVertexShader loaded it), hashed it and compared it
  with a cache of 256 in `host/d3d_vertex.c`, and the renderer hashed and compared it twice more
  (`render_prepare_vsh`, `render_draw_raw`'s `vsh_find`). p217: a program is packed once, when
  Direct3D creates the shader (`PortD3D::TranslateProgram`, `src/D3D/d3d_shader.cpp`; the three
  passthrough programs at their first use, `d3d_pixel.cpp`), and handed to the renderer, which keeps
  it under a handle (`render_vsh_new` / `render_vsh_free`, `render/render.c`, a spin lock for loading
  threads). A draw names its program by handle (`NativeDraw.vsh`, `RdVs.vsh`, the vertex view's
  `vsh`, `vsh_length`, `vsh_inputs`); the renderer keeps, per handle and variant (usual, exact), the
  GL program last built for it and the build's serial, so a draw finds its program without hashing
  (only the first draw, or one after its slot went to another program, calls `vsh_find`). Gone: the
  program memory image (`s_programSlots`, `program_start`), the host's program cache. The GL
  translation is still made at the first draw (the shader cache on disk and the background builds
  are keyed by content, as before).
- (2026-12-18) p217's run: everything drawn; 31 vertex programs ready through their handles. The run
  compiled every shader anew because the `shader_cache` folder had been deleted before it, not
  from p217 (the cache is keyed by the GL sources and the driver, which p217 leaves the same).
- (2026-12-18) 6.3, pixel shaders: decided to leave them as they are until the Vulkan backend. On the
  Xbox a pixel shader is a register setup, not a program: creating one fills the combiner registers
  (render states 0-56), and per draw `d3dn_state` only copies them (or builds the fixed-function
  stages' setup); the renderer then finds the fragment shader specialised to that setup by a
  37-word key. That is cheap, and the translation itself can't move to creation under OpenGL 3.3:
  a specialised fragment shader is linked with each vertex program it is drawn with (and its depth
  twin), so it exists only once that pair is known. With the Vulkan backend's pipelines (separate
  stages, built ahead) a pixel shader's fragment stage can be made when the shader is created.
  6.3 done with that.
- (2026-12-18) 6.4, a Direct3D-shaped `RdState`, in stages: (1) the recomp's leftovers out of it and
  the renderer; (2) render targets and depth buffers as the port's Direct3D surfaces (a handle and
  a size and format), not guest addresses, host pointers and pitches; (3) textures likewise, their
  memory known to the port's Direct3D rather than looked up by address; (4) blend, depth, stencil,
  cull and alpha state in the renderer's own terms; (5) the state built when the game changes it,
  not at every draw. Each stage checked as before.
- (2026-12-18) p218, 6.4 (1): the recomp's widescreen squeeze and sun are gone from `RdState` and the
  renderer (both were replaced at source: widescreen p125, the game's own sun p187; the port never
  set them): the fields `ws_k`, `ws_c`, `ws_2d`, `ws_edge`, `ws_stretch`, `ws_box`, `sclip_x/w`, `sun`,
  `sun_z`, `sun_w`; the vertex shaders' squeeze and edge push (`u_wsk`, `u_wsc`, `u_ws2d`, `u_wsedge`,
  three variants) and the fragment shader's sun depth; the clip squeeze; our sun's picture
  (`s_suntex`, built at start), its visibility queries and the lens flare in the overlay
  (`lensflare_on`, `RECOMP_NO_SUN`); the sun diagnostic's marks (`render/marks.h`); `ws_squeeze_k`
  and photo mode's unsqueeze (a photo is the frame as drawn). 391 lines out. The shaders' sources
  changed, so the first run compiles them all again. Checked with glslangValidator.
- (2026-12-19) p218's run: the shaders' new sources built before the start (108 in 4.2 s), all as
  before. 6.4 (1) done.
- (2026-12-19) 6.4 re-scoped after reading what (2)-(4) would change. (2) and (3), targets and
  textures as handles: on the Xbox a resource is its memory. The game makes texture headers over a
  surface's memory (graffiti select's previews, the boost effect's frame copy, the "copied to
  textures" count), and only the address ties the texture to the target it shows; a handle would be
  the address renamed. So addresses stay the identity of targets and textures, as in the console's
  Direct3D, and what was emulation in the description goes: the surface's host pointer (`surf_host`,
  derived by the renderer from the address as textures already are). (4), blend, depth, stencil and
  cull in the renderer's own enums: they reach it as GL values because the Xbox's Direct3D values
  are GL's, a fixed vocabulary the Vulkan backend maps with a table; renaming gains nothing. Dropped.
  (5), state built on change: the game's code also writes `D3D__RenderState` and `D3D__TextureState`
  itself (the XDK's inline setters compiled into `MUSASHI/DeviceSetup.cpp`, `MGameGL.cpp`), so it
  needs those writes routed through the port first. Measured before deciding.
- (2026-12-19) p219: `surf_host` out of `RdState`. The minute report adds a `draw time:` line: the
  game thread's time in the drawing path since the last report and per draw, split into building
  the state (`d3dn_state`), the vertex layout (`d3dn_vertex`), gathering data and constants
  (`d3dn_draw` up to the renderer) and the renderer's call (`render_draw_raw`), timed with the
  performance counter.
- (2026-12-19) p219's run (three minutes: title, garage, a stage, cutscenes 40-44): the game thread
  spends 4.5-5.1 us a draw in the drawing path (5.5 s in the first minute's 1.08 M draws): state
  0.22 us (4%), layout 0.14 (3%), data and constants into the rings 2.0 (40%), the renderer's call
  2.7 (53%). Building the state only on change would save at most the 4%; 6.4 (5) dropped, 6.4 done.
- (2026-12-19) Before 6.5: the recomp already had a native Vulkan backend behind this same interface
  (`render/backend.h` is the recomp's `nv2a_rb.h`: the same 114 entry points and dispatch table,
  `backend.c`'s `g_rb`), built as vk6-vk17b and merged as v312: state caching, rings, pipelines made
  ahead, background shaders, a recording thread, targets as images; RX 6900 XT 1.3-1.6 us a draw
  against OpenGL's 2.1-2.5 (`claude/jsrf-render-backends-plan.md`). The files are in the reference
  worktree (xboxrecomp `src/kernel/`, MIT): `nv2a_rb_vk.c` (3444 lines, the backend), `glvk.c` (3148,
  its Vulkan core), `nv2a_vk.c` (2037, device, swapchain on the game window, SPIR-V and pipeline
  caches); dependencies Vulkan-Headers and volk (sources) and glslang (C++, library only, GLSL to
  SPIR-V at run time). The port's `render.c` still has the backend's pipelines-ahead wait. So the
  Vulkan step can bring that backend across instead of writing one under a reshaped interface.
- (2026-12-19) Decided: 6.5 as planned, a Direct3D-shaped `backend.h`, then a new Vulkan backend
  under it (the recomp's backend stays a reference). 6.5 in steps, by what Vulkan needs most:
  (1) uniforms as constant buffers, a group at a time: the vertex program's constants, fixed
  function's transforms and lights, the combiner, alpha and fog, the target's view and depth;
  (2) the fixed state as state objects (`RbFixed` already sends blend, depth, stencil, cull and the
  colour mask as one block: what's left is making it a whole pipeline description with the program
  and vertex layout); (3) vertex layouts as objects; (4) textures and samplers; (5) targets as passes
  with explicit copies and read-backs; (6) the GL-only calls gone.
- (2026-12-19) p220, 6.5 (1a): the vertex constants are a constant buffer. `backend.h`: constant
  buffer slots (`RB_CB_VSCONST`), `rb_cbuf_bind` (a buffer range for a slot; GL
  `glBindBufferRange`), `rb_cbuf_slots` (a program's blocks to their slots; GL
  `glUniformBlockBinding` by name), `RbCaps.cbuf_align`. The shaders' `u_c[192]` is
  `layout(std140) uniform VsConst`. Each generation of the 192 (a new one at each constants write
  in the port's Direct3D; attribute writes no longer start one) is copied whole (3 KB) into the
  next slot of an 8 MB ring (mapped and fenced as the vertex rings; glBufferSubData without
  persistent buffers) and bound for every program; until now each program was sent, by uniform
  calls, the constants changed since it last ran. Gone: per-constant generations
  (`d3dn_constants_changed`, `RdVsState.const_changed`), each program's `u_c` location and live
  length, `RECOMP_GL_FULL_CONSTS`. Shaders checked with glslangValidator; their sources changed, so
  the first run compiles them again.
- (2026-12-19) p220's run: everything right, but the drawing path grew from 5.1 to 7.5 us a draw
  (renderer 2.7 -> 4.6 us, data 2.0 -> 2.5): the constants change at almost every draw (each object's
  matrices; `SetConstants` already drops unchanged writes), and each change copied all 192 (3 KB)
  into the ring where the uniform path sent a matrix or two.
- (2026-12-19) p221: a range copies only the rows the draw's program reads. Each program's set is
  worked out when it's handed over (`vsh_constant_mask`, from the packed sources: a constant read
  sets its row, an a0-relative read takes all); fixed function reads c[59]. The bound range is still
  the whole block (GL wants the block's size), its other rows left stale and never read. With the
  same generation, a program reading rows the bound range lacks gets a new range with those added.
  The minute report adds `constants:` (ranges made, rows copied).
- (2026-12-19) p221's run: the stage minute back at p219's cost (4.90 us a draw against 4.46-5.11),
  the title and menus' minute still higher (6.66 against 5.11). `constants:` 475 k ranges a minute,
  170 of 192 rows each: most of JSRF's programs read constants a0-relative (skinning palettes), so
  they take every row. The copying is ~1.3 GB a minute (~0.1 s of memcpy), not the cost; the rest,
  ~4 us a range, is on the GL side (the bind) or the queue backing up behind it. To be measured.
- (2026-12-19) p222: the minute report adds `GL calls:` (the backend's `rb_call_stats`, uncalled
  since the port began): GL calls made and the most made, the GL thread's queue (commands queued,
  waited for, the game thread's waits for room), and now the GL thread's busy time (wall time less
  its idle spins and sleeps, `s_gt_idle_tsc`) and the constant-buffer binds' count and time on it
  (`glBindBufferRange` timed with rdtsc), with frame latency.
- (2026-12-19) p222's run: the GL thread busy 2.6 s of 60 (4%); 480,665 constant-buffer binds took
  60 ms there (0.12 us each); the title and menus' minute at 5.17 us a draw, p219's 5.11. So the
  constant buffer costs nothing, p220-p221's first minutes were the scenes, and the drawing path's
  ~5 us is the game thread's own work (render.c and the data), not the driver. GL calls 5.0 a draw,
  the most after the draws `BindTexture` (0.8), `UniformMatrix4fv` (0.6: fixed function's matrices),
  `ActiveTexture`, `UseProgram`, `BindVertexArray`, `Enable`. 6.5 (1a) done.
- (2026-12-19) p223, 6.5 (1b): fixed function's uniforms are two constant buffers. `FfXform`
  (std140, row_major: the composite, four model-view, the inverse and four texture matrices, the
  texture planes, the skin mode, which texture matrices and texgen modes) changes with each object;
  `FfLight` (ambient, emission and the material's alpha, colour material, light modes, specular,
  eight lights' colours, half vectors, directions, positions, attenuation and ranges, vec3s padded
  to vec4) only when lit draws change it. Both from the constants' ring (`cb_push`); the renderer
  compares against the last sent (`s_ff_last`) instead of each program's copy. 23 uniforms and their
  locations gone. The four FF variants checked with glslangValidator, the blocks' offsets with its
  reflection against `CbFfXform` / `CbFfLight`.
- (2026-12-19) p223's run: everything right but the HUD's spray can counter (the can and its x),
  coloured differently by where the player stands and looks: wrong colours, black, gone. The can is
  a lit fixed-function draw reading `FfLight`. Lights rarely change, so its range stayed bound while
  the constants' writes moved the ring on; the ring wraps every few frames, and the memory under the
  bound range was reused (until p223 only `VsConst` used the ring, rebound at each write). Draw time
  3.96-7.79 us a draw by the scene (the stage minute 3.96); GL thread 7-8% busy.
- (2026-12-19) p224: each slot keeps where the ring stood when its range was written (`s_cb_lin`); a
  range the ring has moved half its size past is made again before a draw reads it (`cb_stale`:
  `VsConst` as a fresh generation, `FfXform` with `FfLight`, or `FfLight` at the next lit draw).
- (2026-12-19) p224's run: right (the spray can as it should be). Draw time 5.45 us a draw in a
  minute of title, garage, a stage and a cutscene; GL thread 5% busy. 6.5 (1b) done.
- (2026-12-19) p225, 6.5 (1c): the last uniforms are two constant buffers, and the renderer's
  shaders read no plain uniforms but their samplers' units (step 4's). `VsDraw` (std140, 56 bytes:
  the target's size, depth scale and the menus' exact-depth base, the HUD scale, fog's parameters,
  screen space, fixed function's present inputs, fog on and its mode) is declared alike in the
  three vertex templates and the fragment shader, which reads fog from it. `PsDraw` (1208 bytes: the
  combiner's factors, final constants, input and output words, stage program, bump matrices and
  luminance, the other-stage input, clip-plane mode, fog colour, the polygon offset, alpha test, the
  depth's direct write and far backdrop, each stage's texture scale, cube and valid flags) only in
  the fragment shader; arrays keep their GLSL types (std140 pads each element to 16 bytes), so no use
  changed. The specialiser renames PsDraw's word members (`p_*`, the layout kept) and puts its
  constants after the block (`/*SPEC*/`). Each block is made when any of it differs from the last
  made (`s_vsd_sent`, `s_psd_sent`) or the ring has moved past it. Gone: 41 uniform locations,
  each program's applied copies (`ap_*`, `vs_present`, `vs_fog`), the per-field change tests.
  Checked: the vertex templates, the fragment shader and a specialised one with glslangValidator,
  the offsets with its reflection against `CbVsDraw` / `CbPsDraw`.
- (2026-12-21) p225's run: right (HUD scale tried 1.0-1.3). Draw time 10.6 us a draw and the GL
  thread busy 17.6 s of 85 in the first minute, after the new shader sources were compiled.
  Reported: with the `shader_cache` folder the game stutters and has long black screens after
  loading; with the folder deleted it runs smooth. The recomp found the same on an RX 9060 XT
  (`claude/jsrf-vulkan-plan.md`: loading a program binary 190-215 ms median, compiling from source
  5.5 ms). The driver does a loaded binary's work at its first use, on the GL thread; v79's opposite
  finding (run 78) was an older driver. 6.5 (1c) done.
- (2026-12-21) p226: our program-binary cache is off unless `RECOMP_GL_SHADER_CACHE=1` (was on
  unless `RECOMP_GL_NO_SHADER_CACHE`); shaders compile from source and the driver keeps its own
  cache. The build-ahead list (`recipes.bin`) is tied to it and goes off with it.
- (2026-12-21) p226's run: still stutters and long black screens without our cache, so the binaries'
  loading wasn't the cause; and each vertex program took 23-36 ms to compile at its first use
  (30 programs, 3.8 s) where the cache gives 0. p225's busy GL thread is explained by its changed
  shader sources: every shader compiled again (as at the first run of p218, p220, p223, p225).
- (2026-12-21) p227: the cache on again by default (`RECOMP_GL_NO_SHADER_CACHE=1` off, as before
  p226). Each frame over 50 ms is logged (`slow frame:`, at most 400): its draws and the game
  thread's time in the drawing path, the shaders compiled in it and their time, those loaded from
  the cache and their time (`rb_program_load_ticks`, new: loads weren't timed), and the rest (the
  game's own work: update, file reads, loading).
- (2026-12-21) Back to 6.5 on p227 (the slow-frame lines stay in the logs).
- (2026-12-21) p228, 6.5 (2): pipelines. `backend.h`: `RbPipeDesc` (the program and the state a
  pipeline fixes: depth test, mask and func; stencil test, func, masks and ops; blend on, factors and
  equation; the colour mask; culling and faces; the depth bias on) and `RbDynamic` (what's set at
  each bind: the stencil reference, the blend colour, the depth bias's factor and units);
  `rb_pipeline` (the handle for a description, made at its first use and kept) and
  `rb_bind_pipeline`. `rb_fixed` leaves the interface (the GL backend's own now). The GL backend
  keeps descriptions in a 16384-slot table and binds by sending the program if it differs (it now
  tracks the program in use, `s_gl_prog`; its own passes restore theirs) and the state through
  rb_fixed's diff. The renderer picks a draw's program without binding it (`P`), and apply_state
  binds program and state as one pipeline. The vertex layout joins the description in (3).
- (2026-12-21) p228's run (the cache folder emptied before it): right. Slow frames: 2321 ms at swap 4
  (start-up: no draws, no shaders), 301 ms at the title (43 shaders compiled, 238 ms), 75 ms in the
  menus (11, 56 ms), 154 ms loading the stage (20, 123 ms), 144 and 122 ms in the stage (no shaders,
  drawing 2-3 ms; near the sound library failing to open the missing `djv022` DJ files), 943 ms
  after the cutscene was skipped (2 draws). So the shader frames are a first run's compiling, gone
  with the cache filled; the long black screens are the game's own time. 6.5 (2) done.
- (2026-12-21) p229: the game thread's file and wait time in each slow frame (`  of the rest:` under
  `slow frame:`): files opened and their time (`CreateFileA`, already ours), reads and bytes and the
  time in them (`ReadFile`, `ReadFileEx`: MUSASHI's AsyncFile issues its loads with ReadFileEx and is
  called back in an alertable wait), sleeps and waits and their time (`Sleep`, `SleepEx`,
  `WaitForSingleObject(Ex)`: where an asynchronous load's time shows). `host/host_paths.cpp` gives
  those five in place of kernel32's (as the file functions), calling kernel32's own, and counts on
  the thread that presents frames.
- (2026-12-21) p230, 6.5 (3): vertex layouts are backend objects. `backend.h` gains `RbLayoutDesc`
  (per input: location, type `RB_VT_BGRA8/FLOAT/UNORM8/SHORT/CONST`, components, stream, offset; per
  stream: stride), `rb_layout(desc)` (a handle, made at first use and kept) and
  `rb_bind_vertex(layout, vbuf, offsets, ibuf, cval)`; `RbPipeDesc.layout`, so a Vulkan pipeline
  takes its vertex input from it. The renderer describes the draw's layout before `apply_state` (the
  stored-format streams of `render_map_native`, or the float copy: k FLOAT4s at i*16) and binds its
  streams once the vertices are in the ring. The GL backend does what the renderer did by hand: a
  vertex array object per layout with attribute binding (formats set once; moving the streams is one
  `glBindVertexBuffers`), one shared object with pointers where that is missing or past its limits
  (stride over 2048, offset over 2047), the bound object and index buffer tracked, constant inputs
  sent only when their value changes. Gone from the renderer: v171's 64-entry cache, the binding,
  pointer and float paths, `s_vao2`, `s_cur_vao`, its constant-value cache, `s_nat_ptr/stride/reset`,
  `RECOMP_GL_VAO_CACHE` and `RECOMP_GL_VAB` (render.c about 300 lines shorter). Next: (4) textures
  and samplers.
  p230's run: right; 6.13 us a draw and 4.5 GL calls a draw, as p228 (6.06, 4.5); no layout refused.
  Its slow frames of 848, 516 and 1147 ms are the pause menu holding the game (waits), not stutters.
- (2026-12-22) p231, 6.5 (4): textures and samplers are backend objects. A texture has its shape for
  life (`RbTexDesc`: format `RB_TF_BGRA8/BGRX8/DXT1/DXT3/DXT5`, 2D or cube, size, levels):
  `rb_tex_make`, `rb_tex_write` (a whole level), `rb_tex_mips`, `rb_tex_from_target`, `rb_tex_free`;
  the texture cache keeps an entry's texture while the shape is the same and makes another when it
  isn't (`tex_shape`). How it is read is apart from it: `rb_sampler(RbSamplerDesc)` (filters, mips,
  wrapping, anisotropy), and `rb_tex_bind(slot, texture, sampler)`, slots 0-3 2D and 4-7 cube. In
  OpenGL these are sampler objects, made on the GL thread at their first bind. A program's sampler
  units are set with its constant buffers (`rb_program_slots`, was `rb_cbuf_slots`).
  - Gone from the interface: the active unit, texture parameters, OpenGL's formats, the error
    checks round a DXT upload (the backend's now), `rb_attr_format/binding/vbufs` and the plain
    uniforms (nothing set one any more): 120 calls to 96. From the renderer: the parameters last
    set on each texture (`p_mag`, `p_min`, `p_ws`, `p_wt`, `p_aniso`, `p_maxlev`), `alloc`, `nlev`.
  - Found on the way: `glDeleteTextures` was not one of the calls the GL thread forwards, so an MSAA
    target made again in another size never gave its old image back. It goes through the thread now.
  - Checked before sending: the backend alone on Mesa's software OpenGL (layouts, constant inputs,
    filters, wrapping, mips, DXT1, cube, alpha as 1, copies from a target, textures freed and made
    again, samplers after an MSAA pass), with and without the GL thread and attribute binding.
  Next: (5) targets as passes, with explicit copies and readbacks.
  p231's run: no errors; 6.19 us a draw, 4.5 GL calls a draw, as p230. Slow frames of 100-485 ms with
  no draw time, files or waits of the game's: the frame is late in being shown ("482 ms at most").
  Not new: that figure is 120, 295-407, 238, 480 and 135 ms in p222, p223, p224, p225 and p228 (3 ms
  in p230). Where it goes is on the GL thread or in the driver, not known yet; with the stutters,
  set aside. (The 4.5-9.6 s ones are the pause menu.)
- (2026-12-22) p232, 6.5 (5): targets and passes. A target (`RbTargetDesc`: size, alpha, samples) and
  a depth buffer (`RbDepthDesc`: size, samples, float or not, what it starts at) have their shape for
  life: `rb_target_make/free`, `rb_depth_make/free`. Draws and clears go into the pass begun with
  `rb_pass(target, depth)`; `rb_clear` takes its rectangle. All else that touches a target's picture
  is a call of its own: `rb_target_write` (a picture in, scaled), `rb_target_read` (waited for),
  `rb_read_start/map/done` (not waited for), `rb_tex_from_target`, `rb_target_boost`,
  `rb_window_present(target, rowk)`. MSAA's resolve is the backend's: wherever a target is read, into
  a framebuffer each target has for it (it was one shared, its texture attached at every resolve,
  with two questions to the GL thread that waited).
  - Gone from the interface: framebuffer handles, what is bound for drawing, the viewport, the
    scissor's reading back, copies between framebuffers, anti-aliasing and the MSAA upscale (the
    backend's inside), `rb_read_pixel/depth`: 96 calls to 85. From the renderer: `s_resolve_fbo`,
    `surf_resolve`, `guest_res_fbo`, each surface's `fbo/tex/ms_tex/ds`, the boost effect's target,
    the pixel-pack buffer. An evicted surface's target is kept when the new one has its shape.
  - `glDeleteRenderbuffers` was another call the GL thread doesn't forward; depth buffers are given
    back through it now.
  - Checked before sending, as p231, now 158 checks: also targets written, read (scaled, and without
    waiting), cleared in part, depth buffers swapped and freed, the boost effect, targets made and
    freed over and over, presenting (with SMAA); MSAA on and off, GL thread on and off.
  Next: (6) the OpenGL-only calls left (buffers, fences, vertex arrays, draws by GL's numbers).
  p232's run: no errors in the log (graffiti select, anti-aliasing switched in play, both boost effects);
  6.37 us a draw; 1,079 calls waited for on the GL thread in the minute, where p230 and p231 had
  10-11 thousand (the resolve's questions). Late frames of 113-135 ms still there.
- (2026-12-22) p233, 6.5 (6), the last: no OpenGL left in the interface or the renderer. `render.c` no
  longer includes glad; `backend.h` is 62 calls (120 before p231). Buffers: `rb_buf_make(kind, size)`
  gives memory the CPU writes for the run, `rb_buf_written` says what was written (nothing to do
  where the memory is shared with the GPU, sent with glBufferSubData where not); fences are
  `rb_fence/rb_fence_wait/rb_fence_free`, `rb_wait_idle`; a draw is `rb_draw(count, first, base)`,
  triangles by 32-bit indices. The renderer's three rings (vertices, indices, constants) are made
  one way. The numbers the renderer names (compare functions, culling) are the Xbox GPU's, `RB_CMP_*`.
  - Gone with their last users: the CPU vertex path (its buffer, ring, vertex array and
    `RECOMP_GL_CPU_VERTEX`, which drew nothing), the float copy of a draw's inputs and `slots`, the
    vertex uniform limit (the constants are in buffers), errors asked for by the renderer (the
    backend checks its first eight draws).
  - Fixed: without persistently mapped buffers nothing was drawn (`render_map_native` wanted the
    mapped ring); `RECOMP_GL_PERSIST=0` and drivers without ARB_buffer_storage draw again.
  - Fixed: a program deleted while in use, its name given to the next one made, could have been taken
    for the one in use (the backend now forgets it).
  - Checked before sending, as p231 and p232: 187 checks in nine setups (MSAA, GL thread, mapped
    buffers and attribute binding on and off, SMAA).
  - Left: `VS_OLD`, the CPU path's vertex shader, still built at start-up (the recipes file has a
    number for it); nothing draws with it.
  **6.5 done**: the interface is Direct3D-shaped (pipelines, layouts, constant buffers, textures and
  samplers, targets and passes, buffers and fences). Next: 6.6, the new Vulkan backend under it.
  p233's run: no errors in the log; 5.86 us a draw, frames shown at most 3.9 ms late.
- (2026-12-24) **6.6, the Vulkan backend**, new, for `backend.h`; OpenGL stays the default. Steps: 1 the
  device and the window, 2 memory, targets, clears, readbacks, 3 shaders (GLSL to SPIR-V, kept on
  disk), 4 drawing (pipelines, layouts, constants, textures, samplers), 5 the rest of the picture
  (MSAA, copies into textures, FXAA/SMAA, the boost effect, our menus, wide menus' sides), 6
  pipelines ahead and in the background, a thread for recording, 7 the choice in the settings menu
  and the two compared.
- (2026-12-24) p234, 6.6 (1) and (2). `[video] renderer=vulkan` (or `RECOMP_RENDERER=vulkan`); where
  Vulkan can't be used the log says why and OpenGL is.
  - `render/vk_device.c`: Vulkan 1.3 (dynamic rendering, synchronization2, timeline semaphores), the
    device picked (`RECOMP_VK_DEVICE=n`), images in shared 64 MB blocks, buffers, command batches.
    Time is one counter the GPU moves on: a batch's number is the fence, and says when a buffer, a
    staging chunk or an object given back is free.
  - `render/vk_window.c`: the swapchain, made again when the window's size or v-sync changes; a frame
    is copied in, fitted, by the batch that made it. No frame more than one behind.
  - `render/backend_vk.c`: targets, depth buffers, passes, clears, writes, readbacks, buffers,
    fences. A pass begins with its first use; clears of everything before that become its start.
    Rows are kept in OpenGL's order (bottom-up) and turned over when shown. A target without alpha
    has one kept at 1. The calls still to come are answered with nothing: no drawing, no menus (the
    pause menu holds the game unseen).
  - `third_party/vulkan` (Khronos's headers, 1.3.290) and `third_party/volk` (loads vulkan-1.dll at run
    time, so the game starts without it); both MIT, in NOTICE.
  - `tools/backend_test/run.sh`: the interface's checks, the same for both backends, on Mesa's
    software drivers with Vulkan's validation layer (`RECOMP_VK_DEBUG=1`) and its synchronisation
    checks: 40 of 40 on each, the picture on the screen included, no validation errors. The
    synchronisation checks found two orderings missing (the readback buffer used again; the last
    barrier before a frame is shown), both put right.
  Next: 6.6 (3), shaders.
  p234's run: Vulkan up on the RX 6900 XT (1.4.315), the swapchain made again at each F11, nothing
  wrong in the log; black, as nothing is drawn yet.
- (2026-12-24) p235, 6.6 (3) and (4) together: the game drawn with Vulkan.
  - `render/vk_glsl.cpp`: the renderer's GLSL, the same text OpenGL gets, made into SPIR-V with glslang
    (`third_party/glslang`, 15.1.0, the parts needed; built by `build_port.sh` as ordinary C++). It
    gives what the text leaves out: a binding by name for each block and sampler, a location by name
    for what goes from vertex to fragment shader, and z moved from OpenGL's range to Vulkan's.
  - `render/vk_shader.c`: programs, their SPIR-V kept in `shader_cache/*.spv` (12 ms to make one here).
  - `render/vk_draw.c`: textures (a copy or a blit in the commands, levels made by blits), samplers,
    layouts (an input with one value for the draw is a stream of stride 0), pipelines, constants (one
    descriptor set, offsets per draw), the eight texture slots (a set kept for each combination),
    queries, draws. Depth, stencil, culling and the depth bias are dynamic state, so there is a
    Vulkan pipeline for a program, a layout, a blend setup and a depth format only.
  - As OpenGL draws it, where the GPU has the extension: a flat value is the triangle's last vertex's
    (VK_EXT_provoking_vertex), a cube's faces are filtered each on its own
    (VK_EXT_non_seamless_cube_map; found by the comparison below). The log says if one is missing.
  - `rb_tex_from_target` (step 5's copies into textures) is in too.
  - Checked: `tools/backend_test/draws.c`, 96 checks of the interface's drawing, the same on both
    backends; `renderer.c`, the whole renderer on made-up setups (combiners, stages, bump maps, cubes,
    vertex programs plain and exact, fixed function, fog, blending, stencil), 600 pictures, OpenGL's
    against Vulkan's: none differs but where a program makes infinities, which is each driver's own.
    No validation errors. The translator gives the same SPIR-V built for 32 bits.
  - Not yet: MSAA (1 sample), FXAA/SMAA, the boost effect, our menus and notes (the pause menu holds
    the game unseen), wide menus' sides: step 5. A pipeline is made at its first draw, on the game's
    thread, which can stutter: step 6.
  Next: 6.6 (5).
  p235's run: the game drawn on the RX 6900 XT, stages, menus and cutscenes; no errors in the log.
  Without its pipelines a draw takes 5.0 us (OpenGL 5.9). 128 pipelines took 16.1 s to make, 126 ms
  each and up to 238, at their first draws: most of the run's slow frames (3-4 s at a stage's start; the
  others are the pause menu and files). That is step 6's.
- (2026-12-24) p236, 6.6 (5): the rest of the picture.
  - Targets with samples: drawn into as such, their picture made (vkCmdResolveImage) only when it is
    wanted. `RbCaps.max_samples` is what the GPU has for colour and depth both.
  - `render/vk_post.c`: draws over a whole picture: into a target with samples, the boost effect,
    FXAA and SMAA, our menus into the window's image. Their uniforms are push constants.
  - `render/vk_window.c`: a wide menu's sides filled from its edge columns, the bars in the picture's
    own colour, our menus over the frame.
  - Shared by both backends now, moved out of OpenGL's: the shaders' text (`render/post_glsl.h`) and
    the anti-aliasing and v-sync settings (`render/present_options.c`, `[AA]` in the log).
  - Checked: `show.c`, the window's screen with each anti-aliasing, wide sides, menus and bars,
    OpenGL's against Vulkan's: 0 to 6 pixels of 432000 differ. The drawing checks (102) and the 600
    pictures again, with 1 sample and with 4. No validation errors.
  Next: 6.6 (6), pipelines made ahead and in the background.
  p236's run: reported fine (no log).
- (2026-12-24) p237, 6.6 (6): shaders and pipelines made before they are wanted. (The idea of a list
  that comes with the program and a first start that makes all of it is Jet2's, seen in its v0.10.3;
  nothing of its code or its list is used.)
  - `render/setups.c`: what the game is known to draw with, a setup each: the vertex program or fixed
    function variant, the combiners, the vertices' layout, the blending. Read from `setup_list.h`, which
    comes with the program (empty still: it is made from play), and `shader_cache/setups.bin`, where
    each new one is written as it is drawn. A vertex program is named by a hash; the program itself is
    the game's, taken when the game creates it. It replaces recipes.bin and its code, for both
    backends. `tools/setup_list.py <setups.bin>...` adds files to the list.
  - At the first frame in the window every known setup's program is made and its pipeline asked for
    (`rb_pipeline_ahead`), the game held with "Building Shaders" until they are there.
  - `render/vk_pipeline.c`: up to six threads of low priority make the pipelines, and the SPIR-V before
    them. A draw whose pipeline isn't there is drawn with the general combiner shader, the same picture
    slower, while its own is made; if that one isn't there either, it waits. The general ones are made
    too, last and one at a time. What the driver made is kept in `shader_cache/pipelines.vk`.
  - `rb_program_build` takes the program that stands in; `rb_program_build_async`, `_ready`, `_slots` and
    the shader cache's two calls are gone from `backend.h`, and the renderer's own waiting lists with
    them. `VS_OLD` is gone too.
  - Checked: the 600 pictures with an empty list, then again with what that run wrote down: the same,
    571 pipelines made ahead and no draw waited for (462 in the first run, 28 s). 105 drawing checks on
    both backends. The threads under ThreadSanitizer: one report, of a pipeline read after its state
    says it is there, which is the order meant.
  Next: the list from play; then whether recording on a thread of its own is worth it, and 6.6 (7).
  p237's run, a first one with nothing known (title, menus, stage 4, a cutscene): no errors; 128
  pipelines waited for, 7.5 s, 58 ms each (126 in p235: the driver's work on one now serves the next);
  without them 4.6 us a draw. No draw had a stand-in: those are made only after a known setup's.
- (2026-12-24) p238: the list that comes with the program begun with that run's setups: 136 (30 vertex
  programs, 31 combiner setups, 37 layouts), 13 KB. A draw that had to wait now has its stand-in made
  after it, so that the next combiner setup with the same vertices and blending needn't: in the
  600-picture check with an empty list, 348 draws wait where 462 did.
  p238's run: 120 of the 136 made before the start in 0.03 s (the driver's work kept, 2.2 MB), the rest
  when the game created their vertex programs; 9 draws waited, 0.6 s in all, where 128 did, all for
  setups not in the list; 14 draws had a stand-in. 5.4 us a draw, those waits included.
- (2026-12-24) p239, 6.6 (7), the choice: Renderer (OpenGL, Vulkan) in the settings menu's Video tab,
  from the next start. The list has 144 setups. Of the 8 new, 4 are known shaders and layouts with
  another blending: the log now says whether the GPU can set blending and layouts per draw, which
  would need fewer pipelines.
  - Recording on a thread of its own: left out. A frame of 1000 draws takes about 5 ms of the game's
    thread, out of 16.7.
  Next: the list from more of the game; the two renderers compared, then which is the default.
- (2026-12-24) p240, a debug menu with a collision view. `[debug] menu=1` in `jsrf_port.ini` (added
  as 0, changed by hand; RECOMP_DEBUG_MENU=1) gives the pause menu a Debug page, whose one row turns
  the collision view on and off (off at each start).
  - The view: the stage's models are left out (`StageBin::DrawStatic` after the backdrop,
    `CStage::DrawListDefault`'s other passes) and the triangles the game collides with are drawn in
    their place, each under tiles of its kind of surface: the mod tool's name on the mod tool's
    colour (`host/collision_view.c`). Flags that aren't exactly one kind are "Other", as there.
  - `jet2/src/JSRF/Stage/PortCollisionView.cpp` reads the collision manager's list as `RunQueries`
    does, anew each frame: nothing is kept of a stage. Tiles of 32 units on the world's grid (a
    character is about 18 high), over floors by x and z, upright on what is steeper, turned to read
    from the camera's side; both sides drawn, unlit, a little darker by the way they face.
  - The backdrop, objects, characters and graffiti keep their look; the objects' own collision
    (moving things) isn't drawn.
  p240's run: the view went on and off, no errors, but drew a tangle of triangles around the camera.
- (2026-12-24) p241, the collision view: a stage's collision vertices lie 16 bytes apart (the
  step `RunQueries` gives the transform, and the mod tool's), and p240 read them 12 apart, so all but
  a model's first were wrong.
  p241's run: the view is right; type 2, found on roofs and the flat of half-pipes, acts as floor.
- (2026-12-24) p242, the collision view: Unknown (2) is named Floor (2), its own colour kept. The game's
  code agrees: each surface mask it uses (the player's ground 0x3293, the camera's 0x33B7, the
  actors' floors 0x41B) has 1 and 2 together, and `PickContact` tests them as one. Type 8 is in the
  actors' and objects' masks but not in the player's ground or the camera's: a floor for them only,
  by the code; not yet seen in a stage.
- (2026-12-24) p243, the Debug page has a second row, Rails: a line along every grind path, over the
  stage as it is or over the collision view (`PortDrawRails`, after phase 0 of `CStage`).
  - The mod tool's colours by type: 0 amber, 1 red (500 points), 0x10000 blue, 0x10001 purple,
    0x20000 pink, 0x20001 cyan, any other grey. The tool hands its colours out to the types a stage
    has; here a type keeps its own on every stage.
  - A strip facing the camera, the same width on the screen near or far, drawn 3% nearer than it is
    (the tool's slack), hidden behind what is in front of it. Each path once, though the game lists
    it in every square of its grid it passes. Moving objects' rails too, where they are now.
- (2026-12-24) p244, the rails by what their flags mean, read from the game's code; they are parts, not
  a list of types. The top half is the material, which only picks the grinding sound (`PlayMoveLoop`):
  0 metal (amber), 1 concrete (blue), 2 cable (pink), as heard in the game; any other grey.
  - Bit 0, 500 points instead of 10 (`IncrementGrindScore`): twice as wide, with a white middle.
  - Bit 1, a half-pipe's edge, from which the player can drop back in (`LandOnGrindSurface`; bit 2
    is the side the pipe is on): dashes of 8 units, light and dark.
  p244's run: a dashed metal rail that is a plain railing, no half-pipe near it.
  - Bit 1 is the half-pipe edge's flag, but having it doesn't make a rail one: such railings act as
    any other in the game, so there it is a leftover (no new build: the drawing is right). What reads
    it: above a half-pipe, the edge followed below (`FindWall`); grinding, the drop, if a half-pipe
    surface is within 5 units; and skating, a catch from behind (`FindRails`' mask 0x3B), which only
    matters where the rail's normal leans to a side: with one straight up, on flat ground, the test
    passes from both sides without the flag.
  p244's run on the Steam Deck (Vulkan, scale 2, SMAA ultra): 99th Street's 2271-2581 draws took
  12-13 ms of the 16.7 to prepare (6.1-8.7 us a draw, 5.4 on the PC), all on the main thread. One
  core was seen at 100% there; in two more Vulkan runs it wasn't, in two OpenGL runs it was, so the
  steady work alone doesn't explain it.
- (2026-12-25) p245, each thread's processor time in the log (`host/thread_load.cpp`): once a minute
  the threads over 2% of a core, and any over 85% for ten seconds at once, with where it was in 200
  looks (a waiting loop is one or two places, work is many). Nothing else changed. Suspects read in
  the code: ADX's safe thread (`adxm_safe_proc`, a loop that runs while its lock is held), and the
  yields of the last 2 ms in `pace` and `VBlankThread`. To decide with it as well: whether Vulkan's
  recording gets its own thread, for the Deck.
- (2026-12-25) p246, named logs, as the recomp's: `[debug] named_logs=1`, or the Debug page's third
  row (kept in the ini). The log is moved, with what it holds, to a name with the renderer and when
  the game started (`jsrf_port_vk_2026-12-25_12-18-00.log`), so no run replaces another's
  (`host/port_log.cpp`). Turned on in the menu it takes this run's log too; off, from the next start.
  p246's run on Android (GameNative: Wine on an emulated x86): the first write into the Xbox's memory
  faulted (in the first allocation's clearing, exe+3f80e0, "reading 80010000", for a store). Wine
  finds the first write to MEM_WRITE_WATCH memory by its fault, and this one came as a read. The
  folder had no default.xbe either.
- (2026-12-25) p247: the tracking is tried at start-up, on one page, with the fault caught, and goes
  off where it doesn't work (`WatchWorks`, xbox_kernel.cpp): every texture is hashed at its first
  use in a frame, as with RECOMP_WRITEWATCH=0. Without the game's files a message says so and the
  port ends; it went on, to fail later. The settings line in the log names the renderer.
  p247's run on Android: the try passed (a plain store), so the tracking stayed on; what faulted in
  p246 was an SSE store. The folder (A:, the phone's Documents/jsrf) shows no default.xbe.
- (2026-12-25) p248: the try writes one page in each 64 KB with both kinds of store, and again without
  tracking if that fails, each failure logged with its place. When the game's files are missing the
  log lists the folder as the program sees it.
- (2026-12-26) p249, the Debug page's Information and Zones. The drawing the views share moved out of
  PortCollisionView.cpp into `PortDebugDraw.cpp/.hpp`.
  - Information (`[debug] info`, kept in the ini): `host/info_view.cpp` writes the legend box (photo
    mode's, which comes first): build and renderer, frame rate and longest frame of each half second,
    draws, shaders made since the stage was, stage and mission; and from `PortInfoUpdate` (JSRF/
    Player/PortInfo.cpp) the first player's place, speed (the move of the frame), heading, state,
    surface or rail, the zones it is in and the gates it crossed (kept 3 s). Not in photos.
  - Zones (off at each start; Warps, Triggers, Cameras, All): `PortZones.cpp` reads the managers' lists
    as they are, so a zone shows only while the mission has it. Gates of four corners: portals,
    teleporters, death warps, trigger lines (`CMD_CREATEPLANEREGION`, listened for by missions).
    Volumes of six planes, their faces cut from the planes: exit names, trigger areas, the step of a
    challenge the first player is on, talk, camera areas. Drawn see-through with their edges at the
    start of PlayerCamera's phase 0x14: the scene done, the 2D not begun, the depth still there.
  - Not drawn: touch triggers (spheres), races' sections, pickups. Not yet seen in the game.
  p249's run: a crash as the first stage started, with Information on (`PortGatesCrossed`).
- (2026-12-26) p250: a trigger line or area starts with no hits. The managers' tests run at the start of
  a frame's update, before the mission makes its regions, so a new one's hits (`AddPlaneRegion`,
  `AddBoxRegion` leave them unset) were the memory's own until the next frame, and the information
  box reads them in between. A challenge's last step (kind 9, its end) is no longer taken for one.
  p250's runs on the Steam Deck (99th Street, scale 2, SMAA ultra, two of each), the main thread over
  the 10 s windows that reported it: Vulkan 97-98% of a core with objects at 2x and the pop-in fix
  (58.9-60.1 frames a second), 88-89% at 1x without; OpenGL 91% and under 85%, with its own thread up
  to 89%, over half of it waiting. No crash in play. Two of the eight logged a fault after quitting, at
  the same place in a library outside the exe: cause not known.
  - The core at 100%: ADX's safe thread, in one run of the eight, 98% of a core for two windows, all
    200 looks in `adxm_safe_proc`'s loop.
  - The main thread: 10-20% of the looks in `memcmp`, 5-11% in `memcpy`: Zig's own, a byte at a time.
  - 15-20% at Vulkan's calls through Wine (the driver's work included).
- (2026-12-26) p251, those two.
  - `host/memory.c`: memcpy (as memmove, as VC7's was), memmove, memset and memcmp, 16 bytes at a
    time, for the whole program. Checked by `tools/memory_test/run.sh` against byte loops (every size
    to 300 with overlaps, and up to the last readable byte): 55,093 checks, none wrong; 256 bytes
    compared in 10 ns, 200 before.
  - The safe thread is never run: it only counts, nothing reads the count, and one CPU's threads were
    all it held back. Why it was sometimes left running wasn't found; nothing resumes it now.
  p251's runs on the Steam Deck (as p250's, one of each, over a minute in the stage; the minute's
  line has the title and loading in it), in % of a core:
  - Vulkan: main 71 at 2x with the pop-in fix, 62 at 1x without. OpenGL: main 67 and its thread 60
    (36 of it work), main 57 and its thread 48. About 127 and 105 for the two threads of OpenGL,
    against 71 and 62. All four hold 60.
  - In the stage at 2x Vulkan's main thread is at 91-92 (97-98 in p250), and 9-10% of the looks are now
    `pace`'s yields, where p250's had no time left over: about 82 of work. At 1x no window reached 85.
  - Always there: `VBlankThread` 10, and `pace`'s last 2 ms, both waiting by yielding.
  - OpenGL still has a 61-77 ms frame as the stage starts, Vulkan none. Vulkan waited 203 ms once, for
    a setup not in the list yet (graffiti menu). No thread left spinning, no fault on quitting.
- (2026-12-26) p252, Vulkan the default; less processor time spent waiting and looking up.
  - `[video] renderer` is vulkan where the file doesn't say (a file that says opengl keeps it: earlier
    builds wrote that in). Where Vulkan can't be used it is OpenGL, and the log's name and the
    information box now say so.
  - `host/wait.c`: the frame pacing and the vertical blank sleep on a high-resolution timer and yield
    only as long as its sleeps are seen to end late (0.1-2 ms, measured at each), not always the last
    2 ms. The minute's report says how it goes (`frame waits:`).
  - `render/keyhash.h`: layouts, pipelines and texture sets are hashed a word at a time, not a byte, on
    both backends; Vulkan's layout is first compared with the last draw's. Its two descriptor sets are
    bound in one call when both change.
  - Checked: the drawing checks, the window's and the 600 pictures on both backends, no validation errors.
  - p252's run (RX 6900 XT, an hour, 13 missions cleared): 60 frames a second, the main thread at 5-28% of a core,
    `frame waits` 0.6-1 ms ahead and mostly under 1 ms late. No fault. 42 hitches in drawing; draws
    waited 70 times for a pipeline not in the list yet, 8.6 s in all. 331 new setups in that run.
- (2026-12-26) p253, 538 setups in the list (144 before): 394 from that run's setups.bin. 292 different
  shader pairs; no new code. The first start with an empty shader cache has more to make.
- (2026-12-26) p254, no buzz all over Chuo Street: the electric signs' loop (bank 0x34, sound 0x23) is
  not started (`CVoiceQueue::Exec0Default`), as in the recomp since v203e; the port never had that.
  The game tests a sound's distance (ten times its range) only when it starts or moves, and
  DirectSound's fade stops at its quietest level, so one started in reach of the spawn never ends.
- (2026-12-26) p255, the long arm's rail (Chuo Street's Golden Rhinos, `CTrailWalker`): the player
  ground on it upside down, flipping at first. Its constructor fills the 300 points by a `memcpy` over
  itself, 24 bytes on, which only fills when copied forwards in small steps. p251's `memcpy` is a
  `memmove`: 298 of the 300 kept what was in the scratch pad as their "up" (only their places are
  written later), and the player's roll comes from it. Now a loop. The only such copy found in `jet2/src`.
  Not the Pentium III's estimates (p108): the roll is made from that "up", not from a rounded value.
- (2026-12-26) p256, mission select: 0816 (Chuo Street, the Golden Rhinos) starts the other way round.
  It is entered in place, so it starts at the spawn its clear puts the player at (14), which faces away
  from the challenge. `kTurned` (`PortMissionSelect.cpp`) turns a mission's start spot half a turn;
  only in a game started from the mission select, the story is as it was.
- (2026-12-26) p257, the information box's mission number: 1616 for 0816. The game's mission is at times
  the whole number (the mission select starts them so), and the box added the chapter to it. One rule
  now for the box and the mission select (`port_mission_id`, `port_mission.h`).
  p254-p257 tested in 0816: the buzz, the arm, the start and the number are all right.
- (2026-12-26) p258, the pop-in fix on Chuo Street (stage 1) and the Future Site of Rokkaku Expo Stadium
  (11) too, as on the other three: only the list of stages changed (`kWidened`, `draw_distance.cpp`).
  To look for: pieces that don't belong in the view (the recomp left one map, EE7A, out of the fix;
  which stage that is wasn't written down), and Chuo Street's buildings behind glass (p212).
- (2026-12-26) p259, the pause menu at the title: Back opens it there too, with Resume Game, Settings,
  Debug (when on) and Quit; no Photo Mode. The game is held as in a stage. The quit window has Quit to
  Title blocked there already (it asks for a running stage).
  p259's run: at the Future Site the lamps' glow goes off as the player comes nearer.
- (2026-12-26) p260 (taken out in p261) widened the regions for phases 17 and 18 too, taken for the
  lamps' glows. They are the stage's shadow volumes (`drawMany`'s stencil passes). No change seen.
- (2026-12-26) p261, the same lamps. All of them go on and off together, on only in a few places. In
  `Stg32_.bin` the stadium's middle is regions 0-3, which hold no map piece and are listed only by
  themselves, 6 and 23; the regions' light settings are the same where one can skate. The camera of the
  lit screenshot is in 23, the dark one's at its border with 4. So the light is an object placed in the
  middle, hidden by `CStageRegions::IsRegionMarked` elsewhere; with the pop-in fix on, objects in those
  four are drawn from everywhere (`port_stage_object_region`). The log says when one is.
  p261's run: the lamps stay lit.
  p258 and p259 tested: Chuo Street's buildings no longer pop in; the menu works at the title. The Future
  Site was put in `kWidened` for its lamps, not for buildings popping in: p261 is what fixed them.
- (2026-12-26) p262, the Future Site out of the pop-in fix again: no buildings popped in there. Its lamps
  stay lit with the setting on or off (`port_stage_object_region` no longer asks for it).
  p262 tested: the lamps stay lit with the setting on and off.
  p261's run on the Steam Deck (Vulkan, 99th Street, 2x, the pop-in fix): 59.4-60.0 frames a second in
  the stage, the main thread at 86-91% of a core, now without the 9-10 of yielding p251 had in its
  91-92. 4.12 us a draw over the stage's minute, 2,600 draws a frame. 7.5 s for the list's shaders at the
  start. Suspected: the processor, no longer kept at 100%, is clocked in between and the same work takes
  longer. The log can't show it.
- (2026-12-26) p263, to find out: every ten seconds a `frames:` line (the main thread's work a frame, how
  many were late, how the wait is spent) with the clock of its processor and the governor, read from
  Linux's cpufreq files through Wine; work and clock in the information box. The Debug page's Frame Wait
  (Asleep / Busy) switches the frame's wait to yielding all of it, not kept: the same view with both
  shows whether being busy raises the clock. The reading through Wine is not tried yet.
  p263's run on the Deck, the same spot of 99th Street, 10 s a line: asleep 15.4-15.7 ms of work a
  frame, 173 to 322 of about 610 late, the clock 2.7-3.1 GHz on average and moving between 1.4 and
  3.5; busy 13.7-14.0 ms, 0 to 2 late, 3.3-3.5 GHz. The clock is the cause, then, and p252's sleeping
  is what let it fall.
- (2026-12-26) p264, the frame's wait chosen by its load (`choose_wait`, `d3d_present.c`): yielded, to
  keep the processor busy and its clock up, once the work passes 13 ms a frame (smoothed over half a
  second), slept again below 9.5. Tried on a model of p263's figures: one change at most in two minutes
  at any load. The Debug page's Frame Wait is Auto, Asleep or Busy. Still only 3 ms to spare in 99th
  Street at the full clock: next, the draws recorded on a thread of their own.
  On the Deck a heavy area still drops frames for a few seconds, until the clock is up.
- (2026-12-26) p265, Vulkan's commands on a thread of their own (`render/vk_record.c`). The game's thread
  still decides everything (the setups, the pipelines, the memory and the texture sets) and writes each
  command as a small record in a ring of 4 MB; the "vulkan" thread reads them and makes the Vulkan
  calls, and it alone submits and presents. `vkrCmd*` stand for `vkCmd*`; the rest of the backend is as
  it was. `[video] render_thread=0` has the game's thread read the same records: one way through the
  code, to compare on the same build.
  - The swapchain is touched only after the last present is done (`vkr_presented`): a present's
    "out of date" is seen in the same frame as before. But for a full ring, that is the one place where
    the game's thread can stand behind the other; the `Vulkan:` line counts it.
  - Checked: `tools/backend_test/run.sh` both ways (600 setups, 0 differ from OpenGL, the two ways' 600
    pictures the same byte for byte, no validation message). `tools/record_test/run.sh`: 20 million random
    commands against a stand-in for Vulkan, each whole, once and in order, with a quick reader and a
    slow one, and no race found by the thread sanitizer.
  - Not known until it runs on the Deck: the work a frame it saves (the aim is 9-10 ms in 99th Street
    from 13.7), and with that whether p264's busy wait is still needed.
  p265's run on the Deck, 99th Street, 2x, about 2,650 draws a frame, no errors: 11.0-11.5 ms of work a
  frame at 3.35-3.45 GHz (p263: 13.7-14.0), a fifth less; the renderer's part of a draw 2.45 -> 2.00 us
  though the clock was lower. The "vulkan" thread takes 11-18% of a core; the main one waited for it
  2 to 5 times a minute.
  - The clock now stays lower while the wait sleeps (2.0-2.5 GHz, was 2.7-3.1): 15.0-16.0 ms a frame and
    more than half of them late in the heavy spot. The busy wait is still needed.
  - It doesn't shorten the climb: after a pause the main thread has no wait left at all, and the clock
    still takes about 5 s to rise from 2 GHz (17.2 ms a frame until then, all late). Only less work
    does: some 15% less, and the spot is on time at 2 GHz.
  - `LIGHT` (9.5) is too high now: 9.5 ms at 3.45 GHz are 16.4 at 2. Below about 7.5 it is safe to sleep.
  - One stretch of 10 s had 35% of the main thread's looks in one place of winevulkan.dll, likely
    `vkAcquireNextImageKHR` waiting for an image; that wait is not measured yet, and counts as work.
  - Of the samples of its own code, copies and compares of memory (`host/memory.c`) are the largest
    share, then the clock read for the `draw time:` line.
- (2026-12-26) p266, to see where the main thread's time goes (`host/profile.cpp`, the Debug page's
  Profile): about 450 looks a second at it, each with its callers, and what each frame cost, in
  `jsrf_profile_<when>.bin`; `tools/profile.py` reads it with the build's .pdb: by part, by function,
  callers, a tree, for the late frames or a range of clocks alone. The program is built with frame
  pointers, so the callers are certain but for some very short functions, whose caller is missed.
  - `frames:` also has the GPU's time a frame (two timestamps a batch) and the wait for one of the
    window's pictures: whether the stretch in p265's log was the GPU.
  - Checked: the renderer's checks as before; the profile's own code with stand-ins for Windows' calls,
    on a program whose shares are known (75 and 25%: read as 75.5 and 24.5). Not tried under Wine.
  p266's run (99th Street, 2,390 draws a frame, 4,128 frames, no `profile: off`: the file is whole all
  the same). Of 11.8 ms a frame:
  - **2.1 ms are clock reads**, for the `draw time:` line: 5 `QueryPerformanceCounter` a draw
    (`d3dn_ticks`, 139 ns each under Proton: 1.7 ms) and the renderer's `TM_NOW` (0.35). In the slow
    start (2 GHz) 3.3 of 18.4 ms: without them it fits a frame.
  - 2.2 ms copy, compare or clear memory; whose they are isn't known, see below. 1.35 of it copies.
  - Our Direct3D's draws 2.1, its calls 0.7, the renderer 1.8, the Vulkan backend 1.0; the game with
    MUSASHI 1.7.
  - The GPU takes 5.7 ms: it isn't the limit. The wait for a picture is 0.1 ms, but 9.5 in one stretch
    of 10 s with the GPU at 4.1: the compositor held the pictures. It counts as work and so sets off the
    busy wait for nothing.
  - No callers: Ebp isn't in what Proton gives for CONTEXT_CONTROL. To mend for the next profile.
- (2026-12-27) p267, from that profile:
  - The draws of one frame in 61 are timed, not of each (`d3dn_timed`); `draw time:` says how many, and
    a `slow frame:` line has its drawing only when that frame was timed. The renderer's own timers are
    gone: nothing read them. Expected on the Deck: 9.4 ms a frame at 3.46 GHz, 15.1 at 2.
  - The wait for a picture isn't work any more (`count_work`), and `LIGHT` is 7.5.
  - The profile asks for CONTEXT_INTEGER too, as the freeze watchdog does, whose callers are right on
    the Deck.
  - Checked: the renderer's checks, 600 pictures the same byte for byte as before.
  p267's run (99th Street, 2x, 2,640 draws a frame): 8.9 ms a frame at 3.48 GHz (p263 13.7, p265 11.0),
  and no frame late after the pause menu, where p265 had 288 to 330 of them. With the profile on, some
  8% dearer: 14.4 ms a frame through the 4 s at 2.1 GHz, 3 late of 3,867. The callers are whole now.
  - Drawing is 9.3 ms of the 10.0, the game's own update 0.3. The stage alone is 5.9.
  - 1.0 ms copies the vertices of every draw to the GPU's ring (`render_map_native`), the stage's too,
    which never change. The rest of memmove is 0.4, spread out; memcmp 0.5 and memset 0.3 too.
  - Next: vertices that stay the same (the written pages tell, as for textures) kept on the GPU, so
    they are copied once. With that the busy wait may go: at 2.1 GHz about 12 ms would be left.
- (2026-12-27) p268, vertices that don't change kept on the GPU (`host/d3d_kept.c`, `render/kept.c`;
  `[video] keep_vertices=0` copies every draw's as before). A draw whose vertices nobody wrote for 30
  frames has them and its finished triangle list put in buffers of their own (32 and 16 MB), and from
  then on only binds them: no copy, no list made.
  - What tells a change: the indices are on the game's heap, which isn't watched, so they are compared
    at every draw; the vertices by the record of written pages, and a lock of a vertex buffer now counts
    as a write of all of it at once (`port_vertices_locked`), so one filled twice in a frame is right
    both times. A change makes the draw copy again, and wait four times as long before it is kept.
  - The record is now asked for at a frame's first draw, not at the swap before the game's update: what
    the update writes without a lock is seen in the same frame, for textures too.
  - One kept range a frame is hashed again: "[GW] missed a write: ... vertices" in the log if it changed
    unseen. The line `kept on the GPU:` has the counts.
  - Checked: `tools/kept_test/run.sh`, the real files under a made-up game that locks, rewrites, frees
    and reuses its buffers: 1.87 million draws, 1.38 from what was kept, none wrong (19 with the lock's
    notice taken out, so the test sees such faults). The renderer's 600 pictures drawn from kept
    vertices, Vulkan and OpenGL: the same.
  - Not known until it runs: how much it saves. The copies and lists were some 1.8 of the 10 ms.
  p268's run on the Deck (99th Street, then other stages; nothing seen out of place): 97 to 99% of the
  draws made from what is kept, no write missed, 18 to 25 MB. In the heavy spot 11.0 ms a frame at
  2.07 GHz with the wait asleep and nothing dropped (p265: 15 to 16, more than half late); with the
  profile on 12.7 there and 8.2 at the full clock (p267: 9.7). What is left is spread: the largest single
  things are memcmp (0.9 at the mean of 2.6 GHz), memmove and memset (0.4 each).
- (2026-12-27) p269, two of the frame's waits (`host/d3d_present.c`):
  - The busy wait only where it is needed: `HEAVY` 14.5 and `LIGHT` 8.5 (13 and 7.5), so that 99th Street
    sleeps at 2 GHz and goes back to it.
  - A full line of pictures runs out again (`line_full`). For 40 to 70 s at a time in the logs of p266
    and p268 every frame waited for a picture, work and wait 16.7 ms together, until a load or the pause
    menu: a stall of the screen's side fills the line and nothing empties it. (A simulation gives the
    log's 11.0 and 5.7 ms after a stall of 80 ms, and not after a hitch of the game's own.) Two frames
    are left out when frames keep waiting, more rarely each time where it doesn't help; not with v-sync.
    `frames:` counts them. What fills it on the Deck is inferred, not seen.
  p269's runs. The Deck, 8 minutes over stages 9, 13, 12, 22, 4, 5, 8 and 6: no frame late but at loads and
  stage changes, all of it asleep at 2.0 to 2.3 GHz; the line of pictures filled twice and ran out
  each time after two frames left out (0.1 ms of waiting after it). The PC: resizing, full screen, photo
  mode and quitting on the second thread, no error.
- (2026-12-27) p270: one wait ended more than 20 ms late gave the high-resolution timer up for good
  (`host/wait.c`); on the Deck that came in the second minute, and from then on the vertical blank's
  thread took 11% of a core and each frame's wait yielded 2 ms. Now it takes three in a row.
- (2026-12-27) p271: the information box as in p259, without the work a frame and the clock (p263). The
  log's `frames:` line has both.
- (2026-12-27) p272: the Debug page is for modding the game: Information, Collision View, Rails, Zones.
  Named Logs is the ini's alone (`[debug] named_logs`); Frame Wait is gone (its automatic way stays); the
  profile is taken with `[debug] profile=1`, a line to add by hand, from each Resume until the menu opens
  again.
- (2026-12-27) p273, Save Spot and Jump Back on the Debug page (`host/spot.cpp`, `Player/PortSpot.cpp`):
  a place and facing kept for each stage, in the ini's `[spots]`. The player is put there as the game's
  teleporters and its respawn do it: the start of the per-player block set, then `CPlayer::ResetAtStart`,
  which stops it, puts the camera behind it and sets the place before to the new one, so no gate between
  counts as crossed. The start state runs the skating's own code: a spot kept in the air falls from there.
  - Only while the player has control; asked for during a respawn it waits for its end (5 s at most). In a
    race the place along its path is put back too, in the same mission only.
  - Checked: the host's side on its own (save, read back, jump, wait, another stage, the title). In the
    game not yet.
- (2026-12-27) p274, 572 setups in the list (538 before): 5 from the PC's setups.bin, 29 from the Deck's.
- (2026-12-27) Closed, tested as fixed: the graffiti lock-on with the camera turned, the crash in
  Professor K's cut scene, the lens flare and the invisible player. Still open: people behind glass,
  OpenGL's late frames, a native Linux version, the README.

- (2026-12-27) p275, a player's part drawn with a stage's texture (Clutch's ear with a Poison Jam graffiti):
  the cause not proven yet, the log tells more. The game knows a texture by the id in its file alone, and
  an id loaded already is taken to be the same texture, whatever the new file holds
  (`CTextureSlots::ParseTexture`): two textures with one id, loaded together, both show the first. Ids do
  repeat in the game's files: 0x25E89327 is one texture in stg30_05.dat and another in Stg10_04.dat (never
  loaded together). The other way to the same picture: with all 500 slots taken a texture is never set,
  and the part is drawn with the one before it. The log now names both, with the files
  (`Core/PortTextureIds.cpp`; "textures: id ..." and "textures: no slot left ..."). Nothing else changed.

- (2026-12-27) p276, Clutch's right ear drawn with a graffiti: fixed; a slip of the original game (the same in
  the executables here). Not an id clash and not the slots (p275's guesses; its log lines stay, they are useful).
  - Clutch.dat: the resting face alone (model 1) has the ear's 4 triangles as a part with material 0xFFFFFF,
    "drawn plainly"; the other faces have 0x144400 or no such part. Hence right when blinking or in tricks.
  - For a plain part `CLayeredProgress_MAYBE::DrawPartsByMaterial` takes pixel shader 5, its sibling class's
    (`CWeightedProgress_MAYBE`), which lays texture 2 (key 0x102, a sheet of graffiti) over the part by the
    second vertex colour. This class's vertex shaders write none, so it is the default, (0, 0, 0, 1): the
    graffiti in full. Its other parts without a stage 1 texture take shader 1, by a constant, 0 as a rule.
  - The port takes 1 there too (`#ifdef JSRF_PORT`). Both programs run through `combiner_eval`: 5 gives the
    graffiti's colour, 1 the skin's.

- (2026-12-27) p277, Clutch's ear shaded: with the graffiti gone (p276, seen in the game) the ear was one flat
  colour, as material 0xFFFFFF is drawn without a light. The same 4 triangles, vertex for vertex, have the
  face's material (0x14C400) in the blinking faces 2 and 3: the resting face's is an exporter's default, a
  slip in Clutch.dat. Put right as the file is read (`Files/PortModelFixes.cpp`), the file left alone; a
  modded file is touched only if it has the same slip. Run on the real file for all 24 characters: one word
  changes, Clutch's model 1. Seen in the game: right.

- (2026-12-27) p278, the keyboard works: it never had. Its read asked whether GetForegroundWindow() is
  GetActiveWindow(), which knows only the calling thread's windows, and the window is another thread's: always
  NULL. Now the keys are the ones the window itself has seen (`window_KeyDown`, none without the focus). The
  keyboard is on port 1 with a controller there too (it was left out then): buttons together, a stick the keys
  push is theirs; two directions at once push no further than one. An empty port asks XInput once a second for
  every read. The read checked on its own, with and without a pad; in the game not yet. The keys: README.

- (2026-12-27) p279, the first native Linux program (`TARGET=linux build_port.sh`: `jsrf_port`, 32-bit), from the
  same tree as Windows' build.
  - What the host asks of the system is in `os/os.h`, with one side in `os/win` and one in `os/linux`. The files
    that are Windows' alone moved to `os/win`; the ini file, the controllers, the Xbox's RAM, the threads'
    report and the small calls were taken out of the shared ones. Windows' build does what it did.
  - Run here with an XBE and two fonts, on Mesa's software Vulkan: start-up, sound, the music library's
    threads, the window, the shaders made at the start, then the game's own loop at 50 frames a second and
    more, until it asks for `Progress.dat`, which isn't here. Not yet run with the disc's files.

- (2026-12-27) p280, Linux: SDL shipped beside the program. On the Deck p279 didn't start: SteamOS has no 32-bit
  libSDL2-2.0.so.0. The one shipped (2.32.10, from PyPI's pysdl2-dll, zlib licence) needs the C library alone and
  loads X11, sound and Vulkan as it finds them; the program looks in its own folder ($ORIGIN). Clutch's ear
  "still bugged on Linux" was an old jsrf_port.exe started by the Steam shortcut: the game's own loader, run
  on his file in the Linux program, puts the ear right.

- (2026-12-27) p281, for finding a fault: the first run on the Deck (p280) starts, with Vulkan, sound and the
  shaders right, then stays black: after the logo's textures one of the twelve files loaded behind the logos
  isn't read within 15 s ("disc problem"). The same folder loads with the Windows build. Not seen here with a
  disc of empty files of the real names and sizes, which gets to the first mission's. The log now
  tells the file type and name waited for, a disc file that doesn't open (with how far its path was found and
  what is in that folder, on Linux), and a read or its memory failing.

- (2026-12-27) p282, Linux: the black screen on the Deck, and the close button.
  - p281's log: the first stage's models were asked for as "00.dat". The stage loader adds the number with
    `wsprintf(path, "%s%02d.dat", path, n)`; the C library's vsnprintf empties the buffer before it reads it,
    Win32's doesn't. wvsprintfA makes the text apart and copies it, and returns what it wrote (1023 at most).
    No other call in the game has its output among its arguments; memcpy was already ours (host/memory.c).
    The text functions are in `os/linux/text.c`, and tools/os_test checks them (81 checks).
  - The window didn't close, and could miss keys: the Vulkan driver reads the X11 connection it shares with
    SDL, and events it had read stayed below Xlib, where SDL doesn't look. window_Pump has Xlib take them
    first. (The abort at the end of p281's log came from outside the program: likely the desktop ending a
    window that didn't answer.)

- (2026-12-27) p283, Linux: the crash after loading a save. p282 reached the title, the menus and the save on the
  Deck, then died twice in VirtualFree, from FileManager::WriteCombinedImage0: the game frees the last tag's
  file a second time once the graffiti sheet is written, which Windows refuses and the game doesn't look at.
  - `os/linux/heap.c`: VirtualAlloc's blocks are in a list, and only one that is there is freed.
  - Handles had the same weakness (they were addresses): they are now numbers looked up in a table, and a closed
    one's number isn't given again soon. A thing waited for stays until the wait is over.
  - After an error's message ("disc problem") the game shows no frames, and with them went the window's events:
    they are taken there too (`port_halted`), so the window closes.
  - tools/os_test: 97 checks.

- (2026-12-27) p283 on the Deck: the first full run of the native Linux program, four minutes: a save loaded, five
  areas, the pause menu, left by its quit window; no error in the log, written pages tracked, 60 frames a
  second. Against p269 through Proton (2x, the same stages, not the same route): the game thread's work a
  frame is about the same (stage 9: 3.9 to 10.2 ms against 3.2 to 8.9; stages 4 to 6: 2.2 to 3.1 against
  1.7 to 2.9). Wine's own threads are gone. Saving, graffiti and Clutch's ear are right there too.
- (2026-12-27) The README written again: the port as it is now, on Windows, Linux and the Deck, how to add it to
  Steam, the controls and every setting. NOTICE has SDL2.
- (2026-12-27) p284, the name: the program is `jsrf_rewired` (`jsrf_rewired.exe` and `.pdb`, `jsrf_rewired` on
  Linux), its files `jsrf_rewired.ini` and `jsrf_rewired.log`, the named logs `jsrf_rewired_vk_<when>.log`. Where
  there is no `jsrf_rewired.ini`, a `jsrf_port.ini` is renamed to it, so the settings stay (tools/os_test: 101
  checks). The entries before this one have the old name, `jsrf_port`.
- (2026-12-27) p285, three graffiti menus on a wide screen.
  - The garage's graffiti menu (`CGraffitiMenu`): its corners blinked, the stripes sweeping along the top being
    carried out by the fill, as in the save menu before p154. Drawn with `PortDrawFilled` now (wall 7 the frame,
    wall 8 still, told by the frame's largest part), all else kept off the fill's columns, 8 pixels of the 640
    layout further in: a grey piece 6 wide sits in the top left corner, where a television hid it
    (`port_screen_fill_inset`).
  - Create (`CGraffitiTagSelect`, its tag size page) and edit (`CGraffitiTagBoard`): their 3D scene was drawn as
    wide as the screen already, with the fill of CGraffitiMenu, their parent, over its sides. They say the
    sides are their own, as graffiti select does (`port_screen_row_fill(0)`). Create's painting pages, laid out
    for 4:3, keep the fill.
- (2026-12-27) p286, black corners in the garage's menus at times, gone when the menu was opened again. The
  background layers `PortDrawFilled` finds were kept by the address of the menu's meshes; its file is freed as
  it closes, and another menu's could come to the same address and be drawn with the wrong layers (its yellow
  one kept off the fill's columns: black sides). There since p154, likely only now that p285 gave two more
  menus to keep. Nothing is kept any more: the layers are told from the sprite at each draw.
  - What isn't background is kept 2 pixels of the 640 layout further in, in every such menu (the grey corner
    piece shows in them too, a thin line at the edge), and 4 in the graffiti menu: p285's 8 cut into the black
    bars under its icons.
  - Tested: the garage's menus and the three graffiti ones right.
- (2026-12-27) p287, the banner and the icon, in `art/`: the README opens with the banner (a dark copy for
  GitHub's light theme), and jsrf_rewired.exe and its window have the icon (`art/jsrf_rewired.rc`, the smaller
  sizes scaled from the 256 one). A Linux program has no icon of its own: Steam's entry takes a picture.

- (2026-12-27) p288, controllers. Asked: DualSense, and more of them. Windows had read XInput alone,
  Linux SDL; the SDL in the Windows build knows them all, so both now share `host/pads.c` (os/win/pad.c
  and os/linux/pad.c are gone, os.h's part too). SDL's drivers for Sony (rumble over Bluetooth too, the
  touchpad's press as Back) and Nintendo, XInput for Xbox ones (SDL's raw input and WGI off), DirectInput
  for the rest, `gamecontrollerdb.txt` beside the program. Buttons by place, not by name. The state is
  brought up to date at each of the game's reads, not at the window's events: no later than XInput was.
  Each controller's name, id and rumble are in the log as it comes and goes. `tools/pads_test` checks it
  with SDL's made-up controllers (26 checks). Not tried with a real DualSense yet.
- (2026-12-27) p289, the graffiti painting pages (`CGraffitiTagSelect`, states 2 to 4): their sides were
  stretched rows, the fill p285 left on for them. Their alley is a 3D scene drawn as wide as the screen all along,
  under the fill, so they say the sides are their own, as the tag size page does.
  - Measured from Wall.dat's alley (walls 0 and 1), the five sizes, each zoom and the way between, the camera at
    the brush's limits: 16:10 and 16:9 covered to the edges, but for a sliver (at most 1020 of 854x480's pixels)
    at the far right of the largest size, zoomed out; 21:9 has a gap there too, larger. 4:3 has gaps of its
    own in that size. The game was not run for this: the measure is the models' shapes, not its picture.
- (2026-12-27) p290, the HUD Scale left the start menu alone (reported: its items grew, and a button shrank).
  The menus laid out part by part (`PortMenuPart`: the map, the notebook, character select, the start menu in
  battles) move theirs to the edges with the HUD's anchor (`port_hud_anchor`), which scales what it moves:
  those grew about the screen's corners, one lying across the middle of the height was squeezed (each vertex goes
  by its own half), and the rest stayed. A menu's part says it isn't scaled now (`port_hud_scaled(0)`).
- (2026-12-27) p291, Hayashi cut off on the police radio, entering Chuo Street in chapter 2 (reported: `ev025.adx`
  stops mid sentence as the next line starts). The mission's radio lines (`CMD_SHOWTRANSMISSION`, mssn0230's
  four in a row) go by their text alone: 3 frames a letter at a delay of 2, then 120 frames; his gets 4.4 seconds.
  The next line's voice goes on the same stream (`playVoiceLine`, stream 2) and stops his. The code is the game's
  own, so at a steady 60 frames a second an Xbox would do the same; its slower moments there would hide it
  (likely, not measured). A line now stays up until its voice ends (`RadioVoiceSpeaks`, CMission.cpp), as
  Professor K's do in the original, 10 seconds more at most.
- (2026-12-27) p292, Professor K turned French in the terror drone's mission (0514; reported, the recomp had it
  too). A fault in the game's data: the English line has no end (`$r` and a zero; it stops at "...on it.$a$r "),
  the only one so among the 311 missions' texts (six more have a space after theirs, which shows nothing), and
  the text box read on into the next string, the same line in French. `setShowText` gives a text without an end the one the others have
  (`EndedText`, MessageWindowCalls.cpp). The files stay as they are.
- (2026-12-28) p293, the sewers' echo pulsed as it faded (reported; the console's doesn't). Recordings of both
  (the same place, a jump): the port's fade repeated every 161 ms (0.81 alike), the console's every 317 (0.59). The
  reverb's four lines were 35 to 45 ms. The console's are 58.1, 70.3, 85.3 and 103.3 ms: the game's DirectSound
  has them (i3dl2.cpp, at 24000 a second), and the recording's fade, solved as four delays feeding each other, gives
  them to 0.1 ms with 0.4% of its energy left, and the feedback too (I - 1/2, as the port had). Left is line 1
  and a third of 2 and 3, right line 2 and a third of 1 and 4. The nominal decay times 4 (v128) is explained:
  DirectSound divides the lines' lengths by 4 before their gains. The chip's program was not used (encrypted).
  - Measured after, off the game: fades of 5.4, 6.0, 8.5 and 14.7 dB a second from low to high (console 5.3, 5.9,
    8.2, 14.7), left and right alike 0.52 (0.54; before 0.09). Chosen by fit, not known: how the sound enters the
    lines (`s_in`), and the loudness (`RV_LATE`), good to about 2 dB. The early reflections are as they were.
- (2026-12-29) p295, a crash after the sewers' last switch (issue 4; European release, mission 0360, as a cutscene's
  subtitles start). The European files of the cutscenes and talk scenes can hold six text languages, marked by bit 4
  of the text's fourth header word; its program reads them so (0x2A4DC, 0x38C4C), the American one and the port read
  five. Every table after the counts was off: the English line's box style was speaker 19, and entry 19 past the
  list of five boxes is "BANK", the crash's own value. The sixth language is taken out before the game reads the
  text (`Files/PortTextLanguages.cpp`); other files are not touched. Checked on the European
  e043, e045 and PTE067: English style 19 before in both events, 0 and 4 after, and the right text. It plays through.
  - The European program asks for `PTEnnn.bin` where the American one and the port ask for `TEnnn.bin`, and
    `Mark\Wall_eng.dat` (one a language) for `Mark\Wall.dat`. The disc has both sets (reported). TE067 there is the
    five-language form with Japanese and English; its English is PTE067's word for word, the pages' frames aside (30 and
    30, there 96 and 76), so the port stays with the names it has. For other languages the PTE files are the
    ones to read (French, German, Spanish, Italian), and PortTextLanguages.cpp takes them already, Italian aside.
  - The window's title is "JSRF Rewired", without the frame rate and the draws; the recomp's code for it is gone.
  - p294 (a limiter on the mix, for the barrels in the sewers) was not kept: it sounded worse.
- (2026-12-29) The six releases compared by their file lists (path, size, MD5 of every file; the XBEs not in them).
  - Japan and America, alone: the same but `Player/Soda.dat`, `set_04.adx`, and two zips left on the American disc.
  - The two NTSC combos: the same as each other. Against the American one: missions 0360, 0514 and 0860, stages
    11, 21 and 23, Yoyo B, Soda and `set_04.adx` differ. What changed inside was not looked at.
  - Europe, alone and combo: the same. Against the American one, 357 files differ and 249 are more: 117 of the 300
    events' .dat (116 larger, the sixth language), 212 mission files, 227 PTE talk files, and pictures by language. Its
    TE files are the American ones, all 251; `Wall_eng.dat` is `Wall.dat`.
  - The European program's code against the American one's, function by function: of the file readers, only the
    event and talk texts are read another way (p295); the others differ in the names they open by language.
- (2026-12-29) p296, Professor K cut off in the cutscene of the terror drones in Hikage Street (mission 0451, e049;
  reported). A cutscene's lines start on set frames, on two streams in turn, and as one starts the stream of the line
  before is stopped to load the one after. K's first (`djv032_01`) starts at 20 and is 156 frames long, the second starts
  at 136: 40 frames lost. It is so in the game's own files and code; whether an Xbox cuts it too is not known. A
  line now waits for the one before when that has 2 seconds or less left (`Event/PortEventVoices.cpp`); here the
  second and third start 40 frames late and the fourth on time. Subtitles and picture are not moved. Each wait is
  logged. The other cutscenes' timings were not looked at (their files are needed).
- (2026-12-29) p297, the saves in one folder (asked): `Savegame\JSRFDATA.SAV`, and `Savegame\GRAFFITInnn\save.dat`
  for each graffiti made. Before, as the Xbox has them: `UDATA\<title id>\<hash>` with SaveMeta.xbx and SaveImage.xbx,
  so each region had its own though the files are the same. `host/saves.cpp` has XCreateSaveGame and
  XDeleteSaveGame now. The .xbx files are not made any more, nor `TDATA`, which nothing used.
  - Without a Savegame folder at the start, the old saves are copied there (of several regions' the set saved last)
    and left where they are; a save deleted from the new folder doesn't come back.
  - No longer shared with JSRF-Recomp or older versions of the port, which use `UDATA`.
  - Checked with the Linux file code on made-up folders and a real JSRFDATA.SAV; not in the game, nor on Windows.
- (2026-12-29) The Xbox functions still stubbed, looked through (`host/xbox_stubs.cpp`, nine): nothing is missing in play.
  Seven are called by nothing (XGetLaunchInfo, XLoadSection, XFreeSection, XGIsSwizzledFormat,
  XGBytesPerPixelFromFormat, XGSwizzleRect, XGUnswizzleRect).
  - XLaunchNewImage: the way to the Xbox's dashboard, from the messages about a full disk. The button does nothing.
  - XGCompressRect: textures compressed as they load. None of the 206 logs kept has it called.
  - DirectSound's functions that do nothing (Doppler, cones, filters, LFO, envelopes): the game doesn't ask for
    them. It sets a listener's speed, always 0, and a sound's Doppler factor, 0.
- (2026-12-29) p298, directional sound (reported: front and behind alike, left and right weak, distance wrong).
  - Distance: the port took (min / distance) to the power of the rolloff factor; the Xbox's DirectSound takes one over
    distance / min times the factor (0.2), from 5 min distances on. At 20 min distances -12 dB against the port's
    -5.2, at 50 -20 against -6.8. So all that was far was too loud, and little told near from far.
  - Direction (`host/spatial.c`, new; before, one ear turned down by up to 10 dB): `[sound] output`, Sound Output in the
    menu. Speakers: an equal-power pan, behind duller by up to 8 dB from 2.5 kHz. Headphones: the far ear later (up
    to 0.67 ms) and duller (Brown and Duda's head shadow), behind duller. Surround: 5.1 and 7.1, between the two
    speakers it lies between, the echo behind too. Auto: surround where the system has it, else speakers. The Xbox's own
    filters are not used: they take most of the treble. A sound ahead is as loud as before.
  - A player's voices and tricks stay with them (`Sound/PortPlayerSounds.cpp`): the game moves only the loops, the rest
    stayed where it began.
  - Known from others: 2Jet2Set's Jet2PC has 3D sound for the same outputs and following sounds. It has no licence: read,
    no code taken.
  - Checked off the game: levels by angle, distance and frequency, no clicks in moving sounds, 64 sounds in under 1 ms.
    Surround not heard on real speakers.
  - The European cutscenes' subtitles stayed up too long since p295: their pages' frames count from the first letter,
    the others' from the last. Letters times 2 taken off, e043's, e045's and PTE067's are the American ones.
- (2026-12-29) p299, Music Volume and Effects Volume in the port's Sound settings (asked), the same settings as Roboy's
  menu has: both write the game's own (`CSaveData::SetVolumeSettings`). Once changed in either they are also in the ini
  (`[sound] music_volume`, `effects_volume`), and the game is given those when it loads a save, begins a new one or
  puts back an older state (test runs, the tutorial). Until then the save's are used. The step from one menu to the
  other checked off the game (`KeepVolumes`, settings_menu.cpp).
- (2026-12-30) p300, a crash on a stage made with the mod tool: `FindRails` read a coordinate (1139.85) as a rail's
  address. The collision manager gathers the faces near everyone who asks in a table of 1500 it never checks, and the
  rails' table lies after it (Stg11 has 350 faces at most in one place). Off the game, the old code overwrites a rail
  at 2916 faces; that the crash was this is inferred from the log. The tables are larger (65536 faces, 16384 rails;
  `PortCollisionTables.hpp`) and a full one takes no more. Past the game's own room the log says how many. Off the
  game: 14400 faces gathered in 1.1 ms, 65536 in 6.4 ms, so a very dense stage gets slow before it runs out.
  p301's run: confirmed. The place that crashed asks for 3114 faces or more in one frame, and plays on (0.7 ms of
  work a frame).
- (2026-12-30) p301, the barrels in the sewers, from a recording of the console (four hits after a jump) next to the
  port's of 2026-12-28. The hits are as loud in both; the port's echo of them was 8 dB louder or more at every pitch,
  and its mix was cut flat. The jump's echo had matched: it is not a 3D sound.
  - The echo's send of a 3D sound left out its distance. DirectSound takes both from one 3D volume (`l3dReverbSend`,
    `ConvertVolumeValues` in mcpvoice.cpp). Off the game, 40 min distances away: the echo was 5 dB over the hit, now
    6 under it as it is near; a 2D sound's is unchanged.
  - The mix was cut at 16 bits and only then turned down by the volume, so the 6 dB that 50% leaves were lost
    (reported from the recordings). `dsh_mix` takes the volume and applies it first. The console's peak is -0.03 dB,
    uncut. Above 50% there is less room than on the console.
  - Not changed, the echo's feed (`s_in`): DirectSound's table gives each line two inputs (1 -1, -1 1, 1 1, -1 -1:
    `m_aflShortReverbInputFactor`), the port has 1 0 -1 0. The console's notes under 400 Hz fit the table better
    (7.5 dB off on average, 10.8 now), but which signs and delays is not settled.
  p301's run: the barrels are right.
- (2026-12-31) p302, missing files named (a player's game waited for ever on `Z_ADX\BGM\title.adx`, which wasn't there).
  `host/file_check.cpp` looks over Media before the game starts, for the 3219 files all six releases have
  (`host/game_files.h`, names only, made by `tools/file_list.py`): what is missing or empty is told in a message, whole
  folders by name, and all of it is in the log. The game goes on after it. `[debug] check_files=0` leaves it out.
  Run on Linux with stand-in files: a whole folder (either case) says nothing; one file, half a copy and no Media do.
  - The information box has each frame's work again, and the graphics card's time (Vulkan), as the average of half a
    second (asked). They were counted already; the box still has 10 lines.
- (2026-12-31) p303, the missing files told in the game's own window, not a message box (asked: the Steam Deck's Game
  Mode): a box in the middle with their names and "Press A to close the game" (`host/message.cpp`, drawn by overlay.h).
  The game no longer goes on past it; `[debug] check_files=0` is the way to play without some files. It is shown before
  the game reads its first file (`CMusashi::Init`), as without Media\Font it ends there. The message for a folder
  without default.xbe is the same box now; `os_tell` is gone.
  Run on Linux (OpenGL, stand-in files): one file, half a copy, no Media, no default.xbe; the key for A closes it.
- (2026-12-31) p304, the information box's work as p263 had it, on the frame rate's line ("60.0 fps  longest 16.9
  work 0.6 ms"); p302's other layout and the graphics card's time are out.
- (2026-12-31) p305, Skip Logos in the settings (Gameplay, last): `skip_intro`, which was the ini's alone.
- (2027-01-01) p306, no sound on Batocera (a player's log: PipeWire "can't make support.system handle", then no audio
  device): its 32-bit PipeWire plugins are in /lib32, where a 32-bit program doesn't look. `SPA_PLUGIN_DIR` and
  `PIPEWIRE_MODULE_DIR`, as Batocera sets them for Wine, brought the sound back for the player; the port sets them
  itself now where those folders are and nothing else has (`os_start`, os/linux/misc.c). p306 itself not tried there.

## Native Linux: the plan (2026-12-27)

One 32-bit program for Linux (the Deck first), from the same sources, without Wine. Measured first:
- The game's code, its libraries and our Direct3D: 499 of 500 files compile to 32-bit ELF objects as they
  are, with Windows' headers borrowed (one needs a line changed).
- Our own objects take 137 functions from Windows (the rest of the exe's imports are SDL's and the C
  library's); some 60 of them are the game's side: threads, events, files, heap, strings, the clock.
- The Xbox's RAM maps at 0x80000000 in a 32-bit Linux program. Written pages: userfaultfd's async write
  protection with PAGEMAP_SCAN, 0.05 ms a scan of the 64 MB, writes by read() seen too; it needs kernel
  6.7. Older ones: textures and vertices as with RECOMP_WRITEWATCH=0.
- The renderer and both backends already build and run on Linux (`tools/backend_test`), 64-bit.

The rules: Windows stays as it is and is built from the same tree; what differs is behind small files of
our own (`os/win`, `os/linux`), not `#ifdef`s through the code; no Wine code.

1. Done (p279). `os/linux/include/windows.h`: the types and the functions used, no more. All 502 files of the
   game's side compile with it, and `tools/layouts.py` compares every structure with Windows' (139,443
   layouts, none differs).
2. Done (p279), and checked on its own by `tools/os_test`: threads, events, waits, suspending, reads that end
   later, critical sections, files whatever their case, the ini file, the Xbox's RAM with the kernel's record
   of written pages (6.7 on; without it on older ones), the exact wait, the log, crashes, the threads' report.
   Not there: the profile ([debug] profile=1; perf does it).
3. Done (p279): the window and keys (render/window.c had an SDL one), pads and sound through SDL.
4. As far as it goes here: done. Next on the Deck: menus, a stage, sound, saves, photo mode, the pause menu,
   compared with the Windows build.
5. Done: the package (`jsrf_rewired`, `libSDL2-2.0.so.0`, SDL's note), how to add it to Steam and the README. Still to
   play natively: missions, cutscenes and photo mode.

What was learnt on the way:
- Methods take `this` on the stack on Linux. The assembly doesn't mind (each function names its way), nor do
  most folded names; nine of those are pairs that differ, and have bodies in `os/linux/folded.cpp`.
- The program isn't position-independent, as that takes ebx from the assembly. It must not copy a library's
  variable then (`os/linux/include/stdio.h`), and glibc has to see its `_IO_stdin_used` (`build_port.sh`).
- `_FILE_OFFSET_BITS=64`: without it a 32-bit program can't stat files on large disks. 64-bit numbers in
  structures are 8-aligned for the game (as on Windows) and 4-aligned for the renderer and the libraries:
  a structure shared by the two has them first.

To watch: the stack's alignment (16 bytes on Linux, 4 in the game's assembly: 11 files have naked
functions), structures returned by value, `long double`, and the 32-bit Vulkan driver, which has to be
there (it comes with Steam's 32-bit libraries).
