# cv4_layer_push.py - layers of the map that a mod's scripts fill themselves:
#
#   CyEngine().setPlotLayer(layerName, plot, value)        (docs/MAP_LAYERS.md)
#   CyEngine().setPlotLayer(layerName, x, y, value)
#   CyEngine().getPlotLayer(layerName, plot)   and   clearPlotLayer(layerName)
#
# A layer of a layer file that has no <Source plot="..."> gets its values from
# these calls. `value` is the type of one of its <Value type="..."> lines (or any
# other name: it is drawn as the <Default> says), or a number; -1 or None takes
# the value off the plot. The host keeps the values, per plot, until a script
# changes them or the game ends, and sends them with the plot snapshot exactly as
# those of a layer with a <Source> (cv4_layers.py asks here). They are not part of
# a save: a script sets them again when a game is loaded, as it must for anything
# else it only shows. Python 2.4.
import re, sys

_values = {}        # layer -> {(x, y): value}
_types = {}         # layer -> [type names]; a value is its place in the list
_cache = {}
_said = {}

def _log(s):
    try: sys.stderr.write("[layers] %s\n" % s); sys.stderr.flush()
    except: pass

def _once(s):
    if s not in _said: _said[s] = 1; _log(s)

def _attrs(text): return dict(re.findall(r'([\w.]+)="([^"]*)"', text))

def _declared():
    """What the layer files say: {layer: [its <Source>'s plot function or '', its
    <Value> types in the file's order, is it one of the original's layers]}. As
    everywhere, a layer named in an earlier file is not taken from a later one."""
    import cv4_layers
    files = cv4_layers._files()
    key = tuple(files)
    if _cache.get('key') == key: return _cache['layers']
    out = {}
    for p in files:
        try: text = open(p).read().replace('\r', '')
        except IOError: continue
        text = re.compile(r'<!--.*?-->', re.S).sub('', text)
        own = p.replace('\\', '/').lower().endswith('/data/map_layers.xml')
        for head, close, body in re.compile(r'<Layer\b([^>]*?)(/?)>(?:(?<=/>)|(.*?)</Layer>)', re.S).findall(text):
            name = _attrs(head).get('name', '')
            if not name or name in out: continue
            plot = ''; types = []
            m = re.search(r'<Source\b([^>]*?)/?>', body)
            if m: plot = _attrs(m.group(1)).get('plot', '')
            for v in re.findall(r'<Value\b([^>]*?)/?>', body):
                t = _attrs(v).get('type', '')
                if t and t not in types: types.append(t)
            out[name] = [plot, types, own]
    _cache['key'] = key; _cache['layers'] = out
    return out

def _names(layer):
    if layer not in _types:
        d = _declared().get(layer)
        if d is None: _types[layer] = []
        else: _types[layer] = list(d[1])
    return _types[layer]

def _xy(where):
    """A CyPlot, or (x, y)."""
    if isinstance(where, (tuple, list)):
        if len(where) != 2: raise TypeError("a plot is a CyPlot or (x, y)")
        return int(where[0]), int(where[1])
    if where is None or not hasattr(where, 'getX'): raise TypeError("a plot is a CyPlot or (x, y)")
    if hasattr(where, 'isNone') and where.isNone(): return -1, -1
    return int(where.getX()), int(where.getY())

def _on_map(x, y):
    try:
        import CvPythonExtensions as C
        m = C.CyMap()
        return 0 <= x < m.getGridWidth() and 0 <= y < m.getGridHeight()
    except: return x >= 0 and y >= 0

def _split(a, n, what):
    """(plot, rest...) from (plot, ...) or (x, y, ...)."""
    if len(a) == n: return _xy(a[0]), a[1:]
    if len(a) == n + 1: return (int(a[0]), int(a[1])), a[2:]
    raise TypeError(what)

def _number(layer, value):
    if value is None: return -1
    if isinstance(value, basestring):
        value = str(value).strip()
        if not value or value == '-1' or value.upper() == 'NONE': return -1
        names = _names(layer)
        if value not in names: names.append(value)
        return names.index(value)
    if isinstance(value, (int, long)): return max(-1, int(value))
    raise TypeError("a value is a type name, a number, or None")

def set(layer, *a):
    """setPlotLayer. True if the layer took the value. A layer with a <Source> of its
    own, and the original's layers, do not take values from scripts."""
    layer = str(layer)
    (x, y), rest = _split(a, 2, "setPlotLayer(layerName, plot, value) or setPlotLayer(layerName, x, y, value)")
    d = _declared().get(layer)
    if d is None: _once("setPlotLayer: no layer file names %s: its values are kept, but nothing says how to draw them" % layer)
    elif d[0]:
        _once("setPlotLayer: %s has a <Source> of its own (%s): not set by scripts" % (layer, d[0])); return False
    elif d[2]:
        _once("setPlotLayer: %s is one of the map's own layers: not set by scripts" % layer); return False
    v = _number(layer, rest[0])
    if not _on_map(x, y): return False
    at = _values.setdefault(layer, {})
    if v < 0:
        if (x, y) in at: del at[(x, y)]
    else: at[(x, y)] = v
    return True

def get(layer, *a):
    """getPlotLayer: the type on the plot, the number if it has no name, -1 if none."""
    layer = str(layer)
    (x, y), rest = _split(a, 1, "getPlotLayer(layerName, plot) or getPlotLayer(layerName, x, y)")
    v = _values.get(layer, {}).get((x, y), -1)
    names = _names(layer)
    if 0 <= v < len(names): return names[v]
    return v

def clear(layer=None):
    """clearPlotLayer: all values of one layer; without a name, of all."""
    if layer is None: _values.clear()
    elif str(layer) in _values: del _values[str(layer)]

def sources(out, read):
    """For cv4_layers.sources(): one more entry, in its form, for each layer scripts
    have filled. `read` is cv4_layers._read(): what the files say of each layer."""
    said = {}
    for one in read: said[one['name']] = one
    layers = _values.keys(); layers.sort()
    for name in layers:
        at = _values[name]
        if not at: continue
        one = {'name': name, 'plot': '', 'count': '', 'info': '', 'always': False, 'fog': {},
               'switch': False, 'label': '', 'button': ''}
        one.update(said.get(name, {}))
        named = {}
        names = _names(name)
        for i in range(len(names)): named[i] = names[i]
        one['_types'] = named           # what cv4_layers.always() looks a value's type up in
        one['_pushed'] = named          # and cv4_layers.names()
        out.append([len(out), (lambda p, d=at: d.get((p.getX(), p.getY()), -1)), {}, name, '', one])
    return out
