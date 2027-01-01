# cv4_saves.py - saving and loading: the windows, file names and automatic saves,
# and the names on the map (CyEngine's signs), which are part of a save.
#
# The files are the original's own format, in its own folder. Ours have their own
# names where the original would replace a file by itself (automatic, quick).
# The host writes and reads them: _cv4ui.save() / restart(). Python 2.4.
import os, sys, time
import cv4_popup
import _cv4ui as U

EXT = '.CivBeyondSwordSave'
SAVE, LOAD, QUICK, AUTO, FIRST = 1, 2, 4, 8, 16        # as in Cv4SaveRequests.h
OURS = 'Cv4_AutoSave_'
BAD = '\\/:*?"<>|\t\r\n'
LOG = [None]
_told = [None]          # what to say once the file is written

def log(s):
    if LOG[0]: LOG[0]("saves: " + s)

def _C():
    import CvPythonExtensions as C
    return C

def say(t, color="COLOR_WHITE"):
    import cv4_hud_live as L
    L.say(8, _C().CyGlobalContext().getInfoTypeForString(color), cv4_popup.text(t)); U.dirty()

def oops(where):
    import traceback
    log("%s: %s" % (where, traceback.format_exc()[-700:]))

# ---- windows -----------------------------------------------------------------
class Window(cv4_popup.CyPopup):
    """done(result, button) after it closed; button None is OK."""
    first = 1          # also in front of the DLL's own questions
    def __init__(self, title, done):
        cv4_popup.CyPopup.__init__(self)
        self.done = done; self.setHeaderString(title)
    def finish(self, r, p):
        try: self.done(r, p)
        except: oops('window')
    def cancel(self, t):
        self.addButton(t); self.escape = len(self.parts) - 1; self.no = self.parts[-1]
    def open(self, ok):
        """In front of everything: the player asked for it just now."""
        for q in cv4_popup.QUEUE:
            if isinstance(q, Window): cv4_popup.QUEUE.remove(q); break
        self.ok = ok; self.serial = cv4_popup.next_serial()
        cv4_popup.QUEUE.insert(0, self)
        U.dirty()

def ask(title, body, yes, then, no=None):
    def done(r, p):
        if p is not None and p is not w.no: then()
        elif no: no()
    w = Window(title, done)
    w.setBodyString(body); w.addButton(yes); w.cancel("Cancel"); w.open(False)

# ---- files -------------------------------------------------------------------
def folder(sub=""):
    d = U.save_dir()
    if sub: d = os.path.join(d, sub)
    if not os.path.isdir(d): os.makedirs(d)
    return d

def filename(name):
    """Typed text as a file name, or '' if nothing usable is left."""
    s = u"".join([c for c in cv4_popup.text(name) if c not in BAD and ord(c) >= 32]).strip(u" .")
    try: s = s.encode('mbcs')
    except: s = s.encode('ascii', 'replace')
    return s.replace('?', '_')[:100]

def default_name():
    """Turns are named as shown on screen, one more than the game counts."""
    C = _C(); g = C.CyGame()
    me = C.CyGlobalContext().getPlayer(g.getActivePlayer())
    return u"%s Turn_%04d" % (cv4_popup.text(me.getName()), g.getGameTurn() + 1)

def ours(path):
    """Is it a save of this mod?"""
    try:
        f = open(path, 'rb'); b = f.read(64); f.close()
        return b[:4] == '\x2e\x01\0\0' and b[8:8 + ord(b[4])] == U.mod_name()
    except: return False

def listing():
    """(time, path, name) of what can be loaded, newest first."""
    out = []; top = U.save_dir()
    for sub in ('', 'auto', 'quick'):
        d = top
        if sub: d = os.path.join(top, sub)
        try: names = os.listdir(d)
        except OSError: continue
        for n in names:
            p = os.path.join(d, n)
            if n.lower().endswith(EXT.lower()) and ours(p):
                out.append((os.stat(p).st_mtime, p, n[:-len(EXT)]))
    out.sort(); out.reverse()
    return out

# ---- what the player asks for ------------------------------------------------
def write(path, told):
    _told[0] = told
    U.save(path)

def save_window(name=None):
    def done(r, p):
        if p is not None: return
        n = filename(r.getEditBoxString(0))
        if not n:
            save_window(); say("That name can't be used for a file.", "COLOR_RED"); return
        path = os.path.join(folder(), n + EXT)
        go = lambda: write(path, "Game saved: %s" % n)
        if os.path.exists(path): ask("Replace this save?", "%s already exists." % n, "Replace", go)
        else: go()
    w = Window("Save Game", done)
    w.setBodyString("Name of the save:")
    w.createEditBox(name or default_name(), 0); w.setEditBoxMaxCharCount(60, 60, 0)
    w.cancel("Cancel"); w.open(True)

def not_loaded():
    """Nothing was loaded. When the game is over, its last question (one more
    turn, main menu, load) was used up by coming here: ask it again."""
    C = _C()
    if C.CyGame().getGameState() != C.GameStateTypes.GAMESTATE_OVER: return
    info = cv4_popup.CyPopupInfo()
    info.setButtonPopupType(C.ButtonPopupTypes.BUTTONPOPUP_EXTENDED_GAME)
    info.addPopup(C.CyGame().getActivePlayer())

def load_window():
    files = listing()[:500]
    def done(r, p):
        if p is None or p is w.no: not_loaded()
        else: load(files[p.id])
    w = Window("Load Game", done)
    if not files: w.setBodyString("There are no saves of this mod yet.")
    for t, path, name in files:
        w.addButton(u"%s   (%s)" % (cv4_popup.text(name), time.strftime("%Y-%m-%d %H:%M", time.localtime(t))))
    w.cancel("Cancel"); w.open(False)

def load(f):
    ask("Load Game", u"Load %s?\nWhat you did since your last save is lost." % cv4_popup.text(f[2]),
        "Load", lambda: U.restart(f[1]), not_loaded)

def quick_path(): return os.path.join(folder('quick'), 'Cv4_QuickSave' + EXT)

def quick_load():
    p = quick_path()
    if os.path.exists(p): load((0, p, "the quick save"))
    else: say("There is no quick save yet.", "COLOR_RED")

def auto(first):
    every = U.setting("AutoSaveInterval", 4); keep = U.setting("MaxAutoSaves", 5)
    turn = _C().CyGame().getGameTurn()
    if every <= 0 or keep <= 0 or (not first and turn % every): return
    d = folder('auto')
    # Only files with our own prefix are ever removed.
    old = [(os.stat(os.path.join(d, n)).st_mtime, n) for n in os.listdir(d)
           if n.startswith(OURS) and n.endswith(EXT)]
    old.sort()
    for t, n in old[:max(0, len(old) - keep + 1)]: os.remove(os.path.join(d, n))
    name = OURS + "Turn_%04d" % (turn + 1)
    if first: name = OURS + "Start_Turn_%04d" % (turn + 1)
    write(os.path.join(d, name + EXT), None)

def asked(what):
    """Called between ticks with what was asked for since."""
    try:
        if what & (AUTO | FIRST): auto(what & FIRST)
        if what & QUICK: write(quick_path(), "Quick save done")
        if what & SAVE: save_window()
        if what & LOAD: load_window()
    except: oops('asked')

def before():
    """The mod's scripts put away what they want saved."""
    try:
        import CvEventInterface
        CvEventInterface.onEvent(('OnPreSave', 0, 0, 0, 0, 0, 0))
        r = CvEventInterface.onEvent(('OnSave', 0, 0, 0, 0, 0, 0))
        if isinstance(r, str) and r: log("the scripts' own string is not kept: %d bytes" % len(r))
    except: oops('before')

def after(ok):
    try:
        if not ok: say("The game could NOT be saved. Is the disk full or the file in use?", "COLOR_RED")
        elif _told[0]: say(_told[0])
        _told[0] = None
    except: oops('after')

# ---- signs and landmarks -----------------------------------------------------
def signs():
    out = []
    for l in U.signs().split(u'\n'):
        f = l.split(u'\t', 4)
        if len(f) == 5: out.append([int(f[0]), int(f[1]), int(f[2]), int(f[3]), f[4]])
    return out
def keep(l):
    U.signs(u'\n'.join([u"%d\t%d\t%d\t%d\t%s" % tuple(s) for s in l]).encode('utf-8'))
def put(x, y, player, t):
    l = [s for s in signs() if s[0] != 0 or (s[1], s[2], s[3]) != (x, y, player)]      # kind 1: a line of the strategy layer (cv4_globe.py)
    t = cv4_popup.text(t).replace(u'\n', u' ').replace(u'\t', u' ')
    if t: l.append([0, x, y, player, t])
    keep(l)

class CySign(object):
    def __init__(self, s): self.s = s
    def getPlot(self): return _C().CyMap().plot(self.s[1], self.s[2])
    def getPlayerType(self): return self.s[3]
    def getCaption(self): return self.s[4]

class NiPoint3(object):
    def __init__(self, x=0.0, y=0.0, z=0.0):
        self.x, self.y, self.z = float(x), float(y), float(z)

def plot_point(plot):
    # CyPlot.getPoint returns a class only the original's EXE knows: the
    # middle of the plot, 180 units to a plot, 0 in the middle of the map.
    import CvPythonExtensions as C
    m = C.CyMap()
    return NiPoint3((plot.getX() + 0.5 - m.getGridWidth() * 0.5) * 180.0,
                    (plot.getY() + 0.5 - m.getGridHeight() * 0.5) * 180.0)

OTHER = [None]
FAR = [False]       # the engine shows its far view (it says so: ui farview)
class CyEngine(object):
    def isGlobeviewUp(self): return FAR[0]
    def toggleGlobeview(self):
        import cv4_hud_live
        cv4_hud_live.far_view(not FAR[0])
    def triggerEffect(self, effect, point):
        import _cv4ui
        _cv4ui.effect(int(effect), int(round(point.x)), int(round(point.y)))
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return getattr(OTHER[0](), n)
    def addSign(self, plot, player, t): put(plot.getX(), plot.getY(), int(player), t)
    def removeSign(self, plot, player): put(plot.getX(), plot.getY(), int(player), u"")
    def addLandmark(self, plot, t): put(plot.getX(), plot.getY(), -1, t)
    def removeLandmark(self, plot): put(plot.getX(), plot.getY(), -1, u"")
    def getNumSigns(self): return len([s for s in signs() if s[0] == 0])
    def getSignByIndex(self, i):
        l = [s for s in signs() if s[0] == 0]
        if 0 <= i < len(l): return CySign(l[i])
        return None
    def clearSigns(self): keep([])
    def addLandmarkPopup(self, plot, *a):
        import cv4_worldbuilder
        cv4_worldbuilder.landmark_popup(plot)
    # Coloured plots and outlined areas.
    def addColoredPlotAlt(self, x, y, style, layer, color, alpha=1.0):
        import cv4_worldbuilder
        cv4_worldbuilder.mark('plot', layer, x, y, color)
    def clearColoredPlots(self, layer):
        import cv4_worldbuilder
        cv4_worldbuilder.unmark('plot', layer)
    def fillAreaBorderPlotAlt(self, x, y, layer, color, alpha=1.0):
        import cv4_worldbuilder
        cv4_worldbuilder.mark('area', layer, x, y, color)
    def clearAreaBorderPlots(self, layer):
        import cv4_worldbuilder
        cv4_worldbuilder.unmark('area', layer)
    # Layers of the map that scripts fill themselves (docs/MAP_LAYERS.md). The original
    # has no such calls: a script asks hasattr(CyEngine(), 'setPlotLayer') first.
    def setPlotLayer(self, layer, *plot_and_value):
        import cv4_layer_push
        return cv4_layer_push.set(layer, *plot_and_value)
    def getPlotLayer(self, layer, *plot):
        import cv4_layer_push
        return cv4_layer_push.get(layer, *plot)
    def clearPlotLayer(self, layer=None):
        import cv4_layer_push
        cv4_layer_push.clear(layer)

def install(C, logger):
    LOG[0] = logger
    C.CyPlot.getPoint = plot_point
    if not hasattr(C, 'NiPoint3'): C.NiPoint3 = NiPoint3
    if C.CyEngine is not CyEngine:
        OTHER[0] = C.CyEngine
        old = C.CyEngine
        C.CyEngine = CyEngine
        for m in sys.modules.values():
            if m is not None and getattr(m, 'CyEngine', None) is old and m is not sys.modules.get('cv4_mapenv'):
                m.CyEngine = CyEngine

def started(loaded):
    """Names a map script gave while the map was made."""
    if loaded:
        try:
            import CvPythonExtensions as C
            U.map_script(str(C.CyMap().getMapScriptName()))      # for a new map in this game
        except: log("no map script: %s" % (sys.exc_info()[1],))
    m = sys.modules.get('cv4_mapenv')
    if m and not loaded:
        for x, y, p, t in getattr(m, 'SIGNS', []): put(x, y, p, t)
    if loaded: walls()
    log("%d signs on the map, folder %s" % (len(signs()), U.save_dir()))

def walls():
    """The Great Walls of the spell Sanctuary. The save has its remaining turns,
    which scripts cannot read; but changing them by 0 makes the DLL take the
    wall down if there are none."""
    if not hasattr(_C().CyPlayer, 'changeSanctuaryTimer'): return       # AoE's spell
    gc = _C().CyGlobalContext()
    for i in range(gc.getMAX_PLAYERS()):
        p = gc.getPlayer(i)
        if p is None or not p.isAlive(): continue
        c = p.getCapitalCity()
        if c is None or c.isNone(): continue
        U.wall(c.getX(), c.getY())
        p.changeSanctuaryTimer(0)
