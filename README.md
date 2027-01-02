<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="art/banner_dark.png">
  <img src="art/banner_light.png" alt="JSRF Rewired" width="620">
</picture>

### Jet Set Radio Future, running natively on Windows, Linux and the Steam Deck

Built from the game's decompiled source code.<br>
No emulator, no translated Xbox program.

![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=for-the-badge)
![Linux](https://img.shields.io/badge/Linux-native-F5B301?style=for-the-badge&logo=linux&logoColor=black)
![Steam Deck](https://img.shields.io/badge/Steam%20Deck-60%20fps-1A9FFF?style=for-the-badge&logo=steamdeck&logoColor=white)
![Vulkan](https://img.shields.io/badge/Vulkan-1.3-A41E22?style=for-the-badge&logo=vulkan&logoColor=white)

[**Install**](#install) &nbsp;•&nbsp;
[**Features**](#features) &nbsp;•&nbsp;
[**Controls**](#controls) &nbsp;•&nbsp;
[**Settings**](#settings) &nbsp;•&nbsp;
[**Troubleshooting**](#troubleshooting) &nbsp;•&nbsp;
[**Building**](#building) &nbsp;•&nbsp;
[**Credits**](#credits)

</div>

---

> [!IMPORTANT]
> **You need your own copy of the game.** No game files are included here. The port reads the
> models, textures, sound and music from your disc.
>
> **Every region works**, and so do the combo discs with Sega GT 2002. The game runs in **English only** for now,
> whichever disc you use.

> [!NOTE]
> **Work in progress.** The menus, the stages, saving and graffiti work, and the port is played regularly
> on a PC and a Steam Deck. It hasn't been tested from start to finish yet, and the Linux version is new,
> so keep a copy of your saves.

## Features

| Feature | What it gives you |
|---|---|
| **Sharp picture** | Up to 8× the Xbox's resolution, with SMAA, FXAA or MSAA and 16× anisotropic filtering |
| **Real widescreen** | Fits any screen shape. The view gets wider and nothing is stretched, menus and HUD included |
| **Modern camera** | On the right stick, kept out of walls, with adjustable speed and inversion |
| **Further draw distance** | Objects and crowds seen from further away, and far less building pop-in in the worst areas |
| **Less stutter** | The known shaders are prepared before the title screen, not in the middle of play |
| **Pause menu** | Change most settings while playing, skip cutscenes, or quit to the title |
| **Photo mode** | Freeze the game, fly the camera anywhere and save a clean picture |
| **Mission select** | Jump straight into any of 29 missions, with your best times kept |
| **Boost effect** | A new 60 fps effect, a clean view, or the original trails |
| **Modding tools** | See collision, grind rails and trigger zones in the game. High-resolution graffiti is supported |

Everything added to the original look and controls can be turned off.

## Install

### What you need

| | Windows | Linux / Steam Deck |
|---|---|---|
| **System** | Windows 10 or 11 | 64-bit Linux that can run 32-bit programs; SteamOS already can |
| **Graphics** | Vulkan 1.3, or OpenGL 3.3 | The same, with the **32-bit** drivers installed; SteamOS has them |
| **Game files** | `default.xbe` and the `Media` folder from your disc, any region. On a combo disc, `SegaJSRF.xbe` instead of `default.xbe` | The same |

### Windows

1. Copy `default.xbe` (`SegaJSRF.xbe` on a combo disc) and `Media` from your disc into a folder.
2. Extract `jsrf_rewired_pNN_windows.zip` into the same folder (`pNN` is the version).
3. Run `jsrf_rewired.exe`.

### Linux

1. Copy `default.xbe` (`SegaJSRF.xbe` on a combo disc) and `Media` from your disc into a folder.
2. Extract `jsrf_rewired_pNN_linux.tar.gz` into the same folder. `jsrf_rewired` and `libSDL2-2.0.so.0` must
   stay together.
3. Run it:

   ```sh
   ./jsrf_rewired
   ```

If it says *permission denied*, run `chmod +x jsrf_rewired` once.

### Steam Deck

Follow the Linux steps in Desktop Mode, then:

1. In Steam, choose **Games → Add a Non-Steam Game → Browse** and pick `jsrf_rewired`. You may need to show
   all file types.
2. Open its **Properties** and check that **Start In** is the game's folder.
3. Under **Compatibility**, leave *Force the use of a specific Steam Play compatibility tool* **off**.
   This version doesn't use Proton.
4. Go back to Game Mode and play.

> [!TIP]
> Your folder should look like this:
> ```text
> JSRF/
> ├── default.xbe            (SegaJSRF.xbe from a combo disc)
> ├── Media/
> └── jsrf_rewired.exe       (Windows)
>     jsrf_rewired           (Linux, with libSDL2-2.0.so.0)
> ```
> Windows and Linux can share one folder, along with its saves and settings.
>
> Your progress is `Savegame/JSRFDATA.SAV`, and graffiti you made are in folders beside it. Saves work with every
> region: to move them, copy the `Savegame` folder. Saves from older versions (in `UDATA`) are copied over the
> first time you start the game.

## Controls

These work over USB or Bluetooth, with rumble where they have it:
- **Xbox:** 360, One, Series, and anything else that works as one
- **PlayStation:** DualSense (and Edge), DualShock 4
- **Nintendo:** Switch Pro Controller, Joy-Cons
- Most others, and anything set up through Steam Input. For one that isn't recognised, put a
  [`gamecontrollerdb.txt`](https://github.com/mdqinc/SDL_GameControllerDB) beside the program.

Up to four at once. The keyboard always works as the first controller.

| Xbox | PlayStation | Keyboard |
|---|---|---|
| Left stick | Left stick | <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> or the arrows |
| Right stick (camera) | Right stick | <kbd>I</kbd> <kbd>J</kbd> <kbd>K</kbd> <kbd>L</kbd> |
| A / B / X / Y | Cross / Circle / Square / Triangle | <kbd>Space</kbd> / <kbd>Shift</kbd> / <kbd>X</kbd> / <kbd>C</kbd> |
| Left / right trigger | L2 / R2 | <kbd>Z</kbd> / <kbd>V</kbd> |
| LB / RB (White / Black on the original) | L1 / R1 | <kbd>Q</kbd> / <kbd>E</kbd> |
| Left / right stick click | L3 / R3 | <kbd>F</kbd> / <kbd>G</kbd> |
| Start | Options | <kbd>Enter</kbd> |
| Back: **the port's pause menu** | Create, Share or a press of the touchpad | <kbd>Esc</kbd> or <kbd>Backspace</kbd> |
| | | <kbd>F11</kbd> or <kbd>Alt</kbd> + <kbd>Enter</kbd>: full screen on / off |

On a Nintendo controller the buttons go by their place: the lower one (B) is A.

> [!NOTE]
> With DS4Windows running, turn on its option to hide the real controller, or close it: the game would see two.

**Mission select:** press **LB + RB** at the title screen, pick a mission, then choose *New Game*.

<details>
<summary><b>Photo mode controls</b></summary>

<br>

Open it from the pause menu.

| Control | What it does |
|---|---|
| Left stick | Move |
| Right stick | Look around |
| RT / LT | Up / down |
| RB / LB | Move faster / slower |
| A | Take a photo, saved in `Screenshots` |
| Y | Back to where you started |
| B or Back | Leave |

</details>

## Settings

Press **Back** while playing and open **Settings**. Changes are saved straight away. A `*` marks one that
takes effect the next time you start the game.

They are kept in `jsrf_rewired.ini`, next to the program, where you can also edit them. Delete the file to get
the defaults back.

<details>
<summary><b>Video</b>: <code>[video]</code></summary>

<br>

| Setting | Values | Default | |
|---|---|---|---|
| `renderer` | `vulkan`, `opengl` | `vulkan` | The picture is the same; Vulkan uses less of the processor. OpenGL is used if Vulkan 1.3 isn't there |
| `scale` | `auto`, `1`–`8` | `auto` | Resolution, as a multiple of 640×480. `auto` takes the largest that fits your screen |
| `fullscreen` | `0`, `1` | `0` | Start in full screen |
| `widescreen` | `off`, `auto`, `16:9`, `21:9`… | `auto` | `auto` uses your screen's shape |
| `aa` | `off`, `fxaa`, `smaa_low` to `smaa_ultra` | `off` | Anti-aliasing |
| `msaa` | `1`, `2`, `4`, `8` | `1` | Multisampling; `1` is off |
| `anisotropic` | `1`, `2`, `4`, `8`, `16` | `16` | Sharper textures at an angle |
| `vsync` | `0`, `1` | `0` | No tearing |
| `render_thread` | `0`, `1` | `1` | Vulkan only: a second thread for drawing |
| `keep_vertices` | `0`, `1` | `1` | Keeps unchanged models on the graphics card |

</details>

<details>
<summary><b>Game and sound</b>: <code>[game]</code>, <code>[sound]</code> and <code>[draw distance]</code></summary>

<br>

| Setting | Values | Default | |
|---|---|---|---|
| `volume` (`[sound]`) | `0.0`–`4.0` | `0.5` | Overall volume |
| `music_volume`, `effects_volume` (`[sound]`) | `0.0`–`1.0` | the save's | The same settings as in Roboy's menu. Changing them in either menu changes both |
| `output` (`[sound]`) | `auto`, `speakers`, `headphones`, `surround` | `auto` | What you listen on, for directional sound. `auto` uses surround if your system has it, otherwise speakers |
| `skip_intro` | `0`, `1` | `0` | Straight to the title screen |
| `pause_menu` | `0`, `1` | `1` | The pause menu on Back |
| `menu_transparency` | `0`–`0.9` | `0.05` | How much shows through the menus |
| `hud_scale` | `0.5`–`1.5` | `1` | Size of the HUD |
| `letterbox` | `0`, `1` | `1` | Black bars in cutscenes |
| `camera` | `0`, `1` | `1` | Camera on the right stick; `0` is the original |
| `camera_speed` | `0.1`–`3` | `1` | Its speed |
| `camera_invert_x`, `camera_invert_y` | `0`, `1` | `0` | Inverts it |
| `camera_walls` | `0`, `1` | `1` | Keeps it out of walls |
| `boost_effect` | `new`, `smooth`, `original` | `new` | `smooth` has no effect at all; `original` is the Xbox's, at 30 fps |
| `boost_strength` | `0.1`–`1` | `0.55` | Strength of the new effect |
| `early_testruns` | `off`, `story`, `souls` | `off` | Roboy's test runs before the end of the story |
| `hires_graffiti` | `0`, `1` | `1` | Shows larger graffiti files at their full size |
| `objects` (`[draw distance]`) | `1`–`8` | `2` | Draw distance of objects and crowds; `1` is the Xbox's |
| `stage` (`[draw distance]`) | `0`, `1` | `1` | The building pop-in fix |

</details>

<details>
<summary><b>Debugging and modding</b>: <code>[debug]</code></summary>

<br>

| Setting | Default | |
|---|---|---|
| `menu` | `0` | Adds a **Debug** page to the pause menu |
| `info` | `0` | A box with the frame rate, the work each frame takes in milliseconds, stage, mission, position, state and surface |
| `check_files` | `1` | Tells you at the start if any of the game's files are missing; `0` if you removed some on purpose |
| `named_logs` | `0` | Keeps the log of every run instead of only the last |

The Debug page has:

- **Collision View**: what the stage really collides with, coloured and named by surface.
- **Rails**: a line along every grind rail, coloured by material. Wide ones are worth 500 points.
- **Zones**: warps, triggers and camera areas, each with its name.
- **Save Spot / Jump Back**: remembers a place in each stage and takes you back to it.

</details>

## Troubleshooting

| Problem | What to try |
|---|---|
| *The game's files are not in this folder* | The program must be next to `default.xbe` (or `SegaJSRF.xbe`) and `Media` |
| *… game files are missing or empty* | Copy the whole `Media` folder from your disc again. The full list is in `jsrf_rewired.log` |
| Linux: it doesn't start | Run it from a terminal to see the error. A missing library or graphics driver must be the **32-bit** one |
| Steam Deck: an old version still starts | Remove it from Steam and add `jsrf_rewired` again |
| Wrong or missing graphics | Set `renderer=opengl` and see whether it's still there |
| Anything else | Look in `jsrf_rewired.log`, next to the program |

When you report a problem, attach `jsrf_rewired.log` and say where in the game it happened.

## Building

Both versions are built on Linux, with one script.

**You need** Python 3, Bash, Zig 0.13.0 (`pip install ziglang==0.13.0`) and the SDL2 2.30.9 MinGW development
package. The Linux version also needs a 32-bit `libSDL2-2.0.so.0`; the one in PyPI's `pysdl2-dll` 2.32.10
(`manylinux2014_i686`) depends on nothing but the C library.

```sh
export SDL_I686=/path/to/SDL2-2.30.9/i686-w64-mingw32

# Windows: build/win/jsrf_rewired.exe
./build_port.sh /path/to/zig build/win

# Linux: build/linux/jsrf_rewired
TARGET=linux SDL_I386=/path/to/libSDL2-2.0.so.0 ./build_port.sh /path/to/zig build/linux
```

`CLEAN=1` rebuilds everything, and `OPT=-O0` turns optimisation off.

<details>
<summary><b>How it works, and what's in each folder</b></summary>

<br>

The [Jet2 decompilation](https://github.com/2Jet2Set/jet2decomp) rewrote the game as readable C++, matched
function by function to the original. This project compiles that code for the PC and replaces the Xbox
underneath it: Direct3D, sound, files, threads and controllers. No Microsoft library or Xbox SDK file is used.

```text
the game's code (jet2/)
      │
      ├── Direct3D calls ──► src/D3D ──► render/ ──► Vulkan or OpenGL
      └── Xbox calls ──────► host/ ────► os/win or os/linux
```

| Folder | |
|---|---|
| `jet2/` | The decompiled game, with the port's changes marked `// port:` |
| `src/` | The port's own Direct3D, and replacements for parts that can't be used as they are |
| `host/` | The Xbox's side on the PC: files, sound, input, settings and menus |
| `os/` | What differs between Windows and Linux |
| `render/` | The renderer and the window |
| `include/` | The headers the game's code sees |
| `art/` | The banner and the program's icon |
| `tools/` | Tests and development tools |
| `third_party/` | Libraries, with their licences |

[`PORT_PLAN.md`](PORT_PLAN.md) has the plan, the decisions and the history of every build.

</details>

## Credits

- **[Jet2](https://github.com/2Jet2Set/jet2decomp)**, the Jet Set Radio Future decompilation (CC0). This port
  exists because of it.
- **[xboxrecomp](https://github.com/sp00nznet/xboxrecomp)** by sp00nznet (MIT), where the renderer comes from.
- **[JetSetRadioFuture-Unleashed](https://github.com/JuMatt/JetSetRadioFuture-Unleashed)** by JuMatt (MIT), for
  the right stick's camera.
- **[jsrf-recomp](https://github.com/andeecollard/jsrf-recomp)** by andeecollard (MIT), for the sound mixer and
  the start of the mission select.
- **[JSRF-PC](https://github.com/spriteice/JSRF-PC)** by spriteice, for its findings about photo mode.
- **[SDL](https://libsdl.org)**, **[Zig](https://ziglang.org)**, **SMAA**, **glslang**, **volk**, **glad**,
  **stb** and the **NiseJSRF** font by Yoyo.

Full notices and licences are in [`NOTICE`](NOTICE).

The port's code was written with AI, by Claude (Anthropic), directed by Miggas.

---

<div align="center">
<sub>

*Jet Set Radio Future* is © SEGA. Xbox is a trademark of Microsoft.<br>
This project is not affiliated with or endorsed by either.

</sub>
</div>
