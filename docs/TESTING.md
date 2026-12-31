# Testing: the harness

`tools/cv4test.py` starts the two programs, drives them like a player and reads back
what they say. It is how changes are checked without a person at the screen. Windows
only (it runs the Windows programs); Python 3.

    python tools/cv4test.py start --new 6 --wait game     a new game with 6 players
    python tools/cv4test.py state                         state, counters of errors, frames per second
    python tools/cv4test.py shot out.png                  a picture of the window
    python tools/cv4test.py hits --grep popup             what can be clicked, with its place
    python tools/cv4test.py click --name Exit             click a thing by its name
    python tools/cv4test.py click 640 360 ;  key Return ;  wheel -3 ;  look 12 8
    python tools/cv4test.py py "out(CyGame().getGameTurn())"     Python inside the live game
    python tools/cv4test.py wait screen --timeout 30
    python tools/cv4test.py video 5                       a film (needs ffmpeg: FFMPEG names it, or the PATH)
    python tools/cv4test.py stop

`python tools/cv4test.py -h` lists everything. What to know:

- Where things are: the game in `CIV4_DIR` (default: the usual Steam folder), MSYS2's
  `ucrt64\bin` in `CV4_UCRT` (default `C:\msys64\ucrt64\bin`): the engine needs its DLLs
  when it is run from the source tree.
- A session keeps everything it writes in its run folder (`--run`, default
  `build/cv4test`): logs, its own settings and saves, pictures. Your own settings and
  saves are never touched. One session at a time for each run folder.
- `--load SAVE`, `--script NAME` (map script of a new game), `--cheats`, `--env K=V`,
  `--options FILE`, `--host EXE` (test an unpacked release), `--stub` (a small stand-in
  for the engine: no window, for tests of the rules side).
- `start --new 2 --script RenderTest` gives the map with everything on it once
  (`cv4_engine/maps/RenderTest.py`); in the game `RenderTest.where('UNIT_WARRIOR')`
  tells the plot of a thing.
- While a session runs the real mouse is ignored in the engine's window, so tests
  repeat. Map clicks are blocked while a pop-up is open: `state` shows it.
- The engine's side is a folder it watches (`CV4_ENGINE_CONTROL`: lines in `cmd.txt`,
  answers in `ack.txt`), the game's side a file of Python the host runs. Both work on
  Linux too, by hand; the script itself does not drive a Linux session yet.
- `CV4_IPC=tcp` makes the two programs talk over the socket on Windows as well
  (`--env CV4_IPC=tcp`), `CV4_MISSING_TEXTURE=text` and `CV4_BAD_TEXTURE=N` make
  textures count as missing or unreadable, to see the purple marking.

Other small tests: `cv4_ipc/cv4_ipc_test.c` (the link between the programs, pipe and
socket, on Windows and Linux) and `cv4_engine/tools/platform_test.cpp` (paths on Linux).
