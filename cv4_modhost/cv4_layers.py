# cv4_layers.py - the map's layers that come from a mod's own plot data.
#
# docs/MAP_LAYERS.md: a layer names the script functions that tell which of its
# values is on a plot. The files are read in this order, and a layer named in an
# earlier one is not taken from a later one:
#   <mod>/Cv4MapLayers.xml                 the mod's own, if it brings one
#   <program>/mods/<mod>/map_layers.xml    ours for that mod
# The engine reads the same files for how each value is drawn; here only the
# <Source> of each layer matters. Python 2.4 without an XML module: the few
# attributes are picked out by pattern.
import os, re

_cache = {}

def folder():
    """Our folder for the mod that runs, or ''."""
    import Cv4Env
    name = Cv4Env.mod_root.replace('\\', '/').rstrip('/').split('/')[-1]
    for base in (Cv4Env.host_dir + '/mods/', Cv4Env.host_dir + '/../mods/'):
        if os.path.isdir(base + name): return base + name
    return ''

def _files():
    import Cv4Env
    out = [Cv4Env.mod_root + '/Cv4MapLayers.xml']
    if folder(): out.append(folder() + '/map_layers.xml')
    return [p for p in out if os.path.isfile(p)]

def _read():
    """[(layer name, plot function, count function, info function)], in file order."""
    key = tuple(_files())
    if key in _cache: return _cache[key]
    found = []; seen = {}
    for p in key:
        try: text = re.sub(r'<!--.*?-->', '', open(p).read().replace('\r', ''), re.S)
        except IOError: continue
        text = re.compile(r'<!--.*?-->', re.S).sub('', text)
        for name, body in re.compile(r'<Layer\b[^>]*\bname="([^"]+)"[^>]*>(.*?)</Layer>', re.S).findall(text):
            if name in seen: continue
            seen[name] = 1
            m = re.search(r'<Source\b([^>]*)/?>', body)
            if not m: continue
            a = dict(re.findall(r'(\w+)="([^"]*)"', m.group(1)))
            if a.get('plot'): found.append((name, a['plot'], a.get('count', ''), a.get('info', '')))
    _cache[key] = found
    return found

def sources(C):
    """For the plot snapshot: [index, function(plot) -> value, {values met}] for each
    layer whose plot function the mod really has."""
    out = []
    try:
        i = 0
        for name, plot, count, info in _read():
            if hasattr(C.CyPlot, plot):
                out.append([i, (lambda p, f=plot: getattr(p, f)()), {}, name, info])
                i += 1
    except: pass
    return out

def names(write, lay, gc):
    """The lines that name the layers and the values met: 'L index NAME', 'T layer value TYPE'."""
    for i, fn, used, name, info in lay:
        write('L %d %s\n' % (i, name))
        get = getattr(gc, info, None)
        for v in used.keys():
            t = str(v)
            try:
                if get is not None: t = get(v).getType()
            except: pass
            write('T %d %d %s\n' % (i, v, t))
