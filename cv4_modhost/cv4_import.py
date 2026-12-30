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
import sys, os, imp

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
        try: return imp.load_module(name, f, p, d)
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
        if path is not None or '.' in fullname: return None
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
