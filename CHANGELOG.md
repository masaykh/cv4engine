# Changelog

## 0.2.6

- **Antivirus false alarms on `cv4_modhost.exe`.** A few scanners flagged the host of
  0.2.5 by guesswork (for example "Wacatac.B!ml"). The programs now say what they are:
  both have version details, a manifest and an icon. The host of the Windows package no
  longer carries network code (it only ever used a named pipe there), no longer asks
  whether it runs under Wine and no longer asks Windows whether a debugger is attached;
  the Linux package has its own host with the socket. For developers: `--wait-debugger`
  is now released from the debugger (`ed cv4_modhost!g_cv4_debugger_go 1`).

## 0.2.5

Windows package and the experimental Linux package. Whoever builds from source has to run
`tools/get_deps.sh` (or `tools/get_deps_linux.sh`) again: niflib gets a one-line patch.

- Faster drawing with many units on screen: a model's unchanging mesh data is no longer copied every frame, standing models are re-posed 30 times a second (`VIDEO_ANIMATION_RATE`, 0 = every frame), and each animation clip's file is looked up once.
- The mod's own logs are no longer written into `cv4_modhost.log`. `LoggingEnabled = 1` in the settings writes each to its own file in a `Logs` folder; `LogDetail = 1` brings back the per-snapshot lines of both programs.
- The action buttons are tested in one call to the rules instead of one per action.
- During auto-play the host does not wait as for a human's turn and sends its snapshots a quarter as often.
- The engine no longer dies without a word when a model names a bone that is not there: freeing such a model read through the missing bone (the Mazatl commander of Ashes of Erebus; [#57](https://github.com/masaykh/cv4engine/issues/57)). Whoever builds from source has to run `tools/get_deps.sh` again (niflib gets a one-line patch).
- The engine writes into the log why it leaves its main loop, and on a fault the exception and the addresses of the call stack.
- Map scripts built on MapScriptTools work again: their library's own first initialisation was left out, so every step of the generation failed and maps came out without peaks, forests, deep ocean or the script's options ([#60](https://github.com/masaykh/cv4engine/issues/60), [#67](https://github.com/masaykh/cv4engine/issues/67)).
- A map script's options offer *Random*, as the original does unless the script says no ([#58](https://github.com/masaykh/cv4engine/issues/58)).
- A unit whose skin sits in the decal slot without a team colour picture under it is drawn with it (the Molemen module's units were white; [#59](https://github.com/masaykh/cv4engine/issues/59)).
- Plots the rules mark for the selection are drawn: the reach of a ranged unit, a city's work area, places recommended for a city ([#65](https://github.com/masaykh/cv4engine/issues/65)).
- Small pictures inside help texts are drawn: the unit type before a unit's name and its promotions under it ([#63](https://github.com/masaykh/cv4engine/issues/63)).
- `[ICON_...]` tags of a mod's own symbols are shown (the crime symbol of Ashes of Erebus; [#64](https://github.com/masaykh/cv4engine/issues/64)).
- A mod screen without any widget that stays with the interface no longer blocks the map, and gets the mouse's plot and clicks: the planning overlay of Ashes of Erebus on Alt+X ([#61](https://github.com/masaykh/cv4engine/issues/61)).
- Script functions that return nothing are no longer reported in the log as "not coercible".

## 0.2.4

Windows package only; the experimental Linux package stays at 0.2.3. Whoever builds
from source has to run `tools/get_deps.sh` again (bgfx is built with higher limits).

**New**

- The globe of the far view has its ice caps, lit as the original lights them, and the
  strategy layer works: *New line*, *New sign*, *Delete* and *Delete All Lines* draw on the
  map, in the player's colour, and are saved with the game ([#20](https://github.com/masaykh/cv4engine/issues/20)).
- On a round world the view goes no farther out than a tenth beyond where the globe fills
  the window from side to side, and shows only a strip of an ice cap beyond the map's edge.
- A rules DLL given to `cv4_modhost.exe` without `--root` brings its own mod's folder with
  it (before, the definitions of Ashes of Erebus were read for any DLL, which ended in
  damaged memory).

**Fixed**

- A second game in one session showed the flags and colours of the first game's players
  ([#50](https://github.com/masaykh/cv4engine/issues/50)).
- *Allow Debug Tools* in Game Details was not kept: the answer of a check box went to the
  wrong group ([#49](https://github.com/masaykh/cv4engine/issues/49)).
- A mod's scripts now hear what happens while the map is made, as in the original. In Ashes
  of Erebus the unique improvements get their names on the map, and the Ring of Carcer and
  the Bair of Lacuna their level limit ([#51](https://github.com/masaykh/cv4engine/issues/51), [#52](https://github.com/masaykh/cv4engine/issues/52)).
- The Civilopedia opened from the main menu shows its models ([#55](https://github.com/masaykh/cv4engine/issues/55)).
- The first screen with a picture whose folder is wrong in the mod's rules (the Civilopedia's
  improvements) stood still for several seconds ([#53](https://github.com/masaykh/cv4engine/issues/53)).
- In a long game with much art new pictures and models were no longer drawn (units in plain
  colours, buttons without pictures): the renderer's room for 4096 pictures was used up. It
  is 16384 now, and the log says how much is in use ([#48](https://github.com/masaykh/cv4engine/issues/48)).
- When a game cannot be started, the message says where the fault was
  ([#54](https://github.com/masaykh/cv4engine/issues/54)).
- The test harness starts a save given with `--load` by itself.

## 0.2.3

**New**

- **Linux, experimental.** The engine is a native Linux program now, and the program
  that runs the game's rules works under Wine, so mods are used as they are. A package
  for 64-bit Linux is attached to this release, with `play.sh` and
  [LINUX.md](https://github.com/masaykh/cv4engine/blob/main/docs/LINUX.md). It has been
  played on one system only (Ubuntu 26.04 under WSL2, Wine 10.0): a new game, saving,
  loading, back to the menu. Reports are welcome.
- The two programs can talk over a local socket instead of the Windows pipe; they do
  so by themselves under Wine and with a Linux engine. On Windows nothing changes.
- The source has the Linux build (`tools/get_deps_linux.sh`,
  `cv4_engine/build_linux.sh`, `tools/make_release_linux.sh`) and the test harness
  (`tools/cv4test.py`, [TESTING.md](https://github.com/masaykh/cv4engine/blob/main/docs/TESTING.md)),
  which starts the programs, plays them like a person and takes pictures.
- The drawing program can be told which graphics interface to use (`--renderer`,
  `CV4_RENDERER`, the setting `VIDEO_RENDERER`): Direct3D 11 on Windows and OpenGL on
  Linux unless said otherwise.

**Fixed**

- The *RenderTest* map was missing from the list of maps in Custom Game with mods that
  show only their own maps.
- The first frames of a game drew the land with textures that were not there yet,
  which some graphics drivers do not forgive.
- An improvement or resource whose model is only an effect is placed with its size.

## 0.2.2

**New**

- Settings are kept in `cv4_settings.json`, for each mod: `default` holds them, and a
  part named after a mod holds only what is different for that mod (empty: played,
  nothing changed). Settings of the machine (screen, sound, mouse, clock) are written
  under `default`, the options of play and the last choices for a new game in the
  part of the mod you are in. The first run makes the file by itself from the
  `cv4_options.txt` of an earlier version and from the original's
  `CivilizationIV.ini` (screen, anti-aliasing, mouse scrolling, automatic saves,
  `CheatCode`); after that the `.ini` is not read again, so the cheat code is now
  `"CheatCode": "chipotle"` under `default`, or in one mod's part to have the testing
  keys in that mod only. See [PLAY.md](https://github.com/masaykh/cv4engine/blob/main/docs/PLAY.md). ([#39](https://github.com/masaykh/cv4engine/issues/39))
- A game that is not from Steam is found too: the disc, download and GOG editions
  where their installers say, and if the game is nowhere a window asks for its folder
  once. `play.cmd --choose-game` asks again.
- What is special about one mod is in a folder of its own, `mods\<mod>`: values
  (`mod.json`), its layers of the map, its menu entries, a script for what only code
  can mend. A folder can say which other mods it is for, so a whole family of mods
  shares one. Nothing about a single mod is left in the programs.
  See [mods/README.md](https://github.com/masaykh/cv4engine/blob/main/cv4_engine/mods/README.md).
- The compiled scripts (`.pyc`) no longer appear in the mod's and the game's folders:
  they are kept in `mods\<mod>\pyc`.
- Map layers, the rest ([#37](https://github.com/masaykh/cv4engine/issues/37)): a layer value can be a picture or a tint on the ground,
  can have a sound, can show on land never seen (`fog="always"`), and can take its
  look from any feature, improvement or effect; a layer can be switched off and on
  by the player in the far view; scripts can fill a layer themselves with
  `CyEngine().setPlotLayer(layer, plot, value)`; the original's own ten layers can be
  hidden, switched and moved from a mod's file.
  See [MAP_LAYERS.md](https://github.com/masaykh/cv4engine/blob/main/docs/MAP_LAYERS.md).
- A map script of the engine, *RenderTest*, for every mod and the game itself: every
  terrain, feature, resource, improvement and unit once, a city for every
  civilization with all its buildings, on a map just large enough. For checking how
  things are drawn. In the game's Python: `RenderTest.where('UNIT_WARRIOR')`.
- A picture that is there but cannot be drawn, and a model's part whose texture is
  missing, are shown purple, as in the original, and the log names the file.

**Fixed**

- Plot effects are drawn over roads, improvements, trees, city buildings and units
  on their plot; before, roads and leaves were painted on top of them. ([#47](https://github.com/masaykh/cv4engine/issues/47))
- Forests, jungles and other woods fill their plots and join up; only the north-west
  quarter of each plot had trees. Evergreen and snowy forests show their own trees
  (every forest was drawn leafy). ([#44](https://github.com/masaykh/cv4engine/issues/44))
- Parts of unit models were missing: the head and wings of Condatis, the wings of the
  Blood Dragon, the horns of the Dawn Dragon, the props of Lurker and Swarmling. Six
  improvements were not drawn at all for the same reason (Abbey, Priory, Fortified
  Abbey, Remnants of Patria, Carnivean's Camp). ([#43](https://github.com/masaykh/cv4engine/issues/43))
- Fire and other effects that are part of a unit's model have their size (the Pyre
  Zombie burns); units that are an effect and nothing else are played as one (the
  Severed Soul). ([#43](https://github.com/masaykh/cv4engine/issues/43), [#46](https://github.com/masaykh/cv4engine/issues/46))
- Glows on resources and improvements are drawn: mana glows in its colour. ([#45](https://github.com/masaykh/cv4engine/issues/45))
- An improvement or resource whose model is only an effect (the smoke, ash) is shown.
- A random civilization or leader was the same in every game. ([#40](https://github.com/masaykh/cv4engine/issues/40))
- A player who comes to life in the middle of a game (Minister Koun) had no border.
  ([#42](https://github.com/masaykh/cv4engine/issues/42))
- Custom Game: a map script's own options could stay away for good when the first
  answer about them was lost; the screen asks again now. ([#41](https://github.com/masaykh/cv4engine/issues/41))

**Known**

- A screen full of forest is drawn about a tenth slower than before.
- A layer value's sound has not been heard by anyone yet; the switch of an original
  layer in the far view has not been looked at.
- Not tried with Caveman2Cosmos and Rhye's and Fall since the changes to forests,
  model parts and settings.

## 0.2.1

**New**

- The map is a stack of layers, and a mod's own plot data is one more layer in it: the
  plot effects of *Ashes of Erebus* are the first. Which effect is drawn on the ground,
  standing on its plot or over the units, with what model or effect, and what it hides
  on its plot, is said in a file, not in the program. A mod has nothing to change for
  it. What is special about one mod now lives in `mods\<its folder>` beside the
  program. See [MAP_LAYERS.md](https://github.com/masaykh/cv4engine/blob/main/docs/MAP_LAYERS.md). ([#37](https://github.com/masaykh/cv4engine/issues/37))
- The globe: far out, a map that wraps east to west (or north to south) rolls up, with
  stars behind it and the clouds' shadows on it, once the game knows the world is
  round, as in the original. A click on it centres the view there. ([#20](https://github.com/masaykh/cv4engine/issues/20))
- The layers of the far view draw what the mod's rules say: units, resources, culture,
  trade and religion, as colours over the land and signs on the plots, with the
  choices of each layer (food, luxuries, ...). The resource and unit signs of the near
  view are the same ones. The strategy layer can only be chosen so far. ([#20](https://github.com/masaykh/cv4engine/issues/20))
- The view can be turned with the mod's keys (*Ashes of Erebus*: Ctrl+Left and
  Ctrl+Right by an eighth, Shift+Left and Shift+Right by a little). Zooming out stops
  where the original stops.
- A sleeping or fortified group shows the white light beside its flag.

**Fixed**

- Parts of a model that should turn to the camera did not: the cloud of the Wandering
  Castle of the Eternal Blizzard was a pale band of flat sheets, the glow of Sirona's
  Beacon a few stripes. ([#24](https://github.com/masaykh/cv4engine/issues/24))
- A plot effect replaces the plot's own feature (scrub, oasis) instead of standing in
  it; effects are dimmed on land that is known but not in sight; storms and blizzards
  have their shadow on the ground; a screen full of effects no longer loses some.
  ([#31](https://github.com/masaykh/cv4engine/issues/31))
- The scroll bars of the city screen's lists were not drawn. ([#19](https://github.com/masaykh/cv4engine/issues/19))
- The options window in a game: the same size on every tab, Restore Defaults and Exit
  side by side, the sound tab with upright sliders as in the original. ([#36](https://github.com/masaykh/cv4engine/issues/36))
- The globe button beside the small map said that the globe view is not there. ([#20](https://github.com/masaykh/cv4engine/issues/20))
- Trait screen: a name meant for the program was printed over the list. ([#3](https://github.com/masaykh/cv4engine/issues/3))

**Known**

- Spinning the globe with the arrow keys or by dragging has not been tried much; the
  globe has no ice caps and no light of its own yet.
- Whether flames, mist and sandstorm look as in the original is still open: pictures
  of them from the original game are welcome. ([#31](https://github.com/masaykh/cv4engine/issues/31))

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
