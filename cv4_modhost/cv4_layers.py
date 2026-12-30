# cv4_layers.py - the map's layers that come from a mod's own plot data.
#
# docs/MAP_LAYERS.md: a layer names the script functions that tell which of its
# values is on a plot. The files are read in this order, and a layer named in an
# earlier one is not taken from a later one:
#   <mod>/Cv4MapLayers.xml                 the mod's own, if it brings one
#   <program>/mods/<mod>/map_layers.xml    ours for that mod (source: cv4_engine/mods)
# The engine reads the same files for how each value is drawn; here only the
# <Source> of each layer matters. Python 2.4 without an XML module: the few
# attributes are picked out by pattern.
import os, re

_cache = {}

def folder():
    """Our folder for the mod that runs, or ''."""
    import Cv4Env
    # The host has found it (Cv4ModQuirks.h): by the mod's name, or by a folder that
    # says it applies to this mod too.
    return getattr(Cv4Env, 'quirks_dir', '').replace('\\', '/')

def _files():
    import Cv4Env
    out = [Cv4Env.mod_root + '/Cv4MapLayers.xml']
    if os.environ.get('CV4_MAP_LAYERS'): out.append(os.environ['CV4_MAP_LAYERS'])     # for tests: in the place of ours
    elif folder(): out.append(folder() + '/map_layers.xml')
    for d in ('/data/', '/../data/', '/../cv4_engine/data/'):                        # the original's layers
        if os.path.isfile(Cv4Env.host_dir + d + 'map_layers.xml'): out.append(Cv4Env.host_dir + d + 'map_layers.xml'); break
    return [p for p in out if os.path.isfile(p)]

def _attrs(text): return dict(re.findall(r'([\w.]+)="([^"]*)"', text))

def _read():
    """Each layer once, in file order, as a dictionary: name, plot, count, info (the
    <Source>'s functions, '' without one), switch, label, button, and what is shown on
    plots the player has not revealed: always (the <Default>'s fog is "always") and
    fog (type -> is "always", for each <Value> that says its own)."""
    key = tuple(_files())
    if key in _cache: return _cache[key]
    found = []; seen = {}
    for p in key:
        try: text = open(p).read().replace('\r', '')
        except IOError: continue
        text = re.compile(r'<!--.*?-->', re.S).sub('', text)
        for head, close, body in re.compile(r'<Layer\b([^>]*?)(/?)>(?:(?<=/>)|(.*?)</Layer>)', re.S).findall(text):
            a = _attrs(head); name = a.get('name', '')
            if not name or name in seen: continue
            seen[name] = 1
            one = {'name': name, 'plot': '', 'count': '', 'info': '', 'always': False, 'fog': {},
                   'switch': a.get('switch', '0') in ('1', 'true'), 'label': a.get('label', ''), 'button': a.get('button', ''),
                   'hidden': a.get('hidden', '0') in ('1', 'true')}
            if not close:
                m = re.search(r'<Source\b([^>]*?)/?>', body)
                if m:
                    src = _attrs(m.group(1))
                    for k in ('plot', 'count', 'info'): one[k] = src.get(k, '')
                m = re.search(r'<Default\b([^>]*?)/?>', body)
                if m: one['always'] = _attrs(m.group(1)).get('fog') == 'always'
                for v in re.findall(r'<Value\b([^>]*?)/?>', body):
                    v = _attrs(v)
                    if v.get('type') and v.get('fog'): one['fog'][v['type']] = v['fog'] == 'always'
            found.append(one)
    _cache[key] = found
    return found

def sources(C):
    """For the plot snapshot: [index, function(plot) -> value, {values met}, name, info
    function, the layer] for each layer whose plot function the mod really has."""
    out = []
    try:
        i = 0
        for one in _read():
            if one['plot'] and hasattr(C.CyPlot, one['plot']):
                out.append([i, (lambda p, f=one['plot']: getattr(p, f)()), {}, one['name'], one['info'], one])
                i += 1
        import cv4_layer_push; cv4_layer_push.sources(out, _read())     # layers that scripts fill: setPlotLayer
    except: pass
    return out

def unrevealed(lay):
    """The layers of sources() with a value that is shown on plots the player has not
    revealed (fog="always"). Only for these the snapshot asks such plots at all."""
    return [one for one in lay if one[5]['always'] or True in one[5]['fog'].values()]

def always(one, v, gc):
    """Is value v of this layer shown on a plot the player has not revealed?"""
    try:
        known = one[5].setdefault('_types', {})
        if v not in known: known[v] = getattr(gc, one[4])(v).getType()
        return one[5]['fog'].get(known[v], one[5]['always'])
    except: return False

def names(write, lay, gc):
    """The lines that name the layers and the values met: 'L index NAME', 'T layer value TYPE'.
    Then, for every layer the player can switch, 'S NAME 0|1': is it shown."""
    for one in lay:
        i, used, name, info = one[0], one[2], one[3], one[4]
        write('L %d %s\n' % (i, name))
        get = getattr(gc, info, None)
        for v in used.keys():
            t = str(v)
            try:
                if get is not None: t = get(v).getType()
            except: pass
            t = one[5].get('_pushed', {}).get(v, t)                     # a layer that scripts fill has its own names
            write('T %d %d %s\n' % (i, v, t))
    switch_lines(write)

def switch_lines(write):
    try:
        for one in switches(): write('S %s %d\n' % (one['name'], shown(one['name'])))
    except: pass

# ---- layers the player can switch (switch="1") --------------------------------
# The choice is a line LAYER_<NAME> 0|1 among the player's settings (cv4_options);
# the engine reads the same line when it starts and is told with the plot snapshot.
def switches():
    try: return [one for one in _read() if one['switch']]
    except: return []

def shown(name):
    try:
        import cv4_options
        off = [one for one in _read() if one['name'] == name and one.get('hidden')]      # hidden="1": off until switched on
        return int(str(cv4_options.OTHER.get('LAYER_' + name, off and '0' or '1')).strip() != '0')
    except: return 1

def show(name, on):
    import cv4_options
    cv4_options.put('LAYER_' + name, int(bool(on)))
