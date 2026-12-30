# cv4_import.py - quick answers to "where is module X".
#
# The game's scripts are looked for in every folder of three Python trees: over
# two hundred entries in sys.path. Python 2.4 tries half a dozen file names in
# each, so one import costs about a thousand file probes, and an import that is
# allowed to fail ("try: import X / except ImportError") costs them all: 1.7 s
# was measured for one miss, 7 s and more for loading the mod's interface.
#
# This finder lists each folder once and answers from that list. What it finds
# is loaded by Python's own imp functions from the one folder that has it, so
# the choice among package / .pyd / .py / .pyc and the letter-case check stay
# Python's. Anything it is not sure about (names with dots, built-in modules,
# entries of sys.path that are not plain folders) is left to the normal search.
#
# It also keeps the compiled scripts out of the game's folders. Python writes a
# .pyc beside every .py it imports: into the mod's folders and the game's own.
# Here a script is compiled by us and the result kept in our folder for the mod
# (<mods>/<mod>/pyc), one file for each script, named by the script and its
# folder and good as long as the script's time and size stay the same. A .pyc
# that is already beside a script is not used and not touched; a module that
# comes as .pyc only is loaded as before.
import sys, os, imp, marshal

CACHE = [None]          # the folder, '' when there is none to write to

def _cache_dir():
    if CACHE[0] is None:
        CACHE[0] = ''
        try:
            import Cv4Env
            d = (getattr(Cv4Env, 'quirks_dir', '') or getattr(Cv4Env, 'quirks_own', '')).replace('\\', '/')
            if d:
                d += '/pyc'
                if not os.path.isdir(d): os.makedirs(d)
                CACHE[0] = d
        except: pass
    return CACHE[0]

def _kept(path):
    d = _cache_dir()
    if not d: return ''
    folder, name = os.path.split(os.path.abspath(path))
    return '%s/%s.%08x.pyc' % (d, os.path.splitext(name)[0], hash(folder.lower().replace('\\', '/')) & 0xffffffffL)

def _code(path, f):
    """The compiled script: from our folder, or compiled now and put there."""
    st = os.stat(path)
    head = imp.get_magic() + '%020d%020d' % (long(st.st_mtime), st.st_size)
    kept = _kept(path)
    if kept:
        try:
            k = open(kept, 'rb')
            try:
                if k.read(len(head)) == head: return marshal.load(k)
            finally: k.close()
        except (IOError, EOFError, ValueError, TypeError): pass
    text = f.read().replace('\r\n', '\n').replace('\r', '\n')
    if text[-1:] != '\n': text += '\n'
    code = compile(text, path, 'exec')
    if kept:
        try:
            k = open(kept + '.part', 'wb'); k.write(head); marshal.dump(code, k); k.close()
            if os.path.exists(kept): os.remove(kept)
            os.rename(kept + '.part', kept)
        except (IOError, OSError): pass
    return code

def _run(name, path, f, package=None):
    """As imp.load_module for a script, without the .pyc beside it. None when
    we cannot (then Python's own way is taken)."""
    try: code = _code(path, f)
    except SyntaxError: raise
    except: return None
    m = sys.modules.get(name)
    fresh = m is None
    if fresh: m = imp.new_module(name); sys.modules[name] = m
    m.__file__ = path
    if package is not None: m.__path__ = [package]
    try: exec code in m.__dict__
    except:
        if fresh and sys.modules.get(name) is m: del sys.modules[name]
        raise
    return sys.modules[name]

_ENDS = {}
for _s in imp.get_suffixes(): _ENDS[_s[0].lower()] = 1


class _Missing(object):
    def load_module(self, name):
        raise ImportError("No module named %s" % name)


class _From(object):
    def __init__(self, found): self.found = found
    def load_module(self, name):
        if name in sys.modules: return sys.modules[name]
        f, p, d = self.found
        try:
            if d[2] == imp.PY_SOURCE:
                m = _run(name, p, f)
                if m is not None: return m
                f.seek(0)
            elif d[2] == imp.PKG_DIRECTORY:
                init = os.path.join(p, '__init__.py')
                if os.path.isfile(init):
                    g = open(init, 'U')
                    try: m = _run(name, init, g, p)
                    finally: g.close()
                    if m is not None: return m
            return imp.load_module(name, f, p, d)
        finally:
            if f: f.close()


class Finder(object):
    def __init__(self):
        self.path = None; self.where = {}; self.unsure = False; self.live = []

    def index(self):
        if self.path == sys.path: return
        self.path = list(sys.path); where = {}; self.unsure = False; self.live = []
        seen = {}
        for d in self.path:
            if d in seen: continue
            seen[d] = 1
            if not d or not os.path.isabs(d):
                self.live.append(d)                  # follows the current folder: asked each time
                continue
            try: names = os.listdir(d)
            except OSError:
                if os.path.exists(d): self.unsure = True     # an archive, or not readable
                continue
            for n in names:
                base, ext = os.path.splitext(n)
                if ext.lower() in _ENDS: k = base
                elif not ext: k = n                  # a folder: perhaps a package
                else: continue
                where.setdefault(k, []).append(d)
        self.where = where

    def find_module(self, fullname, path=None):
        if path is not None:
            # A module of a package: looked for where the package says, loaded by us.
            if not _cache_dir(): return None
            for d in path:
                try: return _From(imp.find_module(fullname.split('.')[-1], [d]))
                except ImportError: pass
            return None
        if '.' in fullname: return None
        if fullname in sys.builtin_module_names or imp.is_frozen(fullname): return None
        try: self.index()
        except: return None
        places = self.live + self.where.get(fullname, [])
        # In the order of sys.path, as Python would go.
        if self.live and len(places) > len(self.live):
            places = [d for d in self.path if d in places]
        for d in places:
            try: return _From(imp.find_module(fullname, [d or '.']))
            except ImportError: pass
        if self.unsure: return None
        return _Missing()


def install():
    """Once a process; safe to call again."""
    for f in sys.meta_path:
        if getattr(f, 'cv4_index', 0): return f
    f = Finder(); f.cv4_index = 1
    sys.meta_path.insert(0, f)
    return f
