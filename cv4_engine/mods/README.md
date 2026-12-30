# What is special about single mods

Everything the two programs need for one mod and for no other lives here, in a folder
with the name of the mod's folder in `Beyond the Sword\Mods`, and not in the code.
In a release this folder is `mods` beside the programs. A mod without a folder here
gets the usual behaviour; no file in a folder is required.

| File | Read by | What it says |
|---|---|---|
| `mod.json` | both programs | plain values in named parts, see below |
| `map_layers.xml` | both | the mod's own layers of the map: `docs/MAP_LAYERS.md` |
| `menu_items.txt` | cv4_modhost | entries of the mod's own for the menus |
| `host.py` | cv4_modhost | script run once the mod's scripts are loaded, for what only code can mend |
| `pyc\` | cv4_modhost | the mod's and the game's scripts, compiled: made by the program, may be deleted |

## Which folder a mod gets

1. The folder with the mod's name, if it has a `mod.json`.
2. Otherwise a folder whose `mod.json` says, in its part `applies_to`, that it is for
   this mod too: by `folders` (other names of the mod's folder, separated by `;`), or
   by `file` and `text` (a file of the mod that holds a text), which is how a whole
   family of mods is known. *Ashes of Erebus* is found that way under any name, and
   so are its relatives that have the demons as a civilization.
3. Otherwise the folder with the mod's name, with or without files.

cv4_modhost finds it and tells its scripts and cv4_engine.

Python writes a compiled copy beside every script it loads. Ours go to `pyc` here
and not into the mod's or the game's folders; nothing of ours is written there.

## mod.json

```json
{
    "applies_to": { "file": "Assets/XML/Civilizations/CIV4CivilizationInfos.xml", "text": "CIVILIZATION_DEMON" },
    "game": { "map_script": "ErebusContinent", "barbarian_players": 3, "experience_scale": 100 },
    "text_defines": { "MIST_FEATURE": "FEATURE_MIST" },
    "text_defines_of_a_save": { "ORC_CIVILIZATION": "CIVILIZATION_ORC" }
}
```

- `game.map_script`: the map script of a new game when nothing else was chosen.
- `game.barbarian_players`: how many players after the civilizations are not
  civilizations (1 where the file does not say and the rules give no hint).
- `game.experience_scale`: by what the rules multiply experience points (1 unless
  said).
- `text_defines`: values of the mod's GlobalDefines that are the name of a type but
  that its rules read as a number. Each is turned into the type's number before a
  game starts (-1 when there is no such type). The ones of the original game are in
  the code; here go the mod's own.
- `text_defines_of_a_save`: the same, for what a new game sets by itself and only a
  loaded save needs.

A new part or key is added in the code that needs it and written down here.
