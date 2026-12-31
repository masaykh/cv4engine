# cv4engine on Linux (experimental)

This package is **experimental**. It has been played from the menu through a new game,
saving and loading, but on one system only (Ubuntu 26.04 under WSL2, Wine 10.0, drawing
in software), and never by a player on a Linux desktop of their own. Expect faults,
and please report them: https://github.com/masaykh/cv4engine/issues

## What it is

Two programs work together:

- `cv4_engine`, a native Linux program: the window, the drawing, the sound, the menus.
- `cv4_modhost.exe`, a Windows program that runs under **Wine**. It loads the game's
  rules and a mod's rules as they are (they are Windows files), so mods need no change.

They talk to each other over a local socket. Nothing of the game is in the package:
you need *Civilization IV: Beyond the Sword* installed, as on Windows.

## What you need

- A 64-bit x86 Linux with glibc 2.43 or newer (the program was built on Ubuntu 26.04;
  on an older system build it yourself, see `docs/BUILD.md` in the source).
- OpenGL 4.1 or newer. X11 or Wayland.
- Wine with its 32-bit part. On Ubuntu:

      sudo dpkg --add-architecture i386 && sudo apt update
      sudo apt install wine wine32:i386

- The game. Steam installs the Windows game on Linux when Proton is switched on for it
  (the game's *Properties*, *Compatibility*); a copy of the game's folder from a Windows
  computer works too. The folder wanted is the one that contains `Beyond the Sword`.

## Start

Unpack the archive anywhere and run

    ./play.sh                                      Ashes of Erebus if installed, else Beyond the Sword
    ./play.sh bts                                  Beyond the Sword without a mod
    ./play.sh "Rhye's and Fall of Civilization"    a folder of Beyond the Sword/Mods
    ./play.sh /path/to/a/mod/folder                a mod that lies somewhere else

The game is looked for in the Steam libraries. If it is somewhere else, name its folder
once:

    echo "/path/to/Sid Meier's Civilization IV Beyond the Sword" > game_folder.txt

or for one start: `CIV4_DIR="/path/to/..." ./play.sh`.

The first start makes a Wine folder of its own (`~/.local/share/cv4engine/wine`;
`WINEPREFIX` names another) and takes a minute longer. A large mod takes a minute or
more to load each time. `PLAY.md` tells about keys, settings and saves: all of it holds
here too, with these differences:

- Saves are in Wine's Documents folder:
  `~/.local/share/cv4engine/wine/drive_c/users/<you>/Documents/My Games/Beyond the Sword/Saves`.
  `CV4_SAVE_DIR` (a Windows-style path, such as `Z:\home\you\saves`) names another.
- Settings (`cv4_settings.json`) and the logs (`cv4_modhost.log`, `cv4_engine.log`) are
  beside the programs.
- Drawing is OpenGL. `CV4_RENDERER=vulkan ./play.sh` tries Vulkan, which has drawn
  single pictures but has not been played with.
- Files unpacked from the game's archives are kept in `~/.cache/cv4engine`.

## Known

- Reading the game from a Windows drive under WSL2 (`/mnt/c/...`) is very slow: five
  minutes and more to the first picture. Keep the game on a Linux disk.
- File names: the game's data names its files without regard to upper and lower case.
  The programs look such names up either way, but not yet in every place; a game copied
  with changed case of folder names may miss art. Purple shapes and the lines
  `missing texture` in `cv4_engine.log` show it.
- No sound device is not an error: the game then plays silently.
- If the window stays black or the program ends at once, `cv4_engine.log` says which
  OpenGL was found; software drawing (no graphics driver) works but is slow.
- Not tried: Wine older than 10.0, Proton's own Wine, other mods than Ashes of Erebus,
  graphics cards' own drivers.
