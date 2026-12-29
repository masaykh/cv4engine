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
