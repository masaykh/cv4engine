# Map layers and per-mod files

Status: for [issue #37](https://github.com/masaykh/cv4engine/issues/37). The first step
came with 0.2.1: the files, the layer of plot effects, `band`, `fog` (`visible`,
`revealed`), `hides="FEATURES"`, `model` with `scale`, `effect` and `height`. The second
step is built and comes with the release after it: `picture`, `tint`, `sound`,
`fog="always"`, `art` with three kinds, and `switch` with `label` and `button`. Of
`hides` only `FEATURES` is understood so far. The third step is built too: `CyEngine().setPlotLayer`
for layers that scripts fill, and the original's own layers following the stack's
order, `hidden` and `switch`. This page says what the
engine does, and what a mod has to change for it. The short answer to the second:
nothing.

## The idea

Everything on a plot belongs to a layer: terrain, rivers, routes, features,
improvements, resources, cities, units. The layers form a stack, and each is drawn over
the ones before it. The original program has this stack built in and a mod cannot add
to it, which is why *Ashes of Erebus* shows its plot effects (flames, mist, haunted and
blessed lands, storms) by passing them off as features.

In cv4engine the stack is a list in a data file. A mod's own kind of plot data becomes
one more layer in it, with its place in the stack, its own pictures and its own rules.

## What a mod has to change

| You want | Change in the mod |
|---|---|
| Plot effects to show as they do today | none |
| A plot effect drawn over the units, or under them, or on the ground | none: a line in the engine's file for the mod (below) |
| Another model, effect or picture for a plot effect, not borrowed from a feature | none: the same file |
| A new plot effect | add it as you do now, with `<DefaultFeatureGraphics>`; it shows at once, with that feature's look, until the engine's file says otherwise |
| A layer for other plot data of your own | none if a script can already ask a plot for it (see "Where the values come from"); otherwise expose one function to Python |
| To keep the mod's layer list in the mod, not in the engine | optional: ship the file yourself (see "Where the files are") |

Nothing here changes how the mod runs in the original program. The original never reads
these files. Keep `<DefaultFeatureGraphics>` and the code behind it: the original needs
them, and cv4engine uses the tag as the look of any effect its own file does not name.

## Where the files are

What is special about one mod lives in the engine's folder, not in the mod:

```
cv4engine\
  data\map_layers.xml                    the original's layers; every mod starts from this
  mods\Ashes of Erebus\map_layers.xml    what this mod adds or changes
  mods\Ashes of Erebus\menu_items.txt    (today: menu_items\Ashes of Erebus.txt)
```

The folder under `mods` has the name of the mod's folder in `Beyond the Sword\Mods`.
Everything the engine needs to know about one mod and cannot learn from the mod's own
files goes there. A mod without a folder gets the defaults.

A mod may bring the same files itself, as `Cv4MapLayers.xml` in its own folder (the way
`Cv4MenuItems.txt` works today). The mod's file is read first, then the engine's file
for that mod, then the defaults; a layer or value named in an earlier file wins. This
is for mods that want to own these settings. It is never required.

## Where the values come from

For each plot the engine needs one number per layer: which effect, if any. It gets it
by calling a function that the mod's rules already offer to scripts. For plot effects:

- `CyPlot.getPlotEffectType()` - the effect on a plot, -1 for none
- `CyGlobalContext.getNumPlotEffectInfos()` and `getPlotEffectInfo(i).getType()` - the
  names

*Ashes of Erebus* has all three. A layer for other data names its own functions in the
same way. If the data cannot be asked for from Python yet, exposing a `CyPlot` function
that returns it is the one change the mod's DLL needs; the engine needs no other.

### Layers that scripts fill

A layer without a `<Source>` gets its values from the mod's scripts:

```xml
<Layer name="OMENS" after="IMPROVEMENTS">
  <Default band="ground" tint="0.6,0.1,0.7,0.35"/>
  <Value type="OMEN_COMET" tint="1,0.8,0.2,0.5"/>
</Layer>
```

```python
engine = CyEngine()
if hasattr(engine, 'setPlotLayer'):                 # the original does not have it
    engine.setPlotLayer("OMENS", pPlot, "OMEN_COMET")
    engine.setPlotLayer("OMENS", iX, iY, "OMEN_DARK")   # any name: drawn as <Default> says
    engine.setPlotLayer("OMENS", pPlot, -1)             # or None: takes it off the plot
```

| | |
|---|---|
| `setPlotLayer(layerName, plot, value)` | `plot` is a `CyPlot` or `(x, y)`; `x, y` may also be given as two numbers. `value` is a type name or a number (a number `n` is the `n`-th `<Value>` of the layer, counted from 0). Returns `True` if the layer took it. |
| `getPlotLayer(layerName, plot)` | the type on the plot (the number, if it has no name), `-1` for none |
| `clearPlotLayer(layerName)` | takes all values of the layer off the map |

A value stays on its plot until a script changes it. Like everything else on the map
it is shown on the plots the player has revealed, under the `fog` rule of its value.
A layer with a `<Source>`, and the original's own layers, do not take values from
scripts (`setPlotLayer` returns `False`).

**The values are not part of a save.** A new game and a loaded game start without
any. A script that uses such a layer sets its values again in `onLoadGame`, from its
own data, as it does for everything else it only shows.

## The layers file

```xml
<MapLayers>
  <!-- data\map_layers.xml: the built-in layers, lowest first -->
  <Layer name="TERRAIN"      order="0"/>
  <Layer name="GROUND"       order="100"/>   <!-- flood plains and other pictures on the ground -->
  <Layer name="RIVERS"       order="200"/>
  <Layer name="ROUTES"       order="300"/>
  <Layer name="FEATURES"     order="400"/>
  <Layer name="IMPROVEMENTS" order="500"/>
  <Layer name="RESOURCES"    order="600"/>
  <Layer name="CITIES"       order="700"/>
  <Layer name="UNITS"        order="800"/>
  <Layer name="SIGNS"        order="900"/>
</MapLayers>
```

```xml
<MapLayers>
  <!-- mods\Ashes of Erebus\map_layers.xml -->
  <Layer name="PLOT_EFFECTS" after="UNITS" switch="1" label="TXT_KEY_PEDIA_CATEGORY_PLOT_EFFECT">
    <Source plot="getPlotEffectType" count="getNumPlotEffectInfos" info="getPlotEffectInfo"/>
    <!-- any effect not named below: the look of its DefaultFeatureGraphics, over the units -->
    <Default band="overhead" art="feature:DefaultFeatureGraphics" fog="visible"/>
    <Value type="PLOT_EFFECT_FLAMES"        band="standing" hides="FEATURES"/>
    <Value type="PLOT_EFFECT_BLESSED_LANDS" band="ground"   fog="revealed" picture="Art/Terrain/Blessed.dds"/>
    <Value type="PLOT_EFFECT_HAUNTED_LANDS" band="ground"   fog="revealed" tint="0.6,0.1,0.8,0.5" sound="AS3D_HAUNTED"/>
    <Value type="PLOT_EFFECT_MIST"          band="overhead"/>
    <Value type="PLOT_EFFECT_SANDSTORM"     band="overhead" model="Art/Terrain/Features/Sandstorm/sandstorm.nif" scale="0.4"/>
  </Layer>
</MapLayers>
```

The values in this example show the form; the real ones are still to be chosen.

### The original's layers in a mod's file

A mod's file may name one of the original's ten layers to change three things about
it. Nothing else of them can be changed here: their art is the game's own.

```xml
<Layer name="RESOURCES" hidden="1"/>            <!-- not drawn -->
<Layer name="SIGNS" switch="1"/>                <!-- the player can turn it off and on -->
<Layer name="GROUND" after="RIVERS"/>           <!-- another place in the stack -->
```

| Layer | What it is, and what `hidden` or the switch takes away |
|---|---|
| `TERRAIN` | the land and the sea. Always drawn. |
| `GROUND` | flood plains and other features that are a picture on the ground |
| `RIVERS` | the rivers |
| `ROUTES` | roads and railways |
| `FEATURES` | forests, jungle, ice, and the features that are played (storms, mists) |
| `IMPROVEMENTS` | fields, cottages, mines and their buildings; the marks of a worked plot |
| `RESOURCES` | the resources, wild and grown |
| `CITIES` | the cities with their buildings, walls and name bars |
| `UNITS` | units with their flags, shadows, health bars and effects |
| `SIGNS` | the names written on the map |

A hidden layer is only not shown: the game's rules do not change, and the plot's
help text still names what is there. `hidden="1"` together with `switch="1"` is a
layer that starts switched off and that the player can turn on. A mod's own layer
can be `hidden` in the same way.

A line like these says only what it changes; the layer keeps its place in the stack
unless the line gives one (`order`, `after`, `before`).

**Layer**

| | |
|---|---|
| `name` | its name; a file further down the reading order can change a layer of the same name |
| `order`, or `after` / `before` with another layer's name | its place in the stack |
| `switch="1"` | the player can turn it off and on; it is listed with the far view's layers |
| `hidden="1"` | not drawn; with `switch="1"`: switched off until the player turns it on |
| `label` | with `switch`: the layer's name for the player, a text key (`TXT_KEY_...`) or plain text; the layer's `name` if not said |
| `button` | with `switch`: the style of its button in the far view's row, one of the theme's (`Button_HUDGlobe..._Style`); the interface script's usual small button if not said |

A layer with a switch gets one more button in the row of layers beside the far view's
minimap. Its list has one line, the label, in the colour of a chosen option while the
layer is shown; a click on the line turns the layer off or on. The choice is kept with
the player's settings for the mod (`LAYER_<name>`, 0 or 1).

**Source** names the script functions: `plot` on `CyPlot`, `count` and `info` on
`CyGlobalContext`. `info(i).getType()` gives the names used by `Value`. `xml` is the
file with the values' entries, below `Assets/XML` (`Terrain/CIV4PlotEffectInfos.xml` if
not said); `art` looks its tags up there.

**Default** and **Value** say how a value is drawn. `Value` is for one type, `Default`
for all others.

| | |
|---|---|
| `band` | `ground`: a picture laid on the terrain, under everything that stands. `standing`: a model on the plot, among the features and improvements: what stands in front of it covers it, and it covers the roads and whatever is behind it. `overhead`: drawn over all that is on its plot (roads, improvements, trees, city buildings, units), for mists, weather and fields of magic. Each effect chooses for itself. |
| `art="kind:TAG"` | the look that the tag `TAG` of the value's own entry names. Three kinds: `feature:` (the tag names a `FEATURE_...`: that feature's model), `improvement:` (an `IMPROVEMENT_...`: its model, standing still), `effect:` (an `EFFECT_...` of `CIV4EffectInfos.xml`). If the entry has no such tag, the word is taken as the name itself: `feature:FEATURE_FLAMES`. `art="none"`: no model. Not said: `feature:DefaultFeatureGraphics` |
| `model`, `scale` | a model of its own (`.nif`, with its `.kfm` if it has one) |
| `height` | for `overhead`: how many plots above the ground it is lifted (0.5 if not said). `0` leaves it on the ground, where its art puts it: right for a mist, which the plot effects of *Ashes of Erebus* use |
| `effect` | an entry of `CIV4EffectInfos.xml` |
| `picture` | a picture laid flat on the plot's ground, its top to the north. A path as the game writes them (`Art/...`); the mod's file is taken first, then the base game's, loose or packed. How see-through it is comes from the picture |
| `tint="r,g,b,a"` | a colour over the plot's ground, each part from 0 to 1. With a `picture` the picture is multiplied by it. Alone it fades out towards a neighbour that does not have the same value, so that a field of plots is one patch |
| `fog` | `visible`: only on plots in sight (weather moves). `revealed`: also on plots seen before, dimmed. `always`: also on plots the player has never seen; the game is only asked about such plots for layers that have a value with this rule |
| `hides` | lower layers that are not drawn on a plot where this value is, e.g. `FEATURES` so that scrub does not stand in the flames |
| `sound` | a 3D sound script (`AS3D_...`), heard on and on while the view is within three plots of a plot with the value; of several plots the nearest sounds. Silent where the map's other sounds are (far up, on a screen) |

`model`, `effect` and `art` are tried in this order: the first one said is the look.
`picture` and `tint` lie on the ground in every band. In the `ground` band a value
with a picture or a tint shows only that; in the other two its model stands on it.

**What "over" means.** Inside the `ground` band the pictures are painted strictly in the
order of the stack. In the `standing` band things have depth, so what is nearer hides
what is farther; the order decides which layer `hides` which. The `overhead` band is
drawn after the units. A layer's place in the stack therefore decides its place among
the layers of its own band, and the band decides the rest.

Exactly, for those who place a layer:

- **Painted in the order of the stack** (the `ground` band): flood plains (`GROUND`),
  rivers (`RIVERS`), the flat pieces of ice (`FEATURES`), of fields and farms
  (`IMPROVEMENTS`, with the crops of `RESOURCES`) and of cities (`CITIES`), and every
  `ground` value of a mod's layer: its picture, its colour, or its model or effect
  laid on the land. `after="TERRAIN"` puts a colour under the rivers,
  `after="RIVERS"` over them and under the fields, `after="CITIES"` over all of
  these. Moving one of the original's layers moves it here too. The borders of the
  nations are painted just under `ROUTES`.
- **By depth, not by the stack** (the `standing` band): everything that is a model.
  Trees, improvements, resources, cities, units and also roads are solid things in
  space; the nearer one covers the farther one whatever the stack says, and their
  see-through parts (leaves, glass, the road's edge) are drawn after all ground
  pictures. A `standing` value of a mod's layer is see-through art with depth: it
  is drawn after the models and their see-through parts, the farthest first, so it
  lies over a road and over what is behind it, and a tree or a house in front of
  it covers it. So a picture on the ground can never lie over a road or a tree, and
  `after=` does not move a standing layer in front of another: its `band` and its
  place on the map do.
- **After all that stands** (the `overhead` band): drawn after the units and every
  standing effect; among overhead layers, in the order of the stack. Here the art's
  own rule counts as in the original: a shape that its model marks "no depth test"
  (the puffs of a mist) is drawn over everything on the plot, in front of it or
  behind; its other shapes keep their depth. Lifted by `height`, a model also
  comes to stand over the units by its place in space.
- **Always last**: what the interface marks on the map (the selection ring, unit
  shadows, health bars, the lights by the flags), and, drawn over the finished
  picture, the names on the map and the cities' bars. `SIGNS` can be hidden but not
  moved under something.
- **Not in the order at all**: the terrain is first and the sea and its waves have
  their own place; a layer cannot be put under the land or between sea and shore.

## For us: how it is built

1. A registry of layers in the engine, filled from the three files. The host sends, for
   each layer with a `Source`, its names and the plots that have a value; this replaces
   the plot-effect lines of today's plot snapshot (`E`, `X` in `cv4_ipc.h`) with general
   ones. The three bands; plot effects are the first layer to use them, and today's
   special case for them goes.
2. Own art (`model`, `effect`, `picture`, `tint`, `art`), `sound`, `fog`, the switch and
   its entry in the far view's list. Built. `mods\<name>\menu_items.txt` replaces the
   `menu_items` folder (the old place is still read).
3. `CyEngine().setPlotLayer` (built: the host keeps the values and sends them as it
   sends those of a `<Source>`). The built-in layers on the registry (built): each
   asks the registry whether it is shown, and everything see-through on the map is
   drawn in an order that comes from the registry: the place in the stack for the
   ground band, one common place for what stands, the place in the stack again for
   the overhead band.

What stays the engine's: how a band is drawn. What a file can say is which band, with
what art and under which rules.
