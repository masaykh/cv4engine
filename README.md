# cv4engine

An open engine for **Sid Meier's Civilization IV: Beyond the Sword**. It takes the
place of the game's own program: it loads the unmodified rules (`CvGameCoreDLL.dll`),
Python scripts, XML and art of the game you own, or of a mod, and does the rest
itself - window, 3D map, interface, sound, films, saving.

It plays *Beyond the Sword* and large mods such as *Ashes of Erebus*, *Rhye's and
Fall of Civilization* and *Caveman2Cosmos*. What changed between versions is in
[CHANGELOG.md](CHANGELOG.md). This is a hobby project in an early state; expect rough edges.

> **You need your own installed copy of the game.** Nothing of it is included here or
> in the releases: no art, sound, text, scripts or program files.

## Play

1. Install Civilization IV: Beyond the Sword (the Steam version is the one tested).
2. Download the zip from [Releases](../../releases) and unpack it anywhere. There is
   no installer and it needs no administrator rights.
3. Start `play.cmd`.

More in [docs/PLAY.md](docs/PLAY.md): choosing a mod, keys, saves, settings, problems.
For makers of mods: [docs/MAP_LAYERS.md](docs/MAP_LAYERS.md), the map's layers and the files for single mods.
On Linux (experimental): [docs/LINUX.md](docs/LINUX.md). Testing: [docs/TESTING.md](docs/TESTING.md).

## What works

- the map: terrain, rivers, coasts, water, fog of war, borders, cities, improvements
- units with their animations, battles and effects
- the mod's own interface, advisors, Civilopedia, pop-ups, options, WorldBuilder
- diplomacy, trading, leaders in 3D
- saves in the original format, scenarios, hot seat, replays, Hall of Fame
- music, sounds, films

Not there yet: network games. Windows only so far; the drawing half uses portable
libraries, but the rules DLL is a 32-bit Windows file.

## How it is built

Two programs talk through a named pipe:

| | |
|---|---|
| `cv4_modhost` (32-bit) | Loads the rules DLL and Python 2.4, gives them the interfaces they expect from the original program, runs the mod's interface scripts. |
| `cv4_engine` (64-bit) | Window, drawing, sound, films: SDL3, bgfx, Dear ImGui, niflib, FFmpeg. |

`cv4_ipc` is the protocol between them. To build it yourself see
[docs/BUILD.md](docs/BUILD.md).

## Where the code comes from

This is an independent implementation. It contains no code from the original program,
from Firaxis' SDK or from Microsoft's runtime. Three parts (path finding, the archive
reader and the stack probe) were written by a separate author from a written
description only.

The rest is **not** a strict two-team clean room, and we do not want to suggest that
it is: how the original behaves was learned from the published SDK and mod sources, the
game's data files, traces of its drawing calls and, for a few rules, by examining the
program itself. What was learned is behaviour, file formats and interfaces; the code
that follows them was written for this project. Details, and the interface definitions
a builder has to supply, are in [docs/PROVENANCE.md](docs/PROVENANCE.md).

## Licence

[Apache License 2.0](LICENSE). Libraries keep their own licences, see
[THIRD_PARTY.md](THIRD_PARTY.md).

Civilization is a trademark of Take-Two Interactive Software. This project is not
connected with or endorsed by Take-Two, 2K or Firaxis Games.
