# Changelog

## 0.1.2

**New**

- `--console`, for `play.cmd` and `cv4_modhost.exe`: a console window with the
  messages of the 32-bit half as they come. They still go to the log file too.

**Fixed**

- No console window beside the game. Messages are in `cv4_modhost.log` and
  `cv4_engine.log`, as before.
- `play.cmd` also starts where other tools named `find` come first on the path.

## 0.1.1

**New**

- *Caveman2Cosmos* is supported. Tested with build **v45.BETA.8901** (SVN revision
  11689, 1 December 2026): new game, saving and loading, city screen, research,
  advisors, diplomacy with trade, and 324 turns played by the computer. Not working
  yet: graphs and lines on some screens, and the options of the mod's own map script
  in the game setup. Not tested: sound, WorldBuilder, hot seat, late eras, space maps.

**Fixed**

- Units walk from plot to plot in a new game. They jumped to the new place until the
  game had been saved and loaded.
- Enter ends the turn when no unit waits for orders, orders of several turns go on,
  and Shift+Enter ends the turn at once.
- The game setup offers no more players than the rules allow.
- The main menu finds a background picture that is packed in an archive. It was white.
- The mod's scripts get mouse buttons and events with the numbers of the original.

**Changed**

- W, A, S and D are the game's own order keys now. The arrow keys move the camera.

## 0.1.0

First public version.
