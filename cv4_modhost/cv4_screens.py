# cv4_screens.py - the mod's full-window screens: advisors, tech tree, pedia.
#
# Like the main interface (cv4_hud_live) each one is a retained model that the
# mod's own script fills and changes. lines() turns the open one into rows for
# the engine (after the SCREEN line, see cv4_ipc.h); act() brings clicks back.
#
# Widgets are placed in two ways: at a point of their parent, or "attached",
# which the original stacks inside the panel. The engine does the scrolling.
#
# py2.4 ONLY: no ternaries / with / except-as / set-dict comprehensions.

import struct, re, sys, time
import cv4_hud_live as L
import _cv4ui as U
num = L.num; flt = L.flt; Widget = L.Widget

MODELS = {}             # screen name -> Model
OPEN = []               # open ones, the last is on top
BITS = {}               # dirty bits the DLL or a script has set
_serial = [0]
_auto = [0]
_updating = [0]
FILMS = [0]             # number of the last film
WONDER_FILM = 6; FILM_SCREENS = (6, 8, 19, 25)          # CvScreenEnums: wonder, intro, era, victory

REPLAY = 13; LAST_SCREENS = (13, 18, 21, 22)            # replay, statistics, Hall of Fame, ranking: shown in turn at the end

def _film_open():
    """Pop-ups, and the next film, wait for these."""
    for m in OPEN:
        if m.enum in FILM_SCREENS or m.enum in LAST_SCREENS: return 1
    return 0

def tick():
    """A wonder's window counts the time until its film starts; the first page
    of a game may show how far the game has come."""
    dawn(); editor_page(); _camera()
    if not OPEN or OPEN[-1].enum != WONDER_FILM: return
    m = OPEN[-1]; now = time.time(); dt = now - m.clock; m.clock = now
    if "~film" not in m.W: U.dirty()                    # look again soon
    try: _handler(m.enum).update(min(dt, 1.0))
    except: L.oops('film window')

_paged = [0]
def editor_page():
    """PlatyBuilder's pages put the picture of the plot in update(), which the
    game calls in every frame. Once for each time a page is shown is enough."""
    import cv4_worldbuilder
    if not cv4_worldbuilder.ON[0] or not OPEN: return
    m = OPEN[-1]
    if m.name == 'WorldBuilderScreen' or m.serial == _paged[0]: return
    _paged[0] = m.serial
    h = _handler(m.enum)
    if h is not None and hasattr(h, 'update'):
        try: h.update(0.1)
        except: L.oops('editor page ' + m.name)

def dawn():
    import CvScreenEnums as E
    for m in OPEN:
        if m.enum == getattr(E, 'DAWN_OF_MAN', -2):
            h = _handler(m.enum)
            if hasattr(h, 'update'):
                try: h.update(1.0)
                except: L.oops('first page')
            return

def _flashes(m):
    w = m.W.get("~replay")
    if w is None: return []
    now = time.time(); f = w.extra['flash']
    old = [q for q in f if q[2] <= now]
    if old: w.extra['flash'] = f = [q for q in f if q[2] > now]; m.rev += 1
    return f

def playing():
    """A replay is running: time goes on for its script, and nothing else changes."""
    if OPEN and _lively(OPEN[-1]): return _frame(OPEN[-1])
    if not OPEN or OPEN[-1].enum != REPLAY: return 0
    m = OPEN[-1]; now = time.time(); dt = now - m.clock; m.clock = now
    h = _handler(m.enum); run = getattr(h, 'bPlaying', False)
    if not run and not _flashes(m): return 0
    if run:
        try: h.update(min(dt, 1.0))
        except: L.oops('replay')
    U.dirty()
    return 1

def _lively(m):
    """Caveman2Cosmos' tech tree fills and moves itself in update(), a little in
    every frame of the original."""
    return 'ScreenResolution' in sys.modules and m.enum != REPLAY and hasattr(_handler(m.enum), 'updates')

def _frame(m):
    """As many of its frames as fit in a short time. 1: only this has changed."""
    h = _handler(m.enum); m.touched = 0
    now = time.time(); end = time.clock() + 0.05; n = 0
    try:
        while n < 40:
            h.update(max(0.0, min(now - m.clock, 1.0))); m.clock = now; n += 1
            if not h.updates or time.clock() > end: break
    except: L.oops('frame of ' + m.name); return 0
    if not m.touched: return 0
    update()
    m.rev += 1; U.dirty()
    return 1

def _film_over(m, serial, log):
    f = m.W.get("~film")
    if f is None or f.d1 != serial: return
    full = f.d2 == 1
    log("film %d over" % serial)
    h = _handler(m.enum)
    if h is not None:
        try: h.handleInput(Input(m.enum, "", int(L.GC[1].NotifyCode.NOTIFY_MOVIE_DONE)))
        except: L.oops('end of film')
    # Whatever the script does: a screen that is only a film ends with it.
    if full and m in OPEN and m.W.get("~film") is f: Screen(m.name, m.enum).hideScreen()
    m.rev += 1

class Model(object):
    def __init__(self, name, enum):
        self.name = name; self.enum = enum
        self.W = {}; self.ORDER = []
        self.rev = 0; self.persistent = False; self.serial = 0
        self.touched = 0        # widgets made or moved since the last frame
        self.dim = [0, 0, 1024, 768]
        self.sent = None; self.text = ""
        self.clock = 0.0
        self.over = 0           # 1: a window over the map; pop-ups may cover it
        self.alone = 0          # the script wants no map behind it
        self.escape = None      # called for Escape instead of closing
        self.esc = 1            # 0: Escape does not close it (setCloseOnEscape)
        self.sound = ""         # heard when it is shown (setSound)
        self.canvas = {}        # canvas -> the names of its lines' widgets
    def clear(self):
        self.W.clear(); del self.ORDER[:]; self.rev += 1
        self.canvas.clear()

def _beside():
    """The advanced start's screen: the map and the interface stay in use around it."""
    import CvScreenEnums
    return CvScreenEnums.WORLDBUILDER_SCREEN

def _name(n):
    if n: return n
    _auto[0] += 1
    return "~%d" % _auto[0]

class Screen(L.MainScreen):
    """CyGInterfaceScreen for every screen but the main interface."""
    def __init__(self, name="", enum=-1, *a):
        name = str(name)
        m = MODELS.get(name)
        if m not in OPEN and num(enum, -1) >= 0:        # a script may use another name for the screen it has open
            for o in OPEN:
                if o.enum == num(enum, -1): m = o
        if m is None: m = MODELS[name] = Model(name, num(enum, -1))
        self.m = m; self.W = m.W; self.ORDER = m.ORDER

    # the screen itself
    def isActive(self): return self.m in OPEN or self.m in OVERLAYS
    def isPersistent(self): return self.m.persistent
    def setRenderInterfaceOnly(self, b): self.m.alone = int(bool(b)); self.m.rev += 1
    def setPersistent(self, b): self.m.persistent = bool(b)
    def showScreen(self, *a):
        m = self.m
        if m in OPEN: OPEN.remove(m)
        # The film window's frame comes before this call.
        # So does the background of the WorldBuilder's pages.
        import cv4_worldbuilder
        # Caveman2Cosmos fills all its screens before it shows them.
        if not m.persistent and m.enum not in (WONDER_FILM, _beside()) and not cv4_worldbuilder.ON[0] \
           and 'ScreenResolution' not in sys.modules: m.clear()
        _serial[0] += 1; m.serial = _serial[0]; m.clock = time.time()
        if m.enum == WONDER_FILM: m.over = 1            # a window beside the city
        if m.enum == _beside(): m.over = 3; m.dim = [0, 0, L.RES[0], L.RES[1]]
        elif m.dim == [0, 0, 1024, 768]:
            # PlatyBuilder's pages name no size; neither do some of Caveman2Cosmos,
            # whose scripts measure the window themselves.
            if cv4_worldbuilder.ON[0] or 'ScreenResolution' in sys.modules: m.dim = [0, 0, L.RES[0], L.RES[1]]
        if getattr(m, 'always', 0) and not m.ORDER and m not in OVERLAYS:
            # Shown with the interface and nothing in it: a script that only watches the mouse over the
            # map (a mod's planning overlay). The map stays in use; see overlay_hover().
            OVERLAYS.append(m); U.dirty(); return
        import cv4_popup
        if cv4_popup.quiet() and not cv4_worldbuilder.ON[0]:
            # Announcements of what a map script placed: not shown (cv4_popup.QUIET).
            try: Screen(m.name, m.enum).hideScreen()
            except: pass
            return
        OPEN.append(m); BITS.clear(); U.dirty(); U.film_open(_film_open())
        self._sound(); _camera()
    def hideScreen(self, *a):
        m = self.m
        if m in OVERLAYS: OVERLAYS.remove(m); U.dirty()
        if m not in OPEN: return
        OPEN.remove(m)
        if not m.persistent: m.clear()
        U.dirty(); U.film_open(_film_open())
    # Films: the engine plays them and answers "screen film <serial>" at the end.
    # Without a size they fill the window; a script calls it with no name to have
    # the screen closed again when the player wants no films.
    # Six religions have a small 3D scene instead of a film.
    def addReligionMovieWidgetGFC(self, name, path, x, y, w, h, *a):
        FILMS[0] += 1
        L.log("scene %d: %s" % (FILMS[0], path))
        self._model(name, "scene", str(path).replace("\\", "/"), FILMS[0], x, y, w, h); U.dirty()
    def playMovie(self, path="", x=-1, y=-1, w=-1, h=-1, *a):
        import cv4_options
        if cv4_options.NO_MOVIES[0]: self.hideScreen(); return
        if not path: return
        full = 0
        if num(w) <= 0 or num(h) <= 0: x = 0; y = 0; w = self.m.dim[2]; h = self.m.dim[3]; full = 1
        FILMS[0] += 1
        f = self._put(Widget('Y', "~film", "", x, y, w, h).act(-1, FILMS[0], full))
        f.text = L._uni(path.replace("\\", "/"))
        L.log("film %d: %s" % (FILMS[0], path)); U.dirty()
    def setDimensions(self, x, y, w, h):
        if num(w) <= 0 or num(h) <= 0: x = 0; y = 0; w, h = L.RES       # the whole window
        self.m.dim = [num(x), num(y), num(w), num(h)]

    def _put(self, w):
        # A widget made again replaces the old one and comes to the front.
        w.name = _name(w.name)
        if w.name in self.W: self.deleteWidget(w.name)
        self.W[w.name] = w; self.ORDER.append(w.name); self.m.touched = 1
        return w
    def moveItem(self, name, x, y, *r):
        w = self.W.get(name)
        if w is None or (w.x, w.y) == (num(x), num(y)): return
        w.x = num(x); w.y = num(y); self.m.touched = 1
    def deleteWidget(self, name):
        w = self.W.get(name)
        if w is None: return            # (a line is no widget: it goes with its canvas or by removeLineGFC)
        del self.W[name]; self.ORDER.remove(name)
        if w.kind == 'P':
            for k in [n for n in self.ORDER if self.W[n].parent == name]: self.deleteWidget(k)
        elif w.kind == 'I' and name in self.m.canvas:           # a canvas takes its lines along
            for k in self.m.canvas.pop(name).keys():
                if k in self.W: self.deleteWidget(k)
        elif w.kind == 'l':
            c = self.m.canvas.get(w.parent)
            if c is not None and name in c: del c[name]

    # panels. extra = [style, colour, vertical, scrolls, attached]
    def _panel(self, name, parent, title, bV, bS, x, y, w, h, style, flow=0):
        p = self._put(Widget('P', name, parent, x, y, w, h))
        p.text = L._uni(title); p.flow = flow
        p.extra = [num(style), "", bool(bV), bool(bS)]
        return p
    def addPanel(self, name, title, helpt, bV, bS, x, y, w, h, style=0, *r):
        self._panel(name, "", title, bV, bS, x, y, w, h, style)
    def addScrollPanel(self, name, title, x, y, w, h, style=0, *r):
        # Its second word is a title the original never shows: mods pass the name of
        # another widget there (AoE's trait screen: its background picture).
        self._panel(name, "", u"", True, True, x, y, w, h, style)
    def attachPanel(self, parent, name, title, helpt, bV, bS, style=0, *r):
        self._panel(name, parent, title, bV, bS, 0, 0, 0, 0, style, 1)
    def attachPanelAt(self, parent, name, title, helpt, bV, bS, style, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._panel(name, parent, title, bV, bS, x, y, w, h, style).act(wt, d1, d2)
    def setPanelColor(self, name, r, g, b, *a):
        p = self.W.get(name)
        if p is not None and p.kind == 'P': p.extra[1] = "%d,%d,%d" % (num(r), num(g), num(b))

    # texts. Labels are never clicked.
    def setText(self, name, parent, text, just, x, y, z=0, font=0, wt=-1, d1=-1, d2=-1, *r):
        # The name a text is "attached to" only groups it in the original; its place is
        # the window's. A picture is no container: a text attached to the background
        # picture must not be drawn with it, under the panels that come later.
        p = self.W.get(_name(parent))
        if p is not None and p.kind == 'I': parent = ""
        t = self._put(Widget('T', name, parent, x, y, 0, 0).act(wt, d1, d2))
        t.text = L._uni(text); t.just = num(just, 1); t.font = num(font)
        return t
    def setLabel(self, *a): self.setText(*a).hit = False
    setLabelAt = setLabel
    def setTextAt(self, name, parent, text, just, x, y, *r):
        # Inside a panel the original starts a centred text at x, and a little
        # lower than the same text outside (compared with a picture of it).
        if num(just) == 4: just = 1
        self.setText(name, parent, text, just, x, num(y) + 4, *r)
    def attachTextGFC(self, parent, name, text, font=1, wt=-1, d1=-1, d2=-1, *r):
        t = self.setText(name, parent, text, 1, 0, 0, 0, font, wt, d1, d2)
        t.flow = 1
        return t
    def attachLabel(self, parent, name, text, *r): self.attachTextGFC(parent, name, text).hit = False
    def attachMultilineText(self, parent, name, text, wt=-1, d1=-1, d2=-1, just=1, *r):
        t = self._put(Widget('M', name, parent, 0, 0, 0, 0).act(wt, d1, d2))
        t.text = L._uni(text); t.just = num(just, 1); t.flow = 1

    # buttons
    def attachImageButton(self, parent, name, tex, size=4, wt=-1, d1=-1, d2=-1, *r):
        s = {0: 46, 1: 32, 2: 24, 3: 16}.get(num(size), 64)
        b = self._put(Widget('B', name, parent, 0, 0, s, s).act(wt, d1, d2)); b.tex = tex; b.flow = 1
    def attachCheckBoxGFC(self, parent, name, tex, hilite, w, h, wt=-1, d1=-1, d2=-1, style=0, *r):
        b = self._put(Widget('B', name, parent, 0, 0, w, h).act(wt, d1, d2))
        b.tex = tex; b.extra = num(style); b.flow = 1

    # lists: a table of one column without a head
    def addListBoxGFC(self, name, helpt, x, y, w, h, style=0, *r):
        self._list_box(name, "", x, y, w, h, style)
    def attachListBoxGFC(self, parent, name, helpt, style=0, *r):
        self._list_box(name, parent, 0, 0, 0, 0, style).flow = 1
    def _list_box(self, name, parent, x, y, w, h, style):
        g = self._put(Widget('G', name, parent, x, y, w, h))
        g.extra = {'cols': [[u"", 0, 1]], 'rows': [], 'line': 20, 'style': num(style), 'sel': {}, 'pick': 0}
        return g
    def addTableControlGFC(self, name, ncol, x, y, w, h, gh=0, gv=0, iw=24, ih=24, style=0, *r):
        L.MainScreen.addTableControlGFC(self, name, ncol, x, y, w, h)
        for n in (self.ORDER[-1],):
            e = self.W[n].extra
            e['line'] = max(24, num(ih)); e['style'] = num(style); e['sel'] = {}; e['pick'] = 0
    def appendListBoxString(self, name, text, wt=-1, d1=-1, d2=-1, just=1, *r):
        t = self._table(name)
        if t is not None: t['rows'].append({0: (L._uni(text), "", num(wt, -1), num(d1, -1), num(d2, -1), num(just, 1))})
    appendListBoxStringNoUpdate = appendListBoxString
    def prependListBoxString(self, name, text, wt=-1, d1=-1, d2=-1, just=1, *r):
        t = self._table(name)
        if t is not None: t['rows'].insert(0, {0: (L._uni(text), "", num(wt, -1), num(d1, -1), num(d2, -1), num(just, 1))})
    def setTableDate(self, *a): self.setTableText(*a)
    def setListBoxStringGFC(self, name, i, text, wt=-1, d1=-1, d2=-1, just=1, *r):
        self.setTableText(name, 0, i, text, "", wt, d1, d2, just)
    def clearListBoxGFC(self, name, *r):
        t = self._table(name)
        if t is not None: del t['rows'][:]; t['sel'].clear()
    def setSelectedListBoxStringGFC(self, name, i, *r):
        t = self._table(name)
        if t is not None: t['sel'] = {num(i): 1}
    def enableSelect(self, name, on, *r):
        t = self._table(name)
        if t is not None: t['pick'] = int(bool(on))
    def selectRow(self, name, i, on=True, *r):
        t = self._table(name)
        if t is None: return
        if on: t['sel'][num(i)] = 1
        elif num(i) in t['sel']: del t['sel'][num(i)]
    def isRowSelected(self, name, i):
        t = self._table(name)
        return t is not None and num(i) in t['sel']
    def getTableText(self, name, col, row):
        t = self._table(name)
        try: return t['rows'][num(row)][num(col)][0]
        except: return u""
    def enableSort(self, name, *r):
        t = self._table(name)
        if t is not None: t['sort'] = 1
    def attachControlToTableCell(self, ctrl, table, row, col):
        w = self.W.get(ctrl); t = self._table(table)
        if w is None or t is None: return
        w.parent = table; t.setdefault('ctrl', {})[(num(row), num(col))] = ctrl
    def attachMultiListControlGFC(self, parent, name, helpt, n, bw, bh, *r):
        self.addMultiListControlGFC(name, helpt, 0, 0, 0, 0, n, bw, bh)
        w = self.W[self.ORDER[-1]]; w.parent = parent; w.flow = 1

    # pull-downs: extra = [[text, type, data]...], d1 = the chosen one
    def addDropDownBoxGFC(self, name, x, y, w, *r):
        self._put(Widget('D', name, "", x, y, w, 24)).extra = []
        self.W[self.ORDER[-1]].d1 = 0
    def addPullDownString(self, name, text, typ=0, data=0, sel=False, *r):
        w = self.W.get(name)
        if w is None or w.kind != 'D': return
        w.extra.append([L._uni(text), num(typ), num(data)])
        if sel: w.d1 = len(w.extra) - 1
    def getSelectedPullDownID(self, name):
        w = self.W.get(name)
        if w is None or w.kind != 'D': return 0
        return w.d1
    def getPullDownData(self, name, i):
        w = self.W.get(name)
        try: return w.extra[num(i)][2]
        except: return 0

    # a box to type in: d1 = how many letters. The engine tells every change.
    def addEditBoxGFC(self, name, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('E', name, "", x, y, w, h)).d1 = 60
    def setEditBoxString(self, name, t, *r):
        w = self.W.get(name)
        if w is not None and w.kind == 'E': w.text = L._uni(t)
    def getEditBoxString(self, name):
        w = self.W.get(name)
        if w is None or w.kind != 'E': return u""
        return w.text
    def setEditBoxMaxCharCount(self, name, n, *r):
        w = self.W.get(name)
        if w is not None and w.kind == 'E': w.d1 = max(1, num(n, 60))

    # A replay's map. extra: cells = colour of each plot's owner, flash = [x, y, until]
    def setMinimapMap(self, info, l, r, t, b, *a):
        if not hasattr(info, 'getMapWidth'): return
        import cv4_end
        w = self._put(Widget('C', "~replay", "", l, t, num(r) - num(l), num(b) - num(t)))
        w.hit = False; w.d1 = info.getMapWidth(); w.d2 = info.getMapHeight()
        w.tex = cv4_end.picture(info); w.extra = {'cells': [""] * (w.d1 * w.d2), 'flash': []}
    def setMinimapColor(self, mode, x, y, color, alpha=1.0, *a):
        w = self.W.get("~replay"); x = num(x); y = num(y)
        if w is None or not (0 <= x < w.d1 and 0 <= y < w.d2): return
        c = L.colour(num(color, -1)).split(',')
        if c[3] == '0': c = ""
        else: c = "%02x%02x%02x" % (int(c[0]), int(c[1]), int(c[2]))
        w.extra['cells'][y * w.d1 + x] = c
    def minimapFlashPlot(self, x, y, color, seconds=10, *a):
        w = self.W.get("~replay")
        if w is None: return
        f = w.extra['flash']; f.append((num(x), num(y), time.time() + flt(seconds)))
        del f[:-40]

    # A graph: layers one before the other, each filled down to the bottom.
    def addGraphWidget(self, name, parent, tex, x, y, z, w, h, *r):
        g = self._put(Widget('K', name, parent, x, y, w, h)); g.hit = False
        g.extra = {'layers': {}, 'range': (0.0, 1.0), 'x': u"", 'y': u""}
    def _graph(self, name):
        w = self.W.get(name)
        if w is None or w.kind != 'K': return None
        return w.extra
    def addGraphLayer(self, name, i, color, *r):
        g = self._graph(name)
        if g is not None: g['layers'][num(i)] = [L.colour(num(color, -1)), {}]
    def addGraphData(self, name, x, y, i=0):
        g = self._graph(name)
        if g is not None and num(i) in g['layers']: g['layers'][num(i)][1][num(x)] = flt(y)
    def clearGraphData(self, name, i=0):
        g = self._graph(name)
        if g is not None and num(i) in g['layers']: g['layers'][num(i)][1].clear()
    def setGraphLabelX(self, name, t):
        g = self._graph(name)
        if g is not None: g['x'] = L._uni(t)
    def setGraphLabelY(self, name, t):
        g = self._graph(name)
        if g is not None: g['y'] = L._uni(t)
    def setGraphYDataRange(self, name, a, b):
        g = self._graph(name)
        if g is not None: g['range'] = (flt(a), flt(b))

    # a slider: d1 of d2 stops, extra = the value of the first, style "v" = upright.
    # Its widget type is only for the help text (wt); the stops take the place of the data.
    def addSlider(self, name, x, y, w, h, value, low, high, wt=-1, d1=-1, d2=-1, upright=False, *r):
        s = self._put(Widget('H', name, "", x, y, w, h))
        s.d2 = max(1, num(high) - num(low)); s.d1 = max(0, min(num(value) - num(low), s.d2))
        s.extra = num(low); s.wt = num(wt, -1)
        if upright: s.style = "v"

    # drawings: a canvas and the lines on it, placed from its corner
    def addDrawControl(self, name, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('I', name, "", x, y, w, h).act(wt, d1, d2)).tex = tex or ""
    def addLineGFC(self, canvas, name, x1, y1, x2, y2, color=-1, *r):
        # Two canvases may each have a line of the same name.
        canvas = str(canvas); name = str(name); full = canvas + '/' + name
        if (num(x1), num(y1), num(x2), num(y2)) == (-1, -1, -1, -1):       # how scripts hide one
            self.deleteWidget(full); return
        l = self._put(Widget('l', full, canvas, x1, y1, num(x2) - num(x1), num(y2) - num(y1)))
        l.style = L.colour(num(color, -1)); l.hit = False
        self.m.canvas.setdefault(canvas, {})[full] = 1
    def removeLineGFC(self, canvas, name, *r): self.deleteWidget(str(canvas) + '/' + str(name))

    # A model from its file, as the unit and building boxes: turned and tilted as asked.
    def addModelGraphicGFC(self, name, path, x, y, w, h, wt=-1, d1=-1, d2=-1, tilt=-20, turn=30, scale=1.0, *r):
        if not path: return
        self._model(name, "model", str(path).replace("\\", "/"), -1, x, y, w, h, wt, d1, d2, tilt, turn, scale)

    # A row of a table as high as asked (GameFontDisplay: rows with a button).
    def setTableRowHeight(self, name, row, h, *r):
        t = self._table(name)
        if t is not None and num(h) > 0: t.setdefault('high', {})[num(row)] = num(h)

    # The screen's own sound (a technology's quote, the top five's fanfare) starts with it.
    def setSound(self, script, *r):
        self.m.sound = str(script or "")
        if self.m in OPEN: self._sound()
    def _sound(self):
        s = self.m.sound; self.m.sound = ""
        if s: L.play(s)
    # Escape leaves such a screen open: the engine is told in the SCREEN line.
    def setCloseOnEscape(self, b=True, *r): self.m.esc = int(bool(b))
    # The replay's map: nothing flashes any more.
    def minimapClearAllFlashingTiles(self, *r):
        w = self.W.get("~replay")
        if w is not None: del w.extra['flash'][:]
    def bringMinimapToFront(self, *r): self.moveToFront("minimap")

    # ---- calls that need nothing here; each says why -------------------------------
    # Lists are laid out anew for every picture sent: nothing to refresh.
    def updateListBox(self, *a): pass
    # The EXE's own frame behind a screen. Every screen that asks for it (wonder
    # film, traits, civilization choice) also brings its own panel in the same place.
    def showWindowBackground(self, *a): pass
    # Would silence the map's sounds while the screen is up; the engine has no such switch yet.
    def enableWorldSounds(self, *a): pass
    # Ties a sound already playing to the screen so that it ends with it; sounds are not stopped yet.
    def setSoundId(self, *a): pass
    # Keeps a screen when the interface is hidden (Alt+I); screens are never hidden with it here.
    def setAlwaysShown(self, b=True, *a): self.m.always = int(bool(b))
    # Closes the screen after so many milliseconds; the mod only ever passes 0 = never.
    def setShowFor(self, *a): pass
    # Screens of a group replace each other; the last one shown is the one drawn here anyway.
    def setScreenGroup(self, *a): pass
    # Which widget follows its parent's keyboard focus: there is no keyboard focus among widgets.
    def setActivation(self, *a): pass
    # Keyboard focus on a scrolling area (arrow keys scroll it); the wheel and the bars do that here.
    def setFocus(self, *a): pass
    # The least size of a scrolling area's content; it is as large as what stands in it.
    def setViewMin(self, *a): pass
    # Marks a screen to be thrown away when closed; models are small and kept.
    def setDying(self, *a): pass
    # The domestic advisor: makes the cities of the chosen rows the interface's chosen
    # cities (their names stand in the given column). NOT DONE: choosing a city here opens
    # its screen; the rows themselves are chosen and the script reads them with isRowSelected.
    def updateAppropriateCitySelection(self, *a): pass
    # Which part of the map the small map shows; it always shows all of it.
    def setMinimapSectionOverride(self, *a): pass

# Every call that can change something marks the model as changed.
def _counted(f):
    def g(self, *a, **k):
        self.m.rev += 1
        return f(self, *a, **k)
    return g
for _k in dir(Screen):
    if _k[0] == '_' or _k[:3] == 'get' or _k[:2] == 'is' or _k[:6] == 'center': continue
    _f = getattr(Screen, _k)
    if callable(_f): setattr(Screen, _k, _counted(_f.im_func))

# ---- how wide a text is ----------------------------------------------------------

_adv = {}
def _load_font():
    _adv[0] = 0.5
    for r in L._roots[1]:
        try: d = open(r + "\\Fonts\\sylfaen.ttf", 'rb').read()
        except: continue
        T = {}
        for i in range(struct.unpack('>H', d[4:6])[0]):
            tag, cs, o, n = struct.unpack('>4sIII', d[12 + i * 16:28 + i * 16]); T[tag] = o
        up, down = struct.unpack('>hh', d[T['hhea'] + 4:T['hhea'] + 8]); em = float(up - down)
        nh = struct.unpack('>H', d[T['hhea'] + 34:T['hhea'] + 36])[0]
        c = T['cmap']
        for i in range(struct.unpack('>H', d[c + 2:c + 4])[0]):
            o = c + struct.unpack('>I', d[c + 8 + i * 8:c + 12 + i * 8])[0]
            if struct.unpack('>H', d[o:o + 2])[0] != 4: continue
            n = struct.unpack('>H', d[o + 6:o + 8])[0] / 2
            H = lambda at, f='>%dH' % n: struct.unpack(f, d[at:at + 2 * n])
            end = H(o + 14); start = H(o + 16 + 2 * n); delta = H(o + 16 + 4 * n); rng = H(o + 16 + 6 * n)
            for s in range(n):
                for ch in range(start[s], min(end[s], 0x24F) + 1):
                    if rng[s]:
                        at = o + 16 + 6 * n + 2 * s + rng[s] + 2 * (ch - start[s])
                        g = struct.unpack('>H', d[at:at + 2])[0]
                        if g: g = (g + delta[s]) & 0xFFFF
                    else: g = (ch + delta[s]) & 0xFFFF
                    g = min(g, nh - 1)
                    _adv[ch] = struct.unpack('>H', d[T['hmtx'] + 4 * g:T['hmtx'] + 4 * g + 2])[0] / em
            return

_tag = re.compile(u'<(/?)(font|color|link)=?([^>]*)>')
_px = {'1': 12, '2': 14, '3': 16}
_sizes = {}
def measure(text, px=16):
    """(width, height) in pixels, laid out as the engine does."""
    r = _sizes.get((text, px))
    if r is None:
        if len(_sizes) > 8000: _sizes.clear()
        r = _sizes[(text, px)] = _measure(text, px)
    return r

def _measure(text, px):
    if not _adv:
        try: _load_font()
        except: L.oops('font')
    s = L.markup(text); W = 0; H = 0; stack = [px]
    for line in s.split(u"\n"):
        w = 0.0; at = 0; top = stack[-1]
        while 1:
            m = _tag.search(line, at)
            if m: part = line[at:m.start()]
            else: part = line[at:]
            for ch in part:
                if ord(ch) >= 0x2100: w += 20
                else: w += stack[-1] * _adv.get(ord(ch), 0.5)
            if part: top = max(top, stack[-1])
            if not m: break
            if m.group(2) == 'font':
                if m.group(1): stack = stack[:-1] or [px]
                elif m.group(3)[:1] == u'+': stack.append(stack[-1])
                else: stack.append(_px.get(str(m.group(3)[:1]), 22))
            at = m.end()
        W = max(W, w); H += top * 1.25
    return int(W + 1), int(H + 0.99)

def lines_high(text, room):
    """How high a text is when its lines are broken at `room` pixels."""
    n = 0
    for l in L.markup(text).split(u"\n"):
        n += 1; at = 0
        for word in _tag.sub(u'', l).split(u' '):
            a = measure(word + u' ')[0] - 1
            if at and at + a > room + 4: n += 1; at = 0
            at += a
    return n * 20

def long_line(cell, w):
    return not cell[1] and measure(cell[0])[0] > w - 12

def text_px(font): return {0: 22, 2: 14}.get(font, 16)

# ---- model -> rows ------------------------------------------------------------------

STYLES = {}             # PanelStyles number -> name
GENERAL = [35]
GAP = 4

def _style(i):
    if not STYLES:
        P = L.GC[1].PanelStyles
        for k in dir(P):
            if k[:12] == 'PANEL_STYLE_': STYLES[int(getattr(P, k))] = k[12:]
    return STYLES.get(i, 'STANDARD')

def _inset(style):
    """What a panel keeps free for its border when it stacks widgets."""
    if style == 'EMPTY': return 2
    return 12

class Writer(object):
    def __init__(self, m):
        self.m = m; self.W = m.W; self.out = []; self.kids = {}; self.size = {}
        self.hover = 0
        if m is PART[0] or wants_hover(m.enum): self.hover = 8
        for n in m.ORDER:
            w = m.W[n]
            if not w.vis: continue
            p = w.parent
            if p not in m.W: p = ""
            self.kids.setdefault(p, []).append(n)

    def row(self, kind, name, x, y, w, h, tex="", wt=-1, d1=-1, d2=-1, fl=1, just=1, font=3, extra="", text=""):
        if isinstance(name, unicode): name = name.encode('utf-8')
        if isinstance(tex, unicode): tex = tex.encode('utf-8')
        if isinstance(extra, unicode): extra = extra.encode('utf-8')
        self.out.append("%s\t%s\t%d\t%d\t%d\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%s" % (
            kind, name, x, y, w, h, tex, wt, d1, d2, fl, just, font, extra, text))

    def natural(self, n, room):
        """The size an attached widget would like in a panel `room` wide."""
        if n in self.size: return self.size[n]
        w = self.W[n]; k = w.kind
        if k == 'T': r = measure(w.text, text_px(w.font))
        elif k == 'M':
            tw, th = measure(w.text, 16); r = (min(tw, room), th)
            if tw > room > 0:
                lines = 0
                for l in w.text.split(u"\n"): lines += 1 + measure(l, 16)[0] / max(1, room)
                r = (room, lines * 20)
        elif k == 'G': r = (260, len(w.extra['rows']) * w.extra['line'] + 6)
        elif k == 'L':
            c = 0
            for q in w.extra['rows'].values(): c = max(c, len(q))
            r = (min(room, c * (w.extra['bw'] + 2)), len(w.extra['rows']) * (w.extra['bh'] + 2) + 4)
        elif k == 'P':
            i = _inset(_style(w.extra[0])); a = 0; b = 0
            for c in self.kids.get(n, []):
                q = self.W[c]
                if not q.flow:
                    cw, ch = q.w, q.h
                    if q.kind == 'T': cw, ch = measure(q.text, text_px(q.font))
                    b1 = q.y + ch; a1 = q.x + cw
                    if w.extra[2]: a = max(a, a1); b = max(b, b1)
                    else: a = max(a, a1); b = max(b, b1)
                    continue
                cw, ch = self.natural(c, room - 2 * i)
                if w.extra[2]: a = max(a, cw); b += ch + GAP
                else: a += cw + GAP; b = max(b, ch)
            r = (a + 2 * i, b + 2 * i)
            if w.text: r = (max(r[0], measure(w.text)[0] + 2 * i), r[1] + 22)
        else: r = (w.w, w.h)
        self.size[n] = r
        return r

    def all(self):
        for n in self.kids.get("", []): self.one(n, 0, 0)
        return self.out

    def one(self, n, ox, oy, w=None, h=None):
        """w, h: given to attached widgets, which know no size themselves."""
        q = self.W[n]; k = q.kind
        x = ox + q.x; y = oy + q.y
        if w is None: w = q.w; h = q.h
        fl = self.hover
        if not q.hit and k in 'BIP': fl = 0
        if q.on: fl |= 1
        if q.state: fl |= 2
        if q.hit: fl |= 4
        if k == 'P': self.panel(n, q, x, y, w, h, fl)
        elif k == 'G': self.table(n, q, x, y, w, h)
        elif k == 'L': self.buttons(n, q, x, y, w, h)
        elif k == 'S':
            seg = []; bars = q.extra.keys(); bars.sort()
            for b in bars:
                if q.extra[b][1]: seg.append("%.4f:%s" % (q.extra[b][0], q.extra[b][1]))
            self.row('S', n, x, y, w, h, "", q.wt, q.d1, q.d2, fl, 1, 3, ";".join(seg))
        elif k == 'D':
            self.row('D', n, x, y, w, h, "", -1, q.d1, -1, fl, 1, 3, "",
                     "\x02".join([L._utf(o[0]) for o in q.extra]))
        elif k == 'M' and w > 40 and h > 0 and lines_high(q.text, w) > h + 8:
            th = lines_high(q.text, w - 16)     # too long for its box: scrolls
            self.row('V', n, x, y, w, h, "", -1, 0, th + 6)
            self.row('M', n, x, y, w - 16, th + 40, "", q.wt, q.d1, q.d2, fl, q.just, q.font, q.style, L._utf(q.text))
            self.row('v', n, 0, 0, 0, 0)
        elif k == 'C':
            out = []; last = None; n0 = 0
            for c in q.extra['cells'] + [None]:
                if c == last: n0 += 1; continue
                if last is not None: out.append("%d:%s" % (n0, last))
                last = c; n0 = 1
            self.row('C', n, x, y, w, h, q.tex, -1, q.d1, q.d2, 0, 1, 3,
                     ";".join(["%d,%d" % f[:2] for f in q.extra['flash']]), " ".join(out))
        elif k == 'K':
            g = q.extra; xs = {}; out = []; low, high = g['range']
            for l in g['layers'].values(): xs.update(l[1])
            xs = xs.keys(); xs.sort(); step = 1 + len(xs) / max(1, w / 2)
            some = xs[::step]
            if xs and some[-1] != xs[-1]: some.append(xs[-1])
            ids = g['layers'].keys(); ids.sort()
            for i in ids:
                c, d = g['layers'][i]
                if d and high > low: out.append(c + ";" + " ".join(["%d" % (1000 * (d.get(v, low) - low) / (high - low)) for v in some]))
            self.row('K', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, L._utf(g['x'] + u"\x02" + g['y']), "\x02".join(out))
        elif k == 'E': self.row('E', n, x, y, w, h, "", -1, q.d1, -1, fl, 1, 3, "", L._utf(q.text))
        elif k == 'H': self.row('H', n, x, y, w, h, "", q.wt, q.d1, q.d2, fl, 1, 3, q.style)
        elif k == 'l': self.row('l', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, q.style)
        else:
            if k == 'T' and not q.text: return
            ex = q.style
            if k in ('F', 'U', 'N'): ex = str(q.extra)
            elif k == 'B' and not q.style and q.extra is not None: ex = "#%s" % q.extra
            if k == 'B' and w < 30:                # no room for its text
                if q.text: self.row('P', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, "=BUTTON")
                self.row(k, n, x, y, w, h, L.texture(q.tex, q.style), q.wt, q.d1, q.d2, fl, q.just, q.font, ex); return
            if k == 'B' and q.text: self.row('P', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, "=BUTTON")
            self.row(k, n, x, y, w, h, L.texture(q.tex, q.style), q.wt, q.d1, q.d2, fl, q.just, q.font, ex, L._utf(q.text))
        if k not in ('I', 'B'): return
        # A canvas' lines: one row for each colour, "x1 y1 x2 y2" for each line.
        # (A graph has thousands of them.)
        runs = {}; order = []
        for c in self.kids.get(n, []):
            l = self.W[c]
            if l.kind != 'l': self.one(c, x, y); continue
            r = runs.get(l.style)
            if r is None or len(r) >= 500: r = runs[l.style] = []; order.append((l.style, r))
            r.append("%d %d %d %d" % (l.x, l.y, l.x + l.w, l.y + l.h))
        for style, r in order: self.row('l', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, style, " ".join(r))

    def panel(self, n, q, x, y, w, h, fl):
        style = _style(q.extra[0]); kids = self.kids.get(n, [])
        if style != 'EMPTY' or q.wt >= 0:
            self.row('P', n, x, y, w, h, "", q.wt, q.d1, q.d2, fl, 1, 3, q.style or "=" + style, q.extra[1])
        flow = [c for c in kids if self.W[c].flow]
        top = 0
        if q.text:
            top = 22
            self.row('T', n, x + 14, y + 8, 0, 0, "", -1, -1, -1, 1, 1, 3, "", L._utf(q.text))
        i = _inset(style)
        ix = x + i; iy = y + i + top; iw = w - 2 * i; ih = h - 2 * i - top
        if top and flow and not q.extra[2]: iy = y + top + 2; ih = h - top - 4      # icons need the room
        placed = []; cw = 0; ch = 0
        if flow:
            sizes = [self.natural(c, iw) for c in flow]; at = 0
            grow = [c for c in flow if self.W[c].kind in 'GML']
            if q.extra[2]: used = sum([s[1] + GAP for s in sizes])
            else: used = sum([s[0] + GAP for s in sizes])
            bar = 0
            if q.extra[3] and used > iw + GAP: bar = 14
            for c, s in zip(flow, sizes):
                k = self.W[c].kind; a, b = s
                if q.extra[2]:
                    if k in 'PGML': a = iw
                    if grow and c == grow[-1]: b = max(20, b + ih - used)
                    elif k == 'P' and len(flow) == 1: b = max(b, ih)
                    placed.append((c, 0, at, a, b)); at += b + GAP
                else:
                    if c == flow[-1] and k in 'PGML': a = max(a, iw - at)
                    if k in 'PGML': b = ih - bar
                    placed.append((c, at, max(0, (ih - b - bar) / 2), a, b)); at += a + GAP
                cw = max(cw, placed[-1][1] + a); ch = max(ch, placed[-1][2] + b)
        scrolls = q.extra[3]; ax = x; ay = y
        if self.m.enum == _beside() and style == 'MAIN' and scrolls: ax = x + 8; ay = y + 10      # the WorldBuilder's
        if scrolls and (style == 'EXTERNAL' or q.style[:11] == 'ScrollPanel'):
            pad = 8
            if 'CityTabFilter' in q.style: pad = 0          # the theme gives this row no margin
            ax = x + pad; ay = y + pad
            for c in kids:
                k = self.W[c]
                if k.flow: continue
                a, b = k.w, k.h
                # A long line does not make the area wider.
                if k.kind == 'T': a, b = 0, measure(k.text, text_px(k.font))[1] - 4
                cw = max(cw, k.x + a + pad); ch = max(ch, k.y + b + pad)
            if cw <= w + 16: cw = 0
            view = (cw > w or ch > h + 16)
            box = (x, y, w, h + 14)         # the frame comes on top of the height given
        else:
            if not q.extra[2]: ch = 0           # a row only scrolls sideways
            view = scrolls and flow and (cw > iw + 1 or ch > ih + 8)
            box = (ix, iy, iw, ih)
        # A panel at a fixed place inside another cuts off what is too big for it.
        cut = 0
        if not view and q.parent in self.W and not q.flow and w > 0 and h > 0:
            for c in kids:
                k = self.W[c]
                if k.kind in 'BIP' and not k.flow and (k.x < 0 or k.y < 0 or k.x + k.w > w or k.y + k.h > h): cut = 1
        if cut: view = 1; box = (x, y, w, h); cw = ch = 0
        if view: self.row('V', n, box[0], box[1], box[2], box[3], "", -1, cw, ch)
        far = not view and w > 2 * self.m.dim[2]        # a tech tree: only what is near the window
        for c in kids:
            k = self.W[c]
            if k.flow: continue
            if far and k.kind in 'BIP' and (ax + k.x > self.m.dim[2] + 100 or ax + k.x + k.w < -100): continue
            self.one(c, ax, ay)
        for c, dx, dy, a, b in placed: self.one(c, ix + dx, iy + dy, a, b)
        if view: self.row('v', n, 0, 0, 0, 0)

    def table(self, n, q, x, y, w, h):
        t = q.extra; cols = t['cols']; line = t['line']
        # Nameless columns and no room for a header and a row: just the text.
        thin = h < 22 + line and not [c for c in cols if c[0]]
        if t['style'] not in (1, 2, 4) and not thin: self.row('P', n, x, y, w, h, "", -1, -1, -1, 0, 1, 3, "=TABLE")
        known = 0; free = 0; head = 0
        for c in cols:
            known += c[1]
            if c[1] <= 0: free += 1
            if c[0]: head = 22
        widths = []
        for c in cols:
            if c[1] > 0: widths.append(c[1])
            else: widths.append(max(0, w - 4 - known) / free)
        heights = []; high = t.get('high', {})
        for r in t['rows']:
            b = line
            if not known and 0 in r and not t.get('fixed'):       # (tooltips come broken into lines)
                b = max(line, measure(r[0][0])[1])
                if long_line(r[0], w): b = max(b, lines_high(r[0][0], w - 24))
            heights.append(high.get(len(heights), b))
        total = sum(heights); fit = h - head - 2; full = sum(widths)
        wide = full > w + 24
        view = (total > fit or wide) and not thin
        across = 0
        if wide: across = full
        if head:
            self.row('P', n, x + 1, y + 1, w - 2, head, "", -1, -1, -1, 0, 1, 3, "=HEAD")
            cx = x
            for c, cw in zip(cols, widths):
                if cx + cw > x + w + 24: break
                if cx > x: self.row('P', n, cx, y + 2, 2, head - 2, "", -1, -1, -1, 0, 1, 3, "=SPLIT")
                if c[0]: self.row('T', n, cx + 6, y + 2, cw, 0, "", -1, -1, -1, 1, 1, 2, "dark", L._utf(c[0]))
                cx += cw
        if view: self.row('V', n, x + 1, y + 1 + head, w - 2, fit, "", -1, across, total)
        cy = y + 1 + head; ctrl = t.get('ctrl', {})
        for i in range(len(t['rows'])):
            r = t['rows'][i]; b = heights[i]
            acts = [1 for e in r.values() if e[2] >= 0 and e[2] != GENERAL[0]]
            if t['pick'] or i in t['sel'] or acts:
                f = 1
                if acts: f |= 4
                if i in t['sel']: f |= 2
                if t['pick']: f |= 4
                self.row('R', n, x + 1, cy, max(across, w - 2), b, "", -1, i, -1, f, 1, 3, t.get('hot', ""))
            cx = x
            for j in range(len(cols)):
                e = r.get(j); cw = widths[j]
                if (i, j) in ctrl and ctrl[(i, j)] in self.W:
                    c = self.W[ctrl[(i, j)]]
                    self.one(ctrl[(i, j)], cx + 2 - c.x, cy + 1 - c.y, max(c.w, cw - 4), max(c.h, b - 2))
                if e is not None:
                    f = 1              # its row takes the click
                    tx = cx + 6
                    if e[1]:
                        s = min(b - 2, 64)
                        self.row('I', n, tx, cy + (b - s) / 2, s, s, L.texture(e[1], ""), e[2], e[3], e[4], f)
                        tx += s + 4
                    u = e[5]
                    if cols[j][2] == 2: u = 2
                    if u & 2: tx = cx + cw - 6
                    elif u & 4: tx = cx + cw / 2
                    ty = cy + max(0, (b - 20) / 2)
                    if not known: ty = cy
                    if not known and not t.get('fixed') and long_line(e, w):       # broken at the edge of the box
                        self.row('M', n, tx, ty, w - 24, b + 40, "", -1, -1, -1, 1, 1, 3, "", L._utf(e[0]))
                    elif e[0]: self.row('T', n, tx, ty, cw, 0, "", e[2], e[3], e[4], f, u, 3, "", L._utf(e[0]))
                cx += cw
            cy += b
        if view: self.row('v', n, 0, 0, 0, 0)

    def buttons(self, n, q, x, y, w, h):
        l = q.extra; bw = l['bw'] + 2; bh = l['bh'] + 2; per = max(1, w / bw); keys = l['rows'].keys(); keys.sort()
        lines = 0
        for r in keys: lines += (len(l['rows'][r]) + per - 1) / per
        view = lines * bh > h + 4
        if view: self.row('V', n, x, y, w, h, "", -1, per * bw, lines * bh)
        cy = y
        for r in keys:
            i = 0
            for b in l['rows'][r]:
                f = 4 | self.hover
                if b[4]: f |= 1
                if b[5]: f |= 2
                self.row('B', n, x + (i % per) * bw, cy + (i / per) * bh, l['bw'], l['bh'], L.texture(b[0], ""), b[1], b[2], b[3], f)
                i += 1
            cy += (i + per - 1) / per * bh
        if view: self.row('v', n, 0, 0, 0, 0)

# ---- the camera ---------------------------------------------------------------------

TURN = [0.0]            # degrees the script turned the view about the upright axis
def _turn():
    s = ""
    # The original rolls the map up into a globe only once the world is known to be
    # round: CvGame::getGlobeviewConfigurationParameters asks exactly this.
    try:
        g = L.GC[2]
        if g.isCircumnavigated() or L.GC[0].getTeam(g.getActiveTeam()).isMapCentering(): s = "ROUND\t1\n"
    except: pass
    if TURN[0]: s += "TURN\t%g\n" % TURN[0]
    return s

class CyCamera(object):
    """The EXE's camera as far as scripts use it. Looking at a place is the
    host's look_plot; the turn is kept and told to the engine (TURN, cv4_ipc.h)."""
    def _at(self, o):
        try:
            if o is not None and not o.isNone(): U.look_plot(o.getX(), o.getY())
        except: L.oops('camera')
    def JustLookAtPlot(self, plot): self._at(plot)
    def LookAtUnit(self, unit): self._at(unit)
    def GetBaseTurn(self): return TURN[0]
    def SetBaseTurn(self, a):
        a = flt(a)
        if a != TURN[0]: TURN[0] = a; U.dirty()
    def MoveBaseTurnLeft(self, a=45.0): self.SetBaseTurn(TURN[0] - flt(a))
    def MoveBaseTurnRight(self, a=45.0): self.SetBaseTurn(TURN[0] + flt(a))
    def isMoving(self): return False
    def __getattr__(self, n):
        if n[:2] == '__': raise AttributeError(n)
        return lambda *a: 0

def _stand_in(c):
    return c is not None and c is not CyCamera and (getattr(c, 'STAND_IN', 0) == 1 or getattr(c, '__module__', "") == 'cv4_advstart')

def _camera():
    """Puts CyCamera in the place of the stand-ins (the one that swallows every
    call, and cv4_advstart's, which only looks at a plot), also in the scripts
    that took one with their "import *". Again after each start of a game,
    which brings the stand-ins back."""
    C = L.GC[1]
    if C is None or not _stand_in(getattr(C, 'CyCamera', None)): return
    import __builtin__
    C.CyCamera = __builtin__.CyCamera = CyCamera
    for mod in sys.modules.values():
        try:
            if mod is not None and _stand_in(mod.__dict__.get('CyCamera')): mod.CyCamera = CyCamera
        except: pass
    L.log("camera: the scripts' CyCamera is the host's now")

PART = [None, ""]
def part():
    """Caveman2Cosmos puts scrolling panels, pull-downs and sliders into the main
    interface. They are drawn as a screen that leaves the rest alone. Returns
    the names of the widgets in it."""
    if 'ScreenResolution' not in sys.modules: return ()
    m = PART[0]
    if m is None: m = PART[0] = Model("MainInterface", 0); m.serial = 1000000
    m.W = L.W; m.ORDER = L.ORDER; m.dim = [0, 0, L.RES[0], L.RES[1]]
    kids = {}; mine = []; tips = []
    for n in L.ORDER:
        w = L.W[n]
        if w.kind == 'G' and n in ('Tooltip', 'PlotHelp'):      # above all else
            tips.append(n)
            for k, v in (('line', 22), ('style', 0), ('sel', {}), ('pick', 0), ('fixed', 1)): w.extra.setdefault(k, v)
            continue
        if w.parent in L.W: kids.setdefault(w.parent, []).append(n)
        elif w.kind in 'DHE' or (w.kind == 'P' and type(w.extra) is list): mine.append(n)
    mine += tips
    names = {}; todo = mine[:]
    while todo:
        n = todo.pop()
        if n in names: continue
        names[n] = 1; todo.extend(kids.get(n, []))
    w = Writer(m)
    for n in mine:
        if L.W[n].vis: w.one(n, 0, 0)
    PART[1] = ""
    if w.out: PART[1] = "SCREEN\t%d\t0\t0\t%d\t%d\t5\n%s\n" % (m.serial, L.RES[0], L.RES[1], "\n".join(w.out))
    return names

OVERLAYS = []           # screens without a widget that stay with the interface (setAlwaysShown)

def overlay_hover(x, y, click=0):
    """The mouse is over this plot (and was clicked there): the overlays' scripts hear of it the way the
    original tells them, through mouseOverPlot and update."""
    if not OVERLAYS: return 0
    import cv4_advstart as A, cv4_worldbuilder as W
    import CvScreensInterface as SI
    for m in OVERLAYS[:]:
        if m.ORDER:                     # it has widgets after all: an ordinary screen
            OVERLAYS.remove(m); OPEN.append(m); U.dirty(); continue
        try:
            if x >= 0 and y >= 0: A.PLOT[0] = L.GC[1].CyMap().plot(x, y)
            if hasattr(SI, 'mouseOverPlot'): SI.mouseOverPlot([m.enum])
            h = _handler(m.enum)
            if h is None: h = _overlay_handler(SI, m)
            if h is not None and hasattr(h, 'update'):
                held = W.HELD[0]
                if click: W.HELD[0] = held | 1; h.update(0.0)
                W.HELD[0] = held & ~1; h.update(0.0)
                W.HELD[0] = held
        except: L.oops('overlay ' + m.name)
    return 1

def _overlay_handler(SI, m):
    """A screen that takes no input is not in the scripts' table of handlers: found by its own name."""
    for k in dir(SI):
        o = getattr(SI, k, None)
        if hasattr(o, 'interfaceScreen') and hasattr(o, 'update') and getattr(o, '__class__', None) is not None \
           and o.__class__.__name__.lower() == ('Cv' + m.name).lower(): return o
    return None

def lines():
    if not OPEN: return _turn() + PART[1]
    m = OPEN[-1]
    if m.sent != m.rev:
        m.sent = m.rev
        m.text = "SCREEN\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n%s\n" % (
            m.serial, m.dim[0], m.dim[1], m.dim[2], m.dim[3], m.over or 2 * (not m.alone), m.esc, "\n".join(Writer(m).all()))
    return _turn() + m.text

# ---- input --------------------------------------------------------------------------

_hovers = {}
def _handler(enum):
    import CvScreensInterface as SI
    m = getattr(SI, 'HandleInputMap', None)
    if m is None: m = getattr(SI, 'screenMap', None)    # Caveman2Cosmos' name for it
    try: return m.get(enum)
    except: return None

def wants_hover(enum):
    """Whether the screen's script looks at the mouse coming and going."""
    if enum not in _hovers:
        r = False; c = getattr(_handler(enum), '__class__', None)
        for k in dir(c):
            f = getattr(getattr(c, k, None), 'im_func', None)
            if f is not None and 'NOTIFY_CURSOR_MOVE_ON' in f.func_code.co_names: r = True
        _hovers[enum] = r
    return _hovers[enum]

_tail = re.compile('^(.*?)([0-9]+)$')
class Input(object):
    """The original hands a script "Button12" as function "Button", ID 12."""
    def __init__(self, enum, name, code, wt=-1, d1=-1, d2=-1, data=0, right=0):
        m = _tail.match(name); self._id = -1
        if m: name = m.group(1); self._id = int(m.group(2))
        self._v = (enum, name, code, wt, d1, d2, data)
        F = L.GC[1].MouseFlags; self._f = int(F.MOUSE_LBUTTONUP)
        if right: self._f = int(F.MOUSE_RBUTTONUP)
        # Caveman2Cosmos reads the fields, not the functions.
        self.ePythonFileEnum = enum; self.szFunctionName = name; self.eNotifyCode = code
        self.iButtonType = wt; self.iData1 = d1; self.iData2 = d2; self.iData = data
        self.iItemID = self._id; self.uiFlags = self._f; self.bOption = False
        k = U.keys(); self.bShift = bool(k & 1); self.bCtrl = bool(k & 2); self.bAlt = bool(k & 4)
        self.iMouseX = self.iMouseY = 0
    def getPythonFile(self): return self._v[0]
    def getFunctionName(self): return self._v[1]
    def getNotifyCode(self): return self._v[2]
    def getButtonType(self): return self._v[3]
    def getData1(self): return self._v[4]
    def getData2(self): return self._v[5]
    def getData(self): return self._v[6]
    def getID(self): return self._id
    def getFlags(self): return self._f
    column = line = 0
    def getMouseX(self): return self.column
    def getMouseY(self): return self.line
    def getOption(self): return False
    def isShiftKeyDown(self): return bool(U.keys() & 1)
    def isCtrlKeyDown(self): return bool(U.keys() & 2)
    def isAltKeyDown(self): return bool(U.keys() & 4)
    def __getattr__(self, n):
        if n[:2] == '__': raise AttributeError(n)
        return lambda *a, **k: 0

def _main(verb, f):
    """Caveman2Cosmos' main interface shows its own tooltips."""
    if L.HUD[0] is None: return
    N = L.GC[1].NotifyCode
    code = {'on': N.NOTIFY_CURSOR_MOVE_ON, 'off': N.NOTIFY_CURSOR_MOVE_OFF, 'rclick': N.NOTIFY_CLICKED}[verb]
    d1 = num(f[3], -1)
    try: L.HUD[0].handleInput(Input(0, f[1], int(code), num(f[2], -1), d1, num(f[4], -1), d1, verb == 'rclick'))
    except: L.oops('main interface ' + f[1])
    U.dirty()

def main_key(code):
    """The main interface hears about a key before the game does. True: it took it."""
    h = L.HUD[0]
    if OPEN or h is None or 'ScreenResolution' not in sys.modules: return False
    N = L.GC[1].NotifyCode; r = 0
    try:
        r = h.handleInput(Input(0, "", 16, data=code)); h.handleInput(Input(0, "", 17, data=code))
    except: L.oops('main interface key %d' % code)
    U.dirty()
    return bool(r)

def close():
    if not OPEN: return
    m = OPEN[-1]
    if m.escape is not None: m.escape(); return
    Screen(m.name, m.enum).hideScreen()
    import CvScreensInterface as SI
    if not hasattr(SI, 'HandleCloseMap'):       # Caveman2Cosmos looks for the screen itself
        try: SI.onClose((m.enum,))
        except: L.oops('onClose')
        return
    s = SI.HandleCloseMap.get(m.enum)
    if s is not None:
        try: s.onClose()
        except: L.oops('onClose')

def act(line, log):
    """screen <verb> ...: what the player did in the open screen."""
    try:
        f = line.split('\t'); verb = f[0]
        if not OPEN:
            if verb in ('on', 'off', 'rclick'): _main(verb, f)
            if verb not in ('click', 'row', 'pick', 'slide', 'edit') or PART[0] is None: return
        if verb == 'close':
            if OPEN[-1].esc or OPEN[-1].escape is not None: close()
            return
        if verb == 'link':
            import CvScreensInterface as SI
            SI.linkToPedia([f[1].decode('utf-8', 'replace')])
            log("link %s -> %s" % (f[1], OPEN[-1].name)); return
        if verb == 'film': _film_over(OPEN[-1], num(f[1]), log); return
        name = f[1]
        if OPEN: m = OPEN[-1]; h = _handler(m.enum)
        else: m = PART[0]; h = L.HUD[0]; U.dirty()
        C = L.GC[1]; N = C.NotifyCode
        import cv4_worldbuilder as WB
        typed = u""
        if verb == 'edit': typed = unicode(''.join([chr(int(f[2][i:i + 2], 16)) for i in range(0, len(f[2]) - 1, 2)]), 'utf-8', 'replace')
        if name[:4] == WB.P:
            if verb == 'edit': WB.act(name, verb, typed, 0)
            elif verb in ('pick', 'slide'): WB.act(name, verb, num(f[2]), 0)
            else: WB.act(name, verb, num(f[3], -1), num(f[4], -1))
            log("screen %s: %s" % (m.name, line.replace('\t', ' '))); return
        if verb == 'pick':
            w = m.W.get(name)
            if w is None or w.kind != 'D': return
            w.d1 = num(f[2]); m.rev += 1
            i = Input(m.enum, name, int(N.NOTIFY_LISTBOX_ITEM_SELECTED), data=w.d1)
        elif verb == 'edit':
            w = m.W.get(name)
            if w is None or w.kind != 'E': return
            w.text = typed
            if num(f[3]) != 1: return
            i = Input(m.enum, name, int(N.NOTIFY_CHARACTER), data=int(C.InputTypes.KB_RETURN))
        elif verb == 'slide':
            w = m.W.get(name)
            if w is None or w.kind != 'H': return
            w.d1 = max(0, min(num(f[2]), w.d2)); m.rev += 1
            i = Input(m.enum, name, int(N.NOTIFY_SLIDER_NEWSTOP), data=w.extra + w.d1)
        elif verb == 'row':
            t = m.W[name].extra; s = t['sel']; r = num(f[2]); m.rev += 1
            if t['pick']:
                if U.keys() & 2 and r in s: del s[r]
                else:
                    if not U.keys() & 2: s.clear()
                    s[r] = 1
            # The script asks for the column as the mouse's X, the row as its Y.
            x = num(f[3]); col = 0
            while col < len(t['cols']) - 1 and x >= t['cols'][col][1] > 0:
                x -= t['cols'][col][1]; col += 1
            e = t['rows'][r].get(col, (u"", "", -1, -1, -1, 1)); wt, d1, d2 = e[2:5]
            i = Input(m.enum, name, int(N.NOTIFY_LISTBOX_ITEM_SELECTED), wt, d1, d2, r)
            i.column = col; i.line = r
            verb = 'click'
        else:
            wt, d1, d2 = num(f[2], -1), num(f[3], -1), num(f[4], -1)
            if verb == 'click' and wt == int(C.WidgetTypes.WIDGET_CLOSE_SCREEN): close(); return
            if name[:4] == '~as.':
                import cv4_advstart
                if verb == 'click': cv4_advstart.click(name, d1, d2)
                return
            if verb == 'click' and wt == int(C.WidgetTypes.WIDGET_WB_EXIT_BUTTON):
                import CvScreensInterface as SI
                SI.WorldBuilderExitCB(); return
            if verb == 'click' and WB.ON[0] and m.enum == _beside() and WB.widget(wt):
                log("screen %s: %s" % (m.name, line.replace('\t', ' '))); return
            code = N.NOTIFY_CLICKED
            if verb == 'on': code = N.NOTIFY_CURSOR_MOVE_ON
            elif verb == 'off': code = N.NOTIFY_CURSOR_MOVE_OFF
            i = Input(m.enum, name, int(code), wt, d1, d2, d1, verb == 'rclick')
        rc = 0
        if verb in ('pick', 'slide', 'edit'): wt = -1
        if h is not None:
            try: rc = h.handleInput(i)
            except: L.oops('screen %s %s' % (m.name, name)); rc = 1
        # What the script leaves alone is the DLL's: research, sliders, links.
        # A list's entry is followed even so: the pedia answers 1 to all of them.
        if verb == 'click' and (not rc or f[0] == 'row') and 0 <= wt < 100000 and wt != GENERAL[0] and (m in OPEN or m is PART[0]): rc = L.widget(wt, d1, d2)
        if WB.ON[0]: WB.draw(); U.dirty()
        if verb not in ('on', 'off'): log("screen %s: %s -> %s" % (m.name, line.replace('\t', ' '), rc))
    except: L.oops('screen action')

def update():
    """After orders were carried out: let the open screen catch up."""
    b = int(U.dirty_bits())
    for i in range(64):
        if b >> i & 1: BITS[i] = 1
    if not OPEN or not b: return
    m = OPEN[-1]
    import CvScreensInterface as SI, CvScreenEnums as E
    _updating[0] = 1
    try:
        try:
            if m.enum == E.TECH_CHOOSER:
                import cv4_advstart
                if cv4_advstart.SHOWN[0]: SI.techChooser.update(0.0)       # the points and the price
                _handler(m.enum).updateTechRecords(False)
            else:
                h = _handler(m.enum)
                if h is not None and hasattr(h, 'update'): h.update(0.0)
        except: L.oops('update ' + m.name)
    finally: _updating[0] = 0

def is_dirty(bit):
    if _updating[0]: return bool(BITS.get(int(bit)))
    return True

def set_dirty(bit, on):
    if on: BITS[int(bit)] = 1
    elif int(bit) in BITS: del BITS[int(bit)]
    if on: U.dirty()

def forget_layout():
    """The window has another size."""
    for m in MODELS.values(): m.persistent = False
