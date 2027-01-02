# Building

Windows, with [MSYS2](https://www.msys2.org). Everything runs in its bash shell.

## 1. Packages

    pacman -S --needed git make diffutils curl \
        mingw-w64-ucrt-x86_64-{clang,lld,gcc,cmake,ninja,python,sdl3} \
        mingw-w64-i686-{headers,crt}

## 2. What you have to supply

The host must be binary compatible with a DLL from 2007, so its build needs files that
only their owners may distribute:

| Setting | What | Default |
|---|---|---|
| `CIV4_DIR` | the installed game, the folder that contains `Beyond the Sword` | Steam's folder |
| `CIV4_SDK` | the `CvGameCoreDLL` folder of the Beyond the Sword SDK (3.19), headers only | in the game's folder |
| `VC71_INCLUDE` | the `include` folder of the Microsoft Visual C++ Toolkit 2003 | its usual place |
| `MSYS_ROOT` | MSYS2 | `/c/msys64` |

Put values that differ in `config.local.sh` beside `config.sh`; git ignores it:

    MSYS_ROOT=/d/msys64
    CIV4_SDK=/d/sdk/CvGameCoreDLL

The engine alone needs none of these except MSYS2.

## 3. Libraries

    tools/get_deps.sh        bgfx and niflib, at fixed versions
    tools/build_ffmpeg.sh    a small FFmpeg that reads only the game's films

Both download and build into `build/deps`. bgfx is large and brings its shader
compiler; it is the slow part, and is needed only once.

## 4. The two programs

    cv4_engine/build.sh
    cv4_modhost/build.sh

`cv4_engine/build.sh menu.cpp` compiles just the named files again and links.

What the host's build does with the files from step 2, all inside `build/` and
`cv4_modhost/gen/`, neither of which may be published:

- `tools/patch_vc71_headers.py` copies the Toolkit's headers and changes two lines
  that clang does not accept;
- `tools/gen_import_lib.py` makes import libraries from the game's `msvcr71.dll` and
  `msvcp71.dll`;
- `tools/gen_iface_defaults.py` reads the SDK's interface headers and writes classes
  that answer every call with nothing. The host derives its own from them.

## 5. Run and pack

    tools/make_release.sh

puts both programs, the scripts and the libraries they need in `build/cv4engine` and
zips it. `play.cmd` in there starts the game.

## Finding your way

| | |
|---|---|
| `cv4_modhost/main.cpp` | start of the DLL, the game loop |
| `cv4_modhost/Cv4*.h` | the interfaces the DLL calls |
| `cv4_modhost/*.py` | Python 2.4, runs inside the game: the classes the mod's scripts expect from the original program |
| `cv4_engine/main.cpp` | window, input, the picture |
| `cv4_engine/live_hud.cpp` | draws what the scripts describe |
| `cv4_ipc/cv4_ipc.h` | the messages between the two |

For tests: `--load <save> --autostart startgame` goes straight into a saved game,
`--log <file>` names the log, `CV4_SAVE_DIR` keeps test saves away from your own, and
`SDL_AUDIO_DRIVER=dummy` is silent.

## Linux: building the engine

The engine builds as a native Linux program. (The host does not: see the next section.)
Tried on Ubuntu 26.04 (also inside WSL2).

Packages:

    sudo apt install build-essential clang cmake ninja-build pkg-config git curl \
        libsdl3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
        libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev libgl-dev \
        libvulkan-dev libasound2-dev libpulse-dev

Then, from the source tree:

    tools/get_deps_linux.sh       bgfx, niflib and the small FFmpeg: same versions as on Windows
    cv4_engine/build_linux.sh     the program, into build/linux

- Libraries and objects go to `~/cv4build` (`CV4_LINUX_BUILD` names another folder).
  Keep it on a Linux file system: under WSL the sources may be on a Windows drive
  (`/mnt/c/...`), where compiling would be slow.
- SDL3 is the distribution's (3.4, as in MSYS2). On a system without `libsdl3-dev`
  build SDL 3.4 from its source and let `pkg-config` find it.
- FFmpeg is built from the same source and with the same switches as on Windows and
  lies beside the program (`libav*.so.*`). `CV4_FFMPEG=system` for both scripts takes
  the distribution's `libavformat-dev libavcodec-dev libavutil-dev` instead; such a
  program plays the films too, but needs those packages where it runs.
- The shaders: if `cv4_engine/shaders/build` exists (made by `build.sh` on Windows, it
  holds the OpenGL and Vulkan forms too) it is used as it is; if not, the Linux build
  makes its own in `~/cv4build/shadergen`. It never writes into the source tree
  except `build/linux`.
- `build/linux` then holds `cv4_engine`, `data/`, `maps/`, `mods/` and the FFmpeg
  libraries: the engine's part of what `tools/make_release.sh` packs for Windows.

Run it:

    export CIV4_DIR="/path/to/Sid Meier's Civilization IV Beyond the Sword"
    build/linux/cv4_engine                                  # alone: the menu, waits for a host
    build/linux/cv4_engine --scene x.scene --shot x.png     # draws a saved scene, no host needed

What to know:

- Drawing is OpenGL (4.1 or later). Vulkan can be asked for: `--renderer vulkan` on the
  engine's command line, `CV4_RENDERER=vulkan` in the environment (it reaches an engine
  that the host starts), or `"VIDEO_RENDERER": "vulkan"` in the settings file. OpenGL
  is the default because a whole game was played with it; with Vulkan only single
  scenes were drawn (Mesa's software Vulkan under WSL2, and a real card on Windows).
- The Load Game page of the menu lists the folder the host saves into: the host says
  which (`--saves`), since under Wine that is Wine's Documents folder.
- X11 and Wayland both work (SDL chooses; `SDL_VIDEODRIVER=x11` or `wayland` forces one).
- Files taken out of the game's archives are kept in `~/.cache/cv4engine/_fpk_cache`
  (`XDG_CACHE_HOME` is respected), not beside the program as on Windows.
- The game's files are written for Windows: names differ in upper and lower case from
  what the data says. The engine looks such names up without regard to case
  (`nativePath`, and every `fopen` of the program goes through it).
- Under WSL2 the game's folder on `/mnt/c` is slow to read (the first picture of a
  scene takes minutes), and a folder that is a Windows mount point of another file
  system (a WinFsp volume, for example) cannot be entered from Linux at all.

## Linux: how the two programs talk

`cv4_modhost.exe` stays a Windows program on every system, because it loads the mod's
Windows DLL; on Linux it runs under Wine. `cv4_modhost/build.sh` makes two of them:
`cv4_modhost.exe` for the Windows package (the named pipe alone, no Winsock, none of the
Wine questions) and `cv4_modhost_wine.exe` for the Linux package (pipe and socket), which
`tools/make_release_linux.sh` puts into the package under the name `cv4_modhost.exe`.
What follows is about the second one. `cv4_engine` can be a native Linux program
(`cv4_engine/build_linux.sh`). A Windows named pipe does not reach a Linux program, so
there the two talk over a socket on 127.0.0.1 (`cv4_ipc/cv4_ipc_sock.c`; same messages).

- The host notices Wine by itself (the log says `running under Wine <version>`) and
  then uses the socket. It picks a free port and starts the engine with
  `--ipc tcp:127.0.0.1:PORT`; the engine listens there. On Windows nothing changes:
  the pipe, named after the engine's process.
- Under Wine the host starts a Linux engine if it finds one: `cv4_engine` (no `.exe`)
  beside itself, or `build/linux/cv4_engine` in the source tree; `--engine <file>`
  names another. Otherwise it starts `cv4_engine.exe`, also under Wine.
- A Linux engine gets every folder and file on its command line the way Linux knows
  it (Wine's own translation), and `--drives "C=/home/you/.wine/drive_c;Z=/"`. Paths
  that arrive later inside messages, and file names from the mod's data, go through
  `nativePath()` in `cv4_engine/platform.cpp`: drive letter, backslashes, and the
  right upper and lower case when the mod was careless about it (Windows does not
  care, Linux does).
- `CV4_IPC=tcp` or `CV4_IPC=pipe` in the host's environment forces one of the two,
  for tests. On Windows `CV4_IPC=tcp` runs the whole game over the socket.

To start by hand on Linux (the game's `Beyond the Sword` folder has to be on
`WINEPATH` for `msvcr71.dll` and `python24.dll`):

    export WINEPATH='Z:\path\to\Civilization IV\Beyond the Sword'
    wine cv4_modhost.exe 'Z:\path\to\Mods\Ashes of Erebus\Assets\CvGameCoreDLL.dll'

Tests of this part: `cv4_ipc/cv4_ipc_test.c` (the transport; one side may be Windows
or Wine and the other Linux) and `cv4_engine/tools/platform_test.cpp` (the paths).
