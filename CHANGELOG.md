# Changelog

## 0.2.0

Most of this release answers the reports on GitHub; each line names its issue. Thank you for them.

**New**

- The path of a move is shown while the right mouse button is held, with the number
  of turns; the units go where the button is let go. Clicks count when the button
  comes up again, as in the original. ([#1](https://github.com/masaykh/cv4engine/issues/1), [#7](https://github.com/masaykh/cv4engine/issues/7))
- Middle mouse button: centre on the selected unit, or leave the city screen. Both
  buttons held: drag the map. The mouse at the edge of the screen scrolls it (in a
  window only with "Mouse at the Edge Scrolls in a Window", Options, Other). ([#9](https://github.com/masaykh/cv4engine/issues/9), [#10](https://github.com/masaykh/cv4engine/issues/10))
- Far view: the camera tilts as it rises, clouds come in, the mod's globe buttons and
  its list of resource layers appear, and the globe button beside the small map goes
  there and back. The globe itself is still missing. ([#20](https://github.com/masaykh/cv4engine/issues/20))
- Event log (Ctrl+Tab) with the messages and fight reports of the game. ([#2](https://github.com/masaykh/cv4engine/issues/2))
- Plot effects of *Ashes of Erebus* (flames, mist, haunted and blessed lands, storms)
  and features that are clouds (blizzard) are drawn. ([#31](https://github.com/masaykh/cv4engine/issues/31), [#24](https://github.com/masaykh/cv4engine/issues/24))
- The red ring under enemy units on your land; lights beside a unit's flag, one for
  each unit of the stack; the game's own mouse pointer. ([#8](https://github.com/masaykh/cv4engine/issues/8), [#5](https://github.com/masaykh/cv4engine/issues/5), [#27](https://github.com/masaykh/cv4engine/issues/27))
- City bars as the original has them: the capital's star, and the row of signs above
  (defence, trade, religions, occupation). ([#13](https://github.com/masaykh/cv4engine/issues/13), [#6](https://github.com/masaykh/cv4engine/issues/6))
- The small map shows the terrain's colours, ice, cities, each player's land and the
  frame of the view. ([#22](https://github.com/masaykh/cv4engine/issues/22))
- Options in a game: all four tabs, with tabs and columns as in the original. New
  there: the speed of Quick Moves (units walk 2, 3 or 5 times as fast, or jump). ([#36](https://github.com/masaykh/cv4engine/issues/36), [#15](https://github.com/masaykh/cv4engine/issues/15))
- Testing keys, when `CheatCode = chipotle` stands in the original's
  `CivilizationIV.ini`: Ctrl+Z shows the whole map, and the mod's own keys work
  (*Ashes of Erebus*: Ctrl+Shift+Z auto play, Ctrl+Shift+X one turn).
- Ctrl+A, Ctrl+C, Ctrl+X and Ctrl+V in text boxes. ([#18](https://github.com/masaykh/cv4engine/issues/18))

**Fixed**

- A game starts faster, and the opening film comes at once instead of some seconds
  after the map: looking for the game's scripts in over two hundred folders took most
  of that time.
- Build Route (and every order given by a click in a mode, such as paradrop or a
  targeted spell) only moved the units. ([#1](https://github.com/masaykh/cv4engine/issues/1))
- Keys that a mod's scripts ask for (letters, function keys, the number pad) were not
  recognised.
- Selecting units of different kinds together (Shift) offers the orders of all of them. ([#5](https://github.com/masaykh/cv4engine/issues/5))
- The list of a plot's units stood in the middle of the screen instead of above the
  order buttons; clicks on it in the city screen chose the wrong unit. ([#5](https://github.com/masaykh/cv4engine/issues/5))
- Units keep looking the way they went. ([#14](https://github.com/masaykh/cv4engine/issues/14))
- Exit to Main Menu led back to the page the game was set up on. ([#16](https://github.com/masaykh/cv4engine/issues/16))
- Diplomacy: the talk stands over the map; the lists of goods are a tree that folds,
  begin with "Tradeable Items" and have their heads in capitals; the lists also show
  when a leader makes a demand. ([#17](https://github.com/masaykh/cv4engine/issues/17), [#30](https://github.com/masaykh/cv4engine/issues/30), [#25](https://github.com/masaykh/cv4engine/issues/25), [#26](https://github.com/masaykh/cv4engine/issues/26))
- "What would you like to build" is the list at the side again, and its scroll bar
  works; so do the scroll bars of the city screen's lists. ([#29](https://github.com/masaykh/cv4engine/issues/29), [#19](https://github.com/masaykh/cv4engine/issues/19))
- Messages stand at the left with a dot before each; the research bar has its frame;
  yields on plots use the original's pictures (five of a kind become one large one). ([#28](https://github.com/masaykh/cv4engine/issues/28), [#21](https://github.com/masaykh/cv4engine/issues/21), [#32](https://github.com/masaykh/cv4engine/issues/32))
- Screens of the mod whose title and Exit were hidden under their own bars (traits).
  A mod's picture in its archive goes before the game's file of the same name
  (backgrounds of the finance, religion and corporation screens). ([#3](https://github.com/masaykh/cv4engine/issues/3), [#4](https://github.com/masaykh/cv4engine/issues/4))
- Icebergs are one sheet instead of a quarter of each plot; houses of a city were
  drawn as shadows; a whirlpool no longer has a dark patch round it. ([#23](https://github.com/masaykh/cv4engine/issues/23), [#11](https://github.com/masaykh/cv4engine/issues/11))
- A picture that a mod names but does not have (the smoke of the WorldBuilder's plot
  effects) is looked for by its file name ([#33](https://github.com/masaykh/cv4engine/issues/33))
- Custom Game: the leader's column is the wide one and names the traits; the random
  good, neutral and evil leaders of *Ashes of Erebus* stand right below Random. ([#12](https://github.com/masaykh/cv4engine/issues/12), [#34](https://github.com/masaykh/cv4engine/issues/34))

**Known**

- Turning the view, the globe, and what the culture, trade and religion layers of
  the far view should draw are not there yet.

## 0.1.3

**Fixed**

- Maps of the mod's own scripts, such as ErebusContinent in *Ashes of Erebus*, came out
  as plain grassland. New in 0.1.2: scripts could not print text with other than
  plain letters.
- The buttons beside the minimap work: grid, yields, resources, unit icons, bare map and
  scores. The globe view is still missing.
- The unit statistics button (the trophy) opens its screen.
- `cv4_modhost.log` is complete also when the program hangs or is ended from outside.

**Changed**

- Custom Game and Hot Seat: the leader comes before the civilization. All leaders can
  be chosen, and choosing one selects their civilization. For a leader of several
  civilizations the list offers those; "Random" there brings all back.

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
