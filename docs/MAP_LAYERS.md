# Map layers and per-mod files

Status: for [issue #37](https://github.com/masaykh/cv4engine/issues/37). The first step
is built and comes with the release after 0.2.0: the files, the layer of plot effects,
`band`, `fog` (`visible`, `revealed`), `hides="FEATURES"`, `model` with `scale`, `effect`
and `height`. Still to come: `picture`, `tint`, `sound`, `fog="always"`, `switch`, other
names than `DefaultFeatureGraphics` in `art`, and `CyEngine().setPlotLayer`. This page
says what the engine does, and what a mod has to change for it. The short answer to the
second: nothing.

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

For layers that scripts want to fill by themselves there will also be
`CyEngine().setPlotLayer(layerName, plot, value)`. The original does not have this
call, so a script must guard it (`hasattr`).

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
  <Layer name="PLOT_EFFECTS" after="UNITS" switch="1">
    <Source plot="getPlotEffectType" count="getNumPlotEffectInfos" info="getPlotEffectInfo"/>
    <!-- any effect not named below: the look of its DefaultFeatureGraphics, over the units -->
    <Default band="overhead" art="feature:DefaultFeatureGraphics" fog="visible"/>
    <Value type="PLOT_EFFECT_FLAMES"        band="standing" hides="FEATURES"/>
    <Value type="PLOT_EFFECT_BLESSED_LANDS" band="ground"   fog="revealed"/>
    <Value type="PLOT_EFFECT_HAUNTED_LANDS" band="standing" fog="revealed"/>
    <Value type="PLOT_EFFECT_MIST"          band="overhead"/>
    <Value type="PLOT_EFFECT_SANDSTORM"     band="overhead" model="Art/Terrain/Features/Sandstorm/sandstorm.nif" scale="0.4"/>
  </Layer>
</MapLayers>
```

The values in this example show the form; the real ones are still to be chosen.

**Layer**

| | |
|---|---|
| `name` | its name; a file further down the reading order can change a layer of the same name |
| `order`, or `after` / `before` with another layer's name | its place in the stack |
| `switch="1"` | the player can turn it off and on; it is listed with the far view's layers |

**Source** names the script functions: `plot` on `CyPlot`, `count` and `info` on
`CyGlobalContext`. `info(i).getType()` gives the names used by `Value`.

**Default** and **Value** say how a value is drawn. `Value` is for one type, `Default`
for all others.

| | |
|---|---|
| `band` | `ground`: a picture laid on the terrain, under everything that stands. `standing`: a model on the plot, among the features and improvements. `overhead`: drawn over the units and see-through, for weather and fields of magic. Each effect chooses for itself. |
| `art="feature:TAG"` | the art of the feature that the info's tag `TAG` names (`DefaultFeatureGraphics`), as today |
| `model`, `scale` | a model of its own (`.nif`, with its `.kfm` if it has one) |
| `height` | for `overhead`: how many plots above the ground it is lifted (0.5 if not said) |
| `effect` | an entry of `CIV4EffectInfos.xml` |
| `picture` | a picture for the `ground` band |
| `tint="r,g,b,a"` | a colour over the plot |
| `fog` | `visible`: only on plots in sight (weather moves). `revealed`: also on plots seen before, dimmed. `always`. |
| `hides` | lower layers that are not drawn on a plot where this value is, e.g. `FEATURES` so that scrub does not stand in the flames |
| `sound` | a 3D sound script, heard near the plot |

**What "over" means.** Inside the `ground` band the pictures are painted strictly in the
order of the stack. In the `standing` band things have depth, so what is nearer hides
what is farther; the order decides which layer `hides` which. The `overhead` band is
drawn after the units. A layer's place in the stack therefore decides its place among
the layers of its own band, and the band decides the rest.

## For us: how it is built

1. A registry of layers in the engine, filled from the three files. The host sends, for
   each layer with a `Source`, its names and the plots that have a value; this replaces
   the plot-effect lines of today's plot snapshot (`E`, `X` in `cv4_ipc.h`) with general
   ones. The three bands; plot effects are the first layer to use them, and today's
   special case for them goes.
2. Own art (`model`, `effect`, `picture`, `tint`), `hides`, `fog`, the switch and its
   entry in the far view's list. `mods\<name>\menu_items.txt` replaces the `menu_items`
   folder (the old place is still read).
3. `CyEngine().setPlotLayer`. The built-in layers move onto the registry one at a time;
   until then they only have their place in the order.

What stays the engine's: how a band is drawn. What a file can say is which band, with
what art and under which rules.
