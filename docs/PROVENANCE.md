# Where the code comes from

**Written for this project:** everything in `cv4_engine`, `cv4_modhost`, `cv4_ipc` and
`tools`. `third_party` holds two libraries under their own licences.

**Written from a description only.** Earlier versions of three parts came from, or were
modelled on, code under other licences. They were removed, and their replacements
written by a separate author (an AI agent, like much of this code) who worked from a
written description of the behaviour and had no access to any earlier source:

- `cv4_modhost/cv4_pathfinder.*`: path finding
- `cv4_engine/fpk_archive.*`: reader for the game's archives
- `cv4_modhost/cv4_chkstk.S`: the stack probe the compiler calls

**How the behaviour of the original is known:**

- the SDK that Firaxis published for modders, and the published source of mods: which
  functions the DLL offers and expects, and what it does with the answers;
- the XML, Python, theme and model files of the installed game;
- recordings of the original's drawing calls, and pictures of its screens;
- examination of the original program for a few rules that are visible nowhere else,
  such as the order of its start and when a city's sounds are heard.

So the authors of most parts have seen material of the original. This is a
reimplementation that copies no code, not a clean room in the strict sense.

**What a builder supplies and nobody may publish from here:** the SDK's headers, the
Toolkit 2003 headers, and what the build makes from them (`cv4_modhost/gen`, `build`).

**For contributors:** do not paste code from the SDK, mods, decompilers or projects
under the GPL. Describe what you found and write it new.
