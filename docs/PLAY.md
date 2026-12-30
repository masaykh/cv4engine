# Playing

## Start

`play.cmd` looks for the game in the Steam libraries of this computer.

    play.cmd                                       Ashes of Erebus if it is installed, else Beyond the Sword
    play.cmd bts                                   Beyond the Sword without a mod
    play.cmd "Rhye's and Fall of Civilization"     a folder of Beyond the Sword\Mods
    play.cmd Caveman2Cosmos
    play.cmd Caveman2Cosmos --console              with a window that shows the program's messages

The game is found by itself in the Steam libraries and where the disc, download and
GOG editions say they are installed. If it is none of these (a copied folder, another
shop), a window asks you for its folder the first time: choose the game's folder or its
`Beyond the Sword` folder. The choice is kept as `GameFolder` in `cv4_settings.json`;
`play.cmd --choose-game` asks again. You can also name it yourself, the folder that
contains `Beyond the Sword`:

    set "CIV4_DIR=D:\Games\Sid Meier's Civilization IV Beyond the Sword"
    play.cmd

The first start of a large mod takes half a minute or more, that of Caveman2Cosmos
longer: its pictures are unpacked once. Another mod can also be
chosen in the main menu under *Mods*.

## Why play.cmd and not the exe

The 32-bit half uses some files of the game: `msvcr71.dll`, `msvcp71.dll`,
`python24.dll`, `boost_python-vc71-mt-1_32.dll` and `zlib1.dll`. They are not ours to pass on, so
`play.cmd` puts the game's folder on the search path for this one start. Nothing is
copied and the installed game is not changed.

## Keys

The game's own keys work (Enter ends the turn when no unit waits for orders,
Shift+Enter ends it at once, F1 and up open the advisors, Esc the menu). Besides these:

| | |
|---|---|
| wheel | zoom |
| arrow keys | move the camera |
| middle mouse button | centre on the selected unit; leave the city screen |
| left and right button together | drag the map |
| right button held | shows the path; the units go where it is let go |
| Ctrl+Tab | event log |
| Ctrl / Shift + Left, Right | turn the view (keys of *Ashes of Erebus*) |
| the globe button beside the small map | the far view and back |
| click on the small map | go there |
| Ctrl+W | WorldBuilder (single player) |
| Shift+F5, Shift+F8 | quick save, quick load |
| Ctrl+S, Ctrl+L | save, load |
| F12 | screenshot, to `shots` beside the program |

## Saves and settings

Saves have the original format and go to the original's folder,
`Documents\My Games\Beyond the Sword\Saves`. Automatic and quick saves have names of
their own, so they do not replace those of the original game. Keep a copy of a save
that matters to you. `CV4_SAVE_DIR` names another folder.

Settings are in `cv4_settings.json` beside the program, kept for each mod:

```json
{
    "default": { "VIDEO_SIZE": "1280x720", "VOLUME_MUSIC": 12, "AutoSaveInterval": 4 },
    "Ashes of Erebus": { "QUICK_MOVES_SPEED": 5 },
    "Rhye's and Fall of Civilization": {}
}
```

- `default` holds the settings. A part named after a mod's folder holds only what is
  different for that mod; an empty one means the mod was played and changed nothing.
- What you change in the program is written for you: the settings of the machine
  (screen, sound, mouse, clock) under `default`, the options of play and your last
  choices for a new game in the part of the mod you are in.
- You can move a line by hand: a setting in a mod's part holds for that mod only,
  and stays there.
- The first time the program runs it makes the file from what you already have: the
  `cv4_options.txt` of an earlier version, and from the original's
  `CivilizationIV.ini` the screen mode and size, anti-aliasing, mouse scrolling, the
  automatic saves (`AutoSaveInterval`, `MaxAutoSaves`) and `CheatCode`. After that
  the `.ini` is not read again.

`"CheatCode": "chipotle"` under `default` turns on the testing keys, as in the
original: Ctrl+Z shows the whole map, and a mod's own testing keys work (in *Ashes of
Erebus* Ctrl+Shift+Z for auto play).

## Problems

- *Beyond the Sword was not found*: start `play.cmd --choose-game` and choose its
  folder, or set `CIV4_DIR` as above.
- The program writes `cv4_modhost.log` beside itself, and `cv4_modhost_crash.dmp` when
  it crashes. The log is what helps in a report. It contains folder names of your
  computer: look through it before you post it. Do not post the `.dmp`, which is a
  copy of the program's memory.
- A save belongs to the version of the mod it was made with, as in the original.
- Network games are not possible.
