# cv4_hud_live.py - keeps the mod's main interface running.
#
# The mod's CvMainInterface describes the HUD through CyGInterfaceScreen calls:
# interfaceScreen() creates the widgets once, then updateScreen() and redraw()
# change them (hide, show, move, fill a list...). In retail the EXE owns the
# widgets. Here MainScreen does: it applies every call to a retained model, and
# snapshot() turns the model into the list of widgets that are really visible,
# in draw order and in absolute pixels. _cv4ui.hud() hands that to the host,
# which sends it to the engine.
#
# Loaded once and kept (state lives here); ui_bootstrap.py calls install().
# py2.4 ONLY: no ternaries / with / except-as / set-dict comprehensions.

import sys, os, re, time, struct
import _cv4ui as U
import cv4_popup

import Cv4Env
HERE = Cv4Env.host_dir + '/'
LOGFILE = HERE + 'hud_live.log'       # (LOG, below, is the game's event log)
_logged = {}

def log(s):
    try:
        f = open(LOGFILE, 'a'); f.write(s + "\n"); f.close()
    except: pass

def oops(where):
    # Each distinct failure once: these run several times a second.
    import traceback
    t = traceback.format_exc()
    if (where, t) in _logged: return
    _logged[(where, t)] = 1
    log("ERROR in %s\n%s" % (where, t))

def num(x, d=0):
    try: return int(x)
    except: return d

def flt(x, d=0.0):
    try: return float(x)
    except: return d


# ---- model -----------------------------------------------------------------

class Widget(object):
    __slots__ = ('kind', 'name', 'parent', 'x', 'y', 'w', 'h', 'tex', 'text',
                 'wt', 'd1', 'd2', 'vis', 'on', 'state', 'hit', 'just', 'font',
                 'style', 'extra', 'flow')
    def __init__(self, kind, name, parent, x, y, w, h):
        self.kind = kind; self.name = name; self.parent = parent
        self.x = num(x); self.y = num(y); self.w = num(w); self.h = num(h)
        self.tex = ""; self.text = u""; self.wt = -1; self.d1 = -1; self.d2 = -1
        self.vis = True; self.on = True; self.state = False; self.hit = True
        self.just = 1; self.font = 3; self.style = ""; self.extra = None
        self.flow = 0                      # attached: its panel places it
    def act(self, wt, d1, d2):
        self.wt = num(wt, -1); self.d1 = num(d1, -1); self.d2 = num(d2, -1)
        return self

class Nothing(object):
    # Return value of setters; some callers do arithmetic on it.
    def __int__(self): return 0
    def __nonzero__(self): return False
    def __getattr__(self, n):
        if n[:2] == '__': raise AttributeError(n)
        return self
    def __call__(self, *a, **k): return self
NOTHING = Nothing()

W = {}            # name -> Widget
ORDER = []        # names, back to front
HIDELISTS = {}
_tab = {}
RES = [1296, 759]
_unknown = {}

def _uni(s):
    if isinstance(s, unicode): return s
    if s is None: return u""
    try: return unicode(str(s), 'latin-1')
    except: return u""

_noname = [0]
def _put(w):
    if not w.name and w.parent: _noname[0] += 1; w.name = "~%d" % _noname[0]
    if 'ScreenResolution' in sys.modules and w.kind == 'P' and w.name in W:
        for k in [n for n in ORDER if W[n].parent == w.name]: MainScreen().deleteWidget(k)     # begins empty
    old = W.get(w.name)
    if old is None: ORDER.append(w.name)
    else: w.hit = old.hit
    if old is not None and not w.style: w.style = old.style
    W[w.name] = w
    return w

class MainScreen(object):
    """CyGInterfaceScreen for "MainInterface"."""
    def __init__(self, *a): self.W = W; self.ORDER = ORDER
    def _put(self, w): return _put(w)
    def getXResolution(self): return RES[0]
    def getYResolution(self): return RES[1]
    def centerX(self, x): return num(x) + (RES[0] - 1024) / 2
    def centerY(self, y): return num(y) + (RES[1] - 768) / 2
    def isActive(self): return True
    def isNone(self): return False
    def isPersistent(self): return True

    # panels, images, buttons
    def addPanel(self, name, title, helpt, bV, bH, x, y, w, h, style=0, *r):
        p = self._put(Widget('P', name, "", x, y, w, h)); p.text = _uni(title); p.extra = num(style)
    def addScrollPanel(self, name, title, x, y, w, h, style=0, *r):
        p = self._put(Widget('P', name, "", x, y, w, h)); p.extra = num(style)
        if 'ScreenResolution' in sys.modules: p.extra = [num(style), "", True, True]    # drawn by cv4_screens.part()
    def attachPanelAt(self, parent, name, title, helpt, bV, bS, style, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        p = self._put(Widget('P', name, parent, x, y, w, h).act(wt, d1, d2))
        p.text = _uni(title); p.extra = [num(style), "", bool(bV), bool(bS)]
    def addDropDownBoxGFC(self, name, x, y, w, *r):
        d = self._put(Widget('D', name, "", x, y, w, 24)); d.extra = []; d.d1 = 0
    def addPullDownString(self, name, text, typ=0, data=0, sel=False, *r):
        d = self.W.get(name)
        if d is None or d.kind != 'D': return
        d.extra.append([_uni(text), num(typ), num(data)])
        if sel: d.d1 = len(d.extra) - 1
    def getSelectedPullDownID(self, name):
        d = self.W.get(name)
        if d is None or d.kind != 'D': return 0
        return d.d1
    def getPullDownData(self, name, i):
        try: return self.W[name].extra[num(i)][2]
        except: return 0
    def addSlider(self, name, x, y, w, h, value, low, high, *r):
        if 'ScreenResolution' not in sys.modules: return
        s = self._put(Widget('H', name, "", x, y, w, h))
        s.d1 = num(value) - num(low); s.d2 = num(high) - num(low); s.extra = num(low)
    def setPanelSize(self, name, x, y, w, h):
        p = self.W.get(name)
        if p: p.x = num(x); p.y = num(y); p.w = num(w); p.h = num(h)
    def addDDSGFC(self, name, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('I', name, "", x, y, w, h).act(wt, d1, d2)).tex = tex
    def addDDSGFCAt(self, name, parent, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('I', name, parent, x, y, w, h).act(wt, d1, d2)).tex = tex
    def changeDDSGFC(self, name, tex, *r):
        w = self.W.get(name)
        if w: w.tex = tex
    changeImageButton = changeDDSGFC
    def setImageButton(self, name, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('B', name, "", x, y, w, h).act(wt, d1, d2)).tex = tex
    def setImageButtonAt(self, name, parent, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('B', name, parent, x, y, w, h).act(wt, d1, d2)).tex = tex
    def setButtonGFC(self, name, text, tex, x, y, w, h, wt=-1, d1=-1, d2=-1, style=0, *r):
        b = self._put(Widget('B', name, "", x, y, w, h).act(wt, d1, d2))
        b.tex = tex; b.text = _uni(text); b.extra = num(style)
    def addCheckBoxGFC(self, name, tex, hilite, x, y, w, h, wt=-1, d1=-1, d2=-1, style=0, *r):
        c = self._put(Widget('B', name, "", x, y, w, h).act(wt, d1, d2)); c.tex = tex; c.extra = num(style)
    def addCheckBoxGFCAt(self, parent, name, tex, hilite, x, y, w, h, wt=-1, d1=-1, d2=-1, style=0, *r):
        c = self._put(Widget('B', name, parent, x, y, w, h).act(wt, d1, d2)); c.tex = tex; c.extra = num(style)

    # text
    def setText(self, name, parent, text, just, x, y, z=0, font=0, wt=-1, d1=-1, d2=-1, *r):
        t = self._put(Widget('T', name, parent, x, y, 0, 0).act(wt, d1, d2))
        t.text = _uni(text); t.just = num(just, 1); t.font = num(font)
    setLabel = setText; setTextAt = setText; setLabelAt = setText
    def modifyLabel(self, name, text, just=1, *r):
        t = self.W.get(name)
        if t: t.text = _uni(text); t.just = num(just, 1)
    modifyString = modifyLabel
    def addMultilineText(self, name, text, x, y, w, h, wt=-1, d1=-1, d2=-1, just=1, *r):
        t = self._put(Widget('M', name, "", x, y, w, h).act(wt, d1, d2))
        t.text = _uni(text); t.just = num(just, 1)

    # bars: extra = {bar: [fraction, colour]}
    def addStackedBarGFC(self, name, x, y, w, h, bars, wt=-1, d1=-1, d2=-1, *r):
        self._bar(Widget('S', name, "", x, y, w, h).act(wt, d1, d2))
    def addStackedBarGFCAt(self, name, parent, x, y, w, h, bars, wt=-1, d1=-1, d2=-1, *r):
        self._bar(Widget('S', name, parent, x, y, w, h).act(wt, d1, d2))
    def _bar(self, w):
        old = self.W.get(w.name)
        self._put(w).extra = {}
        if old and old.kind == 'S': w.extra = old.extra
    def _seg(self, name, i):
        b = self.W.get(name)
        if b is None or b.kind != 'S': return [0, ""]
        return b.extra.setdefault(num(i), [0.0, ""])
    def setBarPercentage(self, name, i, f): self._seg(name, i)[0] = flt(f)
    def setStackedBarColors(self, name, i, c): self._seg(name, i)[1] = colour(num(c, -1))
    def setStackedBarColorsAlpha(self, name, i, c, a):
        k = colour(num(c, -1)).split(','); k[3] = str(int(flt(a) * 255)); self._seg(name, i)[1] = ",".join(k)
    def setStackedBarColorsRGB(self, name, i, r, g, b, a=1.0):
        self._seg(name, i)[1] = "%d,%d,%d,%d" % (num(r), num(g), num(b), int(flt(a, 1.0) * 255))

    # tables: extra = {'cols': [[title, width, just]], 'rows': [{col: (text, tex, wt, d1, d2, just)}]}
    def addTableControlGFC(self, name, ncol, x, y, w, h, *r):
        cols = []
        for i in range(max(1, num(ncol, 1))): cols.append([u"", 0, 1])
        self._put(Widget('G', name, "", x, y, w, h)).extra = {'cols': cols, 'rows': []}
    def _table(self, name):
        t = self.W.get(name)
        if t is None or t.kind != 'G': return None
        return t.extra
    def _col(self, name, i):
        t = self._table(name)
        if t is None: return [u"", 0, 1]
        i = num(i)
        while len(t['cols']) <= i: t['cols'].append([u"", 0, 1])
        return t['cols'][i]
    def setTableColumnHeader(self, name, i, title, width):
        c = self._col(name, i); c[0] = _uni(title); c[1] = num(width)
    def setTableColumnRightJustify(self, name, i): self._col(name, i)[2] = 2
    def setTableNumRows(self, name, n):
        t = self._table(name)
        if t is not None:
            del t['rows'][num(n):]
            while len(t['rows']) < num(n): t['rows'].append({})
    def getTableNumRows(self, name):
        t = self._table(name)
        if t is None: return 0
        return len(t['rows'])
    def appendTableRow(self, name):
        t = self._table(name)
        if t is None: return 0
        t['rows'].append({})
        return len(t['rows']) - 1
    def setTableText(self, name, col, row, text, tex="", wt=-1, d1=-1, d2=-1, just=1, *r):
        t = self._table(name)
        if t is None: return
        row = num(row)
        while len(t['rows']) <= row: t['rows'].append({})
        t['rows'][row][num(col)] = (_uni(text), tex, num(wt, -1), num(d1, -1), num(d2, -1), num(just, 1))
    setTableInt = setTableText

    # button lists: extra = {'n', 'bw', 'bh', 'rows': {row: [[tex, wt, d1, d2, enabled, pulse]]}}
    def addMultiListControlGFC(self, name, helpt, x, y, w, h, n, bw, bh, *r):
        self._put(Widget('L', name, "", x, y, w, h)).extra = {'n': num(n, 1), 'bw': num(bw, 32),
                                                         'bh': num(bh, 32), 'rows': {}}
    def _list(self, name):
        l = self.W.get(name)
        if l is None or l.kind != 'L': return None
        return l.extra
    def clearMultiList(self, name):
        l = self._list(name)
        if l is not None: l['rows'] = {}
    def appendMultiListButton(self, name, tex, row, wt=-1, d1=-1, d2=-1, opt=False):
        l = self._list(name)
        if l is not None:
            l['rows'].setdefault(num(row), []).append([tex, num(wt, -1), num(d1, -1), num(d2, -1), True, False])
    def _item(self, name, row, i):
        l = self._list(name)
        if l is None: return None
        r = l['rows'].get(num(row), [])
        if 0 <= num(i) < len(r): return r[num(i)]
        return None
    def selectMultiList(self, name, row, *r):
        # A city tab was chosen: bring its row to the top. Called on every
        # update, so only a new choice moves the list.
        l = self._list(name); row = num(row)
        if l is None or _tab.get(name) == row: return
        _tab[name] = row
        per = _per_line(self.W[name], l)[0]; line = 0
        for k in range(row): line += (len(l['rows'].get(k, [])) + per - 1) / per
        SCROLL[name] = line
    def disableMultiListButton(self, name, row, i, tex=""):
        b = self._item(name, row, i)
        if b is not None: b[4] = False
    def enableMultiListPulse(self, name, on, row, i):
        b = self._item(name, row, i)
        if b is not None: b[5] = bool(on)

    # things the engine draws itself
    def initMinimap(self, l, r, t, b, *rest):
        self._put(Widget('N', "minimap", "", l, t, num(r) - num(l), num(b) - num(t)))
    def addFlagWidgetGFC(self, name, x, y, w, h, player, wt=-1, d1=-1, d2=-1, *r):
        self._put(Widget('F', name, "", x, y, w, h).act(wt, d1, d2)).extra = num(player)
    def addSpecificUnitGraphicGFC(self, name, unit, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        try: self._model(name, "sel", "%d:%d" % (unit.getOwner(), unit.getID()), -1, x, y, w, h, wt, d1, d2, *r)
        except: pass
    # Models: the engine draws them. kind|type|index|tilt|turn|scale|background
    def _model(self, name, kind, typ, i, x, y, w, h, wt=-1, d1=-1, d2=-1, tilt=-20, turn=30, scale=1.0, back=False, *r):
        # Added again, it is on top again; scripts then send it to the back or not.
        self.moveToFront(name)
        self._put(Widget('U', name, "", x, y, w, h).act(wt, d1, d2)).extra = "%s|%s|%d|%g|%g|%g|%d" % (
            kind, typ, num(i), float(tilt), float(turn), float(scale), int(bool(back)))
    def addUnitGraphicGFC(self, name, i, x, y, w, h, *r):
        try: self._model(name, "unit", GC[0].getUnitInfo(num(i)).getType(), i, x, y, w, h, *r)
        except: pass
    def addBuildingGraphicGFC(self, name, i, x, y, w, h, *r):
        try: self._model(name, "building", GC[0].getBuildingInfo(num(i)).getType(), i, x, y, w, h, *r)
        except: pass
    def addImprovementGraphicGFC(self, name, i, x, y, w, h, *r):
        try: self._model(name, "improvement", GC[0].getImprovementInfo(num(i)).getType(), i, x, y, w, h, *r)
        except: pass
    def addBonusGraphicGFC(self, name, i, x, y, w, h, *r):
        try: self._model(name, "bonus", GC[0].getBonusInfo(num(i)).getType(), i, x, y, w, h, *r)
        except: pass
    # A look at a place on the map. "tilt" says whether its units are shown.
    def addPlotGraphicGFC(self, name, x, y, w, h, plot, dist=350, units=True, wt=-1, d1=-1, d2=-1, *r):
        try: self._model(name, "plot", "%d:%d" % (plot.getX(), plot.getY()), dist, x, y, w, h, wt, d1, d2, int(bool(units)), 0, 1)
        except: pass
    # Nearly every leader of the mod is a painted picture that fills the box.
    def addLeaderheadGFC(self, name, leader, attitude, x, y, w, h, wt=-1, d1=-1, d2=-1, *r):
        try: a = GC[0].getLeaderHeadInfo(num(leader))
        except: return
        tex = a.getLeaderHead() or ""
        if tex[-4:].lower() == ".nif":                     # a moving head
            self._model(name, "leader", tex.replace("\\", "/"), leader, x, y, w, h, wt, d1, d2, 0, 0, 1.0, True); return
        if tex[-4:].lower() not in (".dds", ".tga"):
            tex = a.getButton(); s = min(num(w), num(h), 128)
            x = num(x) + (num(w) - s) / 2; y = num(y) + (num(h) - s) / 2; w = h = s
        self._put(Widget('I', name, "", x, y, w, h).act(wt, d1, d2)).tex = tex

    # state
    def hide(self, name):
        w = self.W.get(name)
        if w: w.vis = False
    def show(self, name):
        w = self.W.get(name)
        if w: w.vis = True
    hideEndTurn = hide; showEndTurn = show
    def setEndTurnState(self, name, text):
        w = self.W.get(name)
        if w is None: return
        if w.kind == 'T': w.text = _uni(text)
        else: w.extra = str(text)          # "Red" / "Green"
    def registerHideList(self, names, n, i): HIDELISTS[num(i)] = list(names)
    def hideList(self, i):
        for n in HIDELISTS.get(num(i), []): self.hide(n)
    def enable(self, name, on):
        w = self.W.get(name)
        if w: w.on = bool(on)
    def setState(self, name, on):
        w = self.W.get(name)
        if w: w.state = bool(on)
    def setHitTest(self, name, h):
        w = self.W.get(name)
        if w: w.hit = (num(h) != NOHIT[0])
    def setStyle(self, name, style):
        w = self.W.get(name)
        if w: w.style = str(style)
    def moveItem(self, name, x, y, *r):
        w = self.W.get(name)
        if w: w.x = num(x); w.y = num(y)
    def moveToFront(self, name):
        if name in self.W: self.ORDER.remove(name); self.ORDER.append(name)
    def moveToBack(self, name):
        if name in self.W: self.ORDER.remove(name); self.ORDER.insert(0, name)
    def deleteWidget(self, name):
        if name not in self.W: return
        del self.W[name]; self.ORDER.remove(name)
        if 'ScreenResolution' in sys.modules:           # what stood in it goes too
            for k in [n for n in self.ORDER if self.W[n].parent == name]: self.deleteWidget(k)

    def setHelpTextArea(self, w, font, x, y, *r):
        # Where the mod wants help texts: they grow upward from y.
        HELPAREA[:] = [num(x), num(y), num(w)]

    def __getattr__(self, name):
        if name[:2] == '__': raise AttributeError(name)
        if name not in _unknown:
            _unknown[name] = 1
            if name not in SILENT: log("not handled: screen.%s" % name)
        def _m(*a, **k): return NOTHING
        return _m

SILENT = {'updateMinimap': 1, 'updateMinimapSection': 1, 'setMinimapMode': 1, 'showScreen': 1, 'setDimensions': 1, 'setMainInterface': 1, 'setForcedRedraw': 1,
          'setHelpTextString': 1, 'updateMinimapVisibility': 1,
          'updateMinimapColorFromMap': 1, 'setRenderInterfaceOnly': 1}
NOHIT = [-99]
SCROLL = {}            # table or button list -> first line shown
HELPAREA = [5, 600, 350]

# ---- interface state ---------------------------------------------------------

class Iface(object):
    """CyInterface. Selection comes from the host; the rest is what retail
    answers while the map is in view."""
    def __init__(self, show):
        self._show = show
        self._cache = []
    def getShowInterface(self):
        if self.isInAdvancedStart(): return GC[1].InterfaceVisibility.INTERFACE_ADVANCED_START
        import cv4_worldbuilder
        if cv4_worldbuilder.ON[0]: return GC[1].InterfaceVisibility.INTERFACE_MINIMAP_ONLY
        return self._show
    # the advanced start
    def isInAdvancedStart(self):
        import cv4_advstart
        return bool(cv4_advstart.SHOWN[0])
    def setWorldBuilder(self, on):
        import cv4_advstart
        if cv4_advstart.SHOWN[0]:
            if not on: cv4_advstart.leave()
        else: U.edit_mode(int(bool(on)))
    def isLeftMouseDown(self):
        import cv4_worldbuilder
        return bool(cv4_worldbuilder.HELD[0] & 1)
    def isRightMouseDown(self):
        import cv4_worldbuilder
        return bool(cv4_worldbuilder.HELD[0] & 2)
    def getMouseOverPlot(self):
        import cv4_advstart
        if cv4_advstart.PLOT[0] is None: return NOTHING
        return cv4_advstart.PLOT[0]
    def isDirty(self, bit):
        # redraw() is only called when something changed; screens are asked often.
        import cv4_screens
        return cv4_screens.is_dirty(bit)
    def setDirty(self, bit, on):
        import cv4_screens
        cv4_screens.set_dirty(bit, on)
    def checkFlashUpdate(self): return False
    def lookAtCityBuilding(self, city, building): U.look_city(num(city, -1))

    def _unit(self, s):
        o, i = s.split(':')
        u = GC[0].getPlayer(int(o)).getUnit(int(i))
        if u is None or u.isNone(): return None
        return u
    def _units(self, text):
        out = []
        if text:
            for s in text.split(','):
                u = self._unit(s)
                if u is not None: out.append(u)
        return out
    def getHeadSelectedUnit(self):
        s = U.selection()
        if not s: return None
        return self._unit(s.split(',')[0])
    def getSelectionUnit(self, i):
        l = self._units(U.selection())
        if 0 <= i < len(l): return l[i]
        return None
    def getLengthSelectionList(self):
        s = U.selection()
        if not s: return 0
        return s.count(',') + 1
    def countEntities(self, iType):
        n = 0
        for u in self._units(U.selection()):
            if u.getUnitType() == iType: n += 1
        return n
    def getSelectionPlot(self):
        u = self.getHeadSelectedUnit()
        if u is None: return None
        return u.plot()
    def mirrorsSelectionGroup(self): return bool(U.mirrors())
    def getNumVisibleUnits(self):
        s = U.plot_units()
        if not s: return 0
        return s.count(',') + 1
    def cacheInterfacePlotUnits(self, plot):
        self._cache = self._units(U.plot_units())
        self.getPlotListOffset()        # the DLL asks for the same number when a slot is clicked
    def getNumCachedInterfacePlotUnits(self): return len(self._cache)
    def getCachedInterfacePlotUnit(self, i):
        if 0 <= i < len(self._cache): return self._cache[i]
        return None
    def getInterfacePlotUnit(self, plot, i):
        l = self._units(U.plot_units())
        if 0 <= i < len(l): return l[i]
        return None
    def getPlotListColumn(self): return 0
    def getPlotListOffset(self):
        """The slot of the first unit. The list's rows fill from the bottom, as in the
        original: the rows that stay empty are the upper ones (in a city only the
        lowest row is used). The script adds this to its slot numbers and the DLL
        takes it off again (CvDLLWidgetData, WIDGET_PLOT_LIST)."""
        off = 0
        try:
            per = HUD[0].numPlotListButtons(); rows = GC[0].getMAX_PLOT_LIST_ROWS()
            need = 1
            if not self.isCityScreenUp(): need = max(1, min(rows, (self.getNumVisibleUnits() + per - 1) / per))
            off = (rows - need) * per
        except: off = 0
        U.plot_offset(off)
        return off

    def canHandleAction(self, i, vis): return _real(int(i)) and bool(U.can(int(i), int(bool(vis))))
    def getActionsToShow(self):
        # The host tests the candidates in one call; a mod has thousands of actions. Only
        # real, visible ones are asked about: the rules fault on the others.
        g = GC[0]
        if -2 not in _stale:
            _real(0)
            _stale[-2] = ' '.join([str(i) for i in xrange(g.getNumActionInfos())
                                   if _real(i) and g.getActionInfo(i).isVisible()])
        return tuple([int(x) for x in U.can_list(_stale[-2], 1).split()])
    def getInterfaceMode(self): return GC[1].InterfaceModeTypes(U.mode())
    def setInterfaceMode(self, m): U.mode(int(m))
    def selectUnit(self, u, *a): U.select(u.getOwner(), u.getID())
    def clearSelectionList(self): U.select(-1, -1)

    # messages
    def addMessage(self, player, force, seconds, text, sound="", kind=0, icon="", color=-1, *a):
        if num(player) == GC[2].getActivePlayer():
            say(seconds, color, text); U.dirty(); play(sound)
    def playGeneralSound(self, sound, *a): play(sound)
    def addImmediateMessage(self, text, sound=""):
        play(sound)
        if not str(text.encode('ascii', 'replace')).startswith("DEBUG"):
            say(8, -1, text); U.dirty()
    def addQuestMessage(self, player, text, *a): self.addMessage(player, True, 10, text)
    def addCombatMessage(self, player, text, *a):
        if num(player) == GC[2].getActivePlayer(): say(-1, -1, text)
    def toggleTurnLog(self, *a): show_log()
    showTurnLog = toggleTurnLog
    def setShowInterface(self, v):
        self._show = v; U.dirty()
    def lookAtCityOffset(self, i):
        try: U.look_city(num(i))
        except: oops('lookAtCityOffset')
    def isOneCitySelected(self): return len(self._cities()) == 1
    def getHelpString(self): return u""
    def getGotoPlot(self): return None
    def exitingToMainMenu(self, *a): U.restart("", "")
    # cities
    def _cities(self):
        s = U.cities()
        if s[:1] == '+': s = s[1:]
        out = []
        if s:
            for k in s.split(','):
                o, i = k.split(':')
                c = GC[0].getPlayer(int(o)).getCity(int(i))
                if c is not None and not c.isNone(): out.append(c)
        return out
    def getHeadSelectedCity(self):
        l = self._cities()
        if l: return l[0]
        return None
    def isCityScreenUp(self): return U.cities()[:1] == '+'
    def isCitySelection(self): return U.cities() not in ('', '+')
    def isCitySelected(self, c):
        k = "%d:%d" % (c.getOwner(), c.getID())
        return k in U.cities().lstrip('+').split(',')
    def selectCity(self, c, *a): U.select_city(c.getOwner(), c.getID())
    def addSelectedCity(self, c, *a): U.select_city(c.getOwner(), c.getID(), 1)
    def clearSelectedCities(self): U.select_city(-1, -1)
    def shiftKey(self): return bool(U.keys() & 1)
    def ctrlKey(self): return bool(U.keys() & 2)
    def altKey(self): return bool(U.keys() & 4)
    def getCityTabSelectionRow(self): return U.city_tab()
    def getNumOrdersQueued(self):
        c = self.getHeadSelectedCity()
        if c is None: return 0
        return c.getOrderQueueLength()
    def _order(self, i):
        o = U.order(i)
        if not o: return (-1, -1, -1, 0)
        return [int(v) for v in o.split(' ')]
    def getOrderNodeType(self, i):
        return GC[1].OrderTypes(self._order(i)[0])
    def getOrderNodeData1(self, i):
        return self._order(i)[1]
    def getOrderNodeData2(self, i):
        return self._order(i)[2]
    def getOrderNodeSave(self, i):
        return bool(self._order(i)[3])
    def shouldDisplayReturn(self): return self.isCitySelection()
    def determineWidth(self, s):
        # Sylfaen 16 px averages just under 8 px a character; icons are ~20.
        t = re.sub(u'<[^>]*>', u'', markup(_uni(s)))
        n = 0
        for c in t:
            if ord(c) >= 0x2100: n += 20
            elif c in u" |.,'il": n += 4
            else: n += 8
        return n
    def getEndTurnState(self):
        E = GC[1].EndTurnButtonStates
        if self._moves_left(): return E.END_TURN_OVER_DARK
        return E.END_TURN_GO
    def _moves_left(self): return bool(U.ready())
    def _my_turn(self):
        try: return GC[0].getActivePlayer().isTurnActive()
        except: return False
    def shouldDisplayEndTurnButton(self): return self._my_turn() and not self.isCitySelection()
    def shouldDisplayEndTurn(self): return self.shouldDisplayEndTurnButton() and not self._moves_left()
    def shouldDisplayWaitingOthers(self): return not self._my_turn() and not self.isCitySelection()
    def shouldDisplayFlag(self): return not self.isCitySelection()
    def shouldDisplayUnitModel(self): return True
    def shouldShowResearchButtons(self):
        if self.isCityScreenUp(): return False
        try: return GC[0].getActivePlayer().getCurrentResearch() == -1
        except: return False
    def isScoresVisible(self): return VIEW['ScoresVisible']

    def __getattr__(self, name):
        if name[:2] == '__': raise AttributeError(name)
        for p in ('should', 'can', 'is', 'has', 'alt', 'shift', 'ctrl', 'no'):
            if name.startswith(p):
                return lambda *a, **k: False
        if name.startswith('getHead'): return lambda *a, **k: None
        if name.startswith('getNum'): return lambda *a, **k: 0
        return lambda *a, **k: NOTHING

GC = [None, None]        # CyGlobalContext(), CvPythonExtensions
_colours = {}
_stale = {}

def _real(i):
    """False for actions of religions and corporations that do not exist: the DLL
    lists its actions before the host cuts both lists down to the mod's own."""
    if not _stale:
        _stale[-1] = 1
        g = GC[0]
        rel = g.getInfoTypeForString('MISSION_SPREAD')
        corp = g.getInfoTypeForString('MISSION_SPREAD_CORPORATION')
        for k in xrange(g.getNumActionInfos()):
            a = g.getActionInfo(k); m = a.getMissionType()
            if (m == rel and a.getMissionData() >= g.getNumReligionInfos()) or \
               (m == corp and a.getMissionData() >= g.getNumCorporationInfos()): _stale[k] = 1
    return i not in _stale

def colour(i):
    if i not in _colours:
        try:
            c = GC[0].getColorInfo(i).getColor()
            _colours[i] = "%d,%d,%d,%d" % (round(c.r * 255), round(c.g * 255), round(c.b * 255), round(c.a * 255))
        except: _colours[i] = "255,255,255,255"
    return _colours[i]

_code = re.compile(u'\\[([A-Z0-9_]+|\\\\[A-Z]+|[\\\\/]?(?:LINK|BOLD|ITALIC|TAB|SPACE|NEWLINE|PARAGRAPH|Paragraph|H1|H2)[^\\]]*)\\]')
_codes = {}

def _translate(m):
    k = m.group(1)
    if k in _codes: return _codes[k]
    r = u""
    if k[:9] == 'Paragraph': r = u"\n"
    # Headings start a line of their own (3 becomes the line break).
    if k == 'H1': r = u'\x03<font=4b>'
    elif k == 'H2': r = u'\x03<font=3b>'
    elif k == 'BOLD': r = u'<font=+b>'
    elif k[1:] in ('H1', 'H2', 'BOLD'): r = u'</font>'
    elif k == 'COLOR_REVERT': r = u'</color>'
    elif k.startswith('COLOR_'):
        i = GC[0].getInfoTypeForString(str(k))
        if i >= 0: r = u'<color=%s>' % colour(i)
    elif k.startswith('ICON_'):
        s = SYMBOLS.get(k[5:])
        if s is None:                   # a mod's own symbol: [ICON_CRIME] is FontSymbols.CRIME_CHAR
            try: s = int(getattr(GC[1].FontSymbols, str(k[5:]) + '_CHAR'))
            except: s = None
        if s is not None: r = unichr(max(32, GC[2].getSymbolID(s)))
        else:
            for typ, get in (('YIELD_', 'getYieldInfo'), ('COMMERCE_', 'getCommerceInfo'),
                             ('BONUS_', 'getBonusInfo')):
                i = -1
                try: i = GC[0].getInfoTypeForString(typ + str(k[5:]))
                except: pass
                if i >= 0:
                    r = unichr(getattr(GC[0], get)(i).getChar()); break
    elif k.startswith('NEWLINE') or k.startswith('PARAGRAPH'): r = u"\n"
    elif k == 'TAB' or k == 'SPACE': r = u" "
    elif k[:5] == 'LINK=': r = u"<link=%s>" % k[5:]     # to the Civilopedia
    elif k == u'\\LINK' or k == '/LINK': r = u"</link>"
    elif k[1:7] != 'ITALIC' and k[:6] != 'ITALIC': r = m.group(0)     # a key's name, like [F12]
    _codes[k] = r
    return r

SYMBOLS = {'HAPPY': 0, 'UNHAPPY': 1, 'HEALTHY': 2, 'UNHEALTHY': 3, 'BULLET': 4, 'STRENGTH': 5,
           'MOVES': 6, 'RELIGION': 7, 'STAR': 8, 'SILVER_STAR': 9, 'TRADE': 10, 'DEFENSE': 11,
           'GREATPEOPLE': 12, 'BAD_GOLD': 13, 'BAD_FOOD': 14, 'EATENFOOD': 15, 'GOLDENAGE': 16,
           'ANGRYPOP': 17, 'OPENBORDERS': 18, 'DEFENSIVEPACT': 19, 'MAP': 20, 'OCCUPATION': 21,
           'POWER': 22}

def icons(s):
    """[ICON_GOLD] and the like, which the original replaces before a script sees the text."""
    if u'[ICON_' not in s: return s
    try: return re.sub(u'\\[(ICON_[A-Z0-9_]+)\\]', lambda m: _translate(m) or m.group(0), s)
    except: return s

def markup(s):
    if u'[' in s:
        s = s.replace(u'[SPACE]', u' ')
        s = _code.sub(_translate, s)
        if u'\x03' in s:
            if s[0] == u'\x03': s = s[1:]
            s = s.replace(u'\n\x03', u'\n').replace(u'\x03', u'\n')
    if u'&#' in s: s = _number.sub(_letter, s)
    return s

_number = re.compile(u'&#([0-9]{2,5});?')
def _letter(m): return unichr(min(int(m.group(1)), 0xffff))

# ---- textures ------------------------------------------------------------------

_tex = {}
_styles = [{}]
_roots = [[], []]        # Assets dirs, Resource dirs

def _find(rel, roots):
    t = rel.replace("/", "\\").strip().lstrip("\\")
    for r in roots:
        if os.path.isfile(r + "\\" + t): return (r + "\\" + t).replace("\\", "/")
    return ""

_packs = {}
def _find_first(rel, roots):
    """As _find, but a folder further down is not asked while one before it has
    .fpk archives that may hold the file: a mod's packed picture goes before the
    game's loose one. Then '': the engine, which reads the archives, looks in the
    same order of folders."""
    t = rel.replace("/", "\\").strip().lstrip("\\")
    for r in roots:
        if os.path.isfile(r + "\\" + t): return (r + "\\" + t).replace("\\", "/")
        if r not in _packs:
            try: _packs[r] = bool([n for n in os.listdir(r) if n.lower().endswith('.fpk')])
            except: _packs[r] = False
        if _packs[r]: return ""
    return ""

def texture(tex, style):
    """'path' or 'path|cols|rows|col|row'. Files that are not loose keep their
    relative name; the engine looks those up in the .fpk archives."""
    try: t = str(tex).strip()
    except: t = ""
    k = (t, style)
    if k in _tex: return _tex[k]
    r = ""
    if t:
        parts = [p.strip() for p in t.split(",")]
        if len(parts) >= 2 and not parts[0]: parts = parts[1:]
        r = _find_first(parts[0], _roots[0]) or parts[0]
        # ",picture,sheet,column,row": the sheet's cell counts. The picture is
        # often only a stand-in (Aesthetics names Corporation.dds).
        f = ""; c = 8; n = 16
        if len(parts) == 4: f = _find(parts[1], _roots[0])
        if f:
            try: h, w = struct.unpack('<II', open(f, 'rb').read(20)[12:20]); c = w / 64; n = h / 64
            except: pass
            if not (0 < num(parts[2]) <= c and 0 < num(parts[3]) <= n): f = ""
        if len(parts) == 4 and (f or not parts[0]):
            r = "%s|%d|%d|%d|%d" % (f or parts[1], c, n, num(parts[2]) - 1, num(parts[3]) - 1)
    elif style in _styles[0]:
        atlas, c, n, x, y = _styles[0][style]
        f = _find(atlas, _roots[1])
        if f: r = "%s|%d|%d|%d|%d" % (f, c, n, x, y)
    _tex[k] = r
    return r

# ---- model -> visible widgets ------------------------------------------------

def _utf(s):
    return markup(s).replace(u"\t", u" ").replace(u"\r", u"").replace(u"\n", u"\x01") \
                    .replace(u"\x00", u"").encode('utf-8')

def _scroll(name, lines, fit):
    s = max(0, min(SCROLL.get(name, 0), lines - fit))
    if name in SCROLL: SCROLL[name] = s
    return s

def city_lines(out):
    """The camera and the map belong to the engine: tell it which city is open,
    and what its plots yield. Layout in cv4_ipc.h."""
    n, look, lx, ly = U.look().split(' ')
    if int(look) == -2: out.append("LOOK\t%s\t%s\t%s" % (n, lx, ly))    # the unit chosen for the player
    elif int(n):
        c = GC[0].getActivePlayer().getCity(int(look))
        if c is not None and not c.isNone(): out.append("LOOK\t%s\t%d\t%d" % (n, c.getX(), c.getY()))
    if U.cities()[:1] != '+': return
    l = GC[1].CyInterface()._cities()
    if not l: return
    c = l[0]
    out.append("CITY\t%d\t%d\t%d" % (c.getX(), c.getY(), c.getID()))
    if c.getTeam() != GC[2].getActiveTeam(): return
    Y = GC[1].YieldTypes
    for i in range(37):
        p = c.getCityIndexPlot(i)
        if p is None or p.isNone(): continue
        work = c.isWorkingPlotByIndex(i)
        if not work and not c.canWork(p): continue
        out.append("WORK\t%d\t%d\t%d\t%d\t%d\t%d" % (p.getX(), p.getY(), int(work),
            p.calculateYield(Y.YIELD_FOOD, True), p.calculateYield(Y.YIELD_PRODUCTION, True),
            p.calculateYield(Y.YIELD_COMMERCE, True)))

# Numbers that belong in the middle of a round picture. The scripts place them by the
# original's text widths, so with our font they would sit beside the middle.
CENTRED = {'ACText': 'EndTurnButton', 'xUPT': 'xUPTButton'}

def snapshot():
    out = ["HUD\t%d\t%d\t%s\t%d\t%d" % (RES[0], RES[1], U.selection(), U.mode(), GC[2].getActivePlayer())]
    city_lines(out)
    def row(kind, w, x, y, ww, hh, tex, wt, d1, d2, on, extra, text, just=1, font=3):
        fl = 0
        if on: fl |= 1
        if w.state: fl |= 2
        if w.hit: fl |= 4
        out.append("%s\t%s\t%d\t%d\t%d\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%s" % (
            kind, w.name, x, y, ww, hh, tex, wt, d1, d2, fl, just, font, extra, text))
    origin = {}
    import cv4_screens
    apart = cv4_screens.part()
    def place(name):
        # (x, y) of a visible parent, or None when any ancestor is hidden
        if not name or name == "Background": return (0, 0)
        if name in origin: return origin[name]
        origin[name] = (0, 0)              # breaks cycles
        p = W.get(name)
        if p is None: r = (0, 0)
        elif not p.vis: r = None
        else:
            r = place(p.parent)
            if r is not None: r = (r[0] + p.x, r[1] + p.y)
        origin[name] = r
        return r
    for n in ORDER:
        w = W[n]
        if not w.vis or n in apart: continue
        o = place(w.parent)
        if o is None: continue
        x = o[0] + w.x; y = o[1] + w.y
        k = w.kind
        if k == 'L':
            l = w.extra; bw = l['bw']; bh = l['bh']; cy = y
            per, lines = _per_line(w, l)
            rows = l['rows'].keys(); rows.sort()
            shown = max(1, (w.h + 2) / max(1, bh))
            skip = _scroll(n, lines, shown)
            if skip or lines > shown:
                row('Z', w, x, y, w.w, w.h, "", -1, ORDER.index(n), -1, True, "list:%d:%d:%d" % (skip, shown, lines), "")
            cy -= skip * bh
            for r in rows:
                i = 0
                for b in l['rows'][r]:
                    if i and i % per == 0: cy += bh
                    if cy + bh > y + w.h + 2: break
                    if cy < y:
                        i += 1
                        continue
                    pulse = ""
                    if b[5]: pulse = "pulse"
                    row('B', w, x + (i % per) * bw, cy, bw, bh, texture(b[0], ""),
                        b[1], b[2], b[3], b[4], pulse, "")
                    i += 1
                if i: cy += bh
        elif k == 'G':
            t = w.extra; cx = x; cols = t['cols']
            known = 0; free = 0
            for c in cols:
                known += c[1]
                if c[1] <= 0: free += 1
            head = 0
            for c in cols:
                if c[0]: head = 22
            fit = max(1, (w.h - head - 4) / 20)
            skip = _scroll(n, len(t['rows']), fit)
            row('Z', w, x, y, w.w, w.h, "", -1, ORDER.index(n), -1, True,
                "table:%d:%d:%d" % (skip, fit, len(t['rows'])), "")
            for ci in range(len(cols)):
                c = cols[ci]; cw = c[1]
                if cw <= 0: cw = max(0, w.w - known) / free
                if c[0]: row('T', w, cx + 3, y + 1, cw, 0, "", -1, -1, -1, True, "", _utf(c[0]))
                cy = y + head
                for r in t['rows'][skip:skip + fit]:
                    e = r.get(ci)
                    if e is not None:
                        tx = cx + 3
                        if e[1]:
                            row('I', w, tx, cy, 18, 18, texture(e[1], ""), e[2], e[3], e[4], True, "", "")
                            tx += 20
                        j = e[5]
                        if c[2] == 2: j = 2
                        if j & 2: tx = cx + cw - 3
                        elif j & 4: tx = cx + cw / 2
                        if e[0]: row('T', w, tx, cy, cw, 0, "", e[2], e[3], e[4], True, "", _utf(e[0]), j)
                    cy += 20
                cx += cw
        elif k == 'S':
            seg = []
            bars = w.extra.keys(); bars.sort()
            for b in bars:
                if w.extra[b][1]: seg.append("%.4f:%s" % (w.extra[b][0], w.extra[b][1]))
            row('S', w, x, y, w.w, w.h, "", w.wt, w.d1, w.d2, w.on, ";".join(seg), "")
        else:
            if k == 'T' and not w.text: continue
            ex = w.style
            if k in ('U', 'N'): ex = str(w.extra)
            elif k == 'F': ex = "flag||%d|0|0|1|0" % w.extra
            elif k == 'T' and CENTRED.get(w.name) in W:
                b = W[CENTRED[w.name]]
                ex = "mid:%d,%d" % (b.x + b.w / 2, b.y + b.h / 2)
            elif w.style == 'Button_HUDEndTurn_Style': ex = "endturn:" + str(w.extra)
            elif k == 'B' and not w.style and w.extra is not None: ex = "#%s" % w.extra
            elif k == 'P' and not w.style: ex = "#%s" % w.extra
            row(k, w, x, y, w.w, w.h, texture(w.tex, w.style), w.wt, w.d1, w.d2, w.on, ex,
                _utf(w.text), w.just, w.font)
    return "\n".join(out) + "\n"

# ---- driver --------------------------------------------------------------------

QUIET_LAST = [None]
def popup_lines():
    """The open pop-up window, layout in cv4_ipc.h."""
    s = U.popup()
    if s and cv4_popup.quiet():
        # Passed over unseen; one that does not go away on OK is shown after all.
        serial = int(s.split(u"\x02")[0].split(u"\x03")[0])
        if QUIET_LAST[0] != serial:
            QUIET_LAST[0] = serial; U.popup_click(serial, -1)
            return ""
    p = cv4_popup.current()
    if not s or getattr(p, "first", 0): return script_popup()
    parts = s.split(u"\x02")
    head = parts[0].split(u"\x03")
    while len(head) < 5: head.append(u"0")
    out = ["POPUP\t%d\t%d\t%d\t%d\t%d" % (int(head[0]), int(head[1]), int(head[2]), int(head[3]), int(head[4]))]
    i = 0
    for p in parts[1:]:
        kind, wt, d1, d2, on, just, icon, text = p.split(u"\x03", 7)
        tex = ""
        if icon: tex = texture(icon.encode('latin-1', 'replace'), "")
        out.append("PART\t%d\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s" % (
            i, str(kind), str(wt), str(d1), str(d2), str(on), str(just), tex, _utf(text)))
        i += 1
    return "\n".join(out) + "\n"

def picture_size(path, a, b):
    """addDDS takes (height, width), though some scripts pass width first: use
    the way round that is nearer to the picture's own shape."""
    try:
        import struct
        f = open(path, 'rb')
        try: h, w = struct.unpack('<II', f.read(20)[12:20])
        finally: f.close()
        r = float(w) / h
        if abs(float(a) / b - r) * b * a < abs(float(b) / a - r) * a * b: return a, b
    except: pass
    return b, a

def script_popup():
    """One the mod's scripts built themselves (cv4_popup.CyPopup)."""
    p = cv4_popup.current()
    if p is None: return ""
    out = ["POPUP\t%d\t%d\t%d" % (p.serial, int(p.ok), p.escape)]
    i = 0
    for q in p.parts:
        tex = ""
        if q.icon: tex = texture(q.icon, "")
        a, b = -1, -1
        if q.kind == 'i': a, b = picture_size(tex, q.w, q.h)
        if q.kind == 'e': a = q.w
        if q.kind in 'vVZ': a, b = q.w, q.h
        if q.wt >= 0: a, b = p.serial, i
        out.append("PART\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%s\t%s" % (
            i, q.kind, q.wt, a, b, q.on, q.just, tex, _utf(q.t)))
        i += 1
    return "\n".join(out) + "\n"

def edit(serial, item, text):
    """The player typed into a pop-up; sent just before the answer."""
    try:
        t = ''.join([chr(int(text[i:i + 2], 16)) for i in range(0, len(text) - 1, 2)])
        if serial >= cv4_popup.FIRST: cv4_popup.edit(serial, item, unicode(t, 'utf-8', 'replace'))
        else: U.popup_edit(serial, item, t)
    except: oops('edit')

def play(script, *at):
    """A sound by its ScriptID; at: where, in world units."""
    try:
        s = str(script).strip()
        if s[:2] != 'AS' or ' ' in s: return
        if len(at) >= 2: U.sound("P %s %d %d" % (s, flt(at[0]), flt(at[1])))
        else: U.sound("P " + s)
    except: oops('play')

class CyAudioGame(object):
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return lambda *a: 0
    def Play2DSound(self, s): play(s)
    def Play3DSound(self, s, x, y, z): play(s, x, y)

class CyStatistics(object):
    """What a player built, killed and lost. The DLL counts; the EXE only handed it on."""
    def getPlayerNumCitiesBuilt(self, p): return U.stat(0, num(p), 0)
    def getPlayerNumCitiesRazed(self, p): return U.stat(1, num(p), 0)
    def getPlayerNumUnitsBuilt(self, p, i): return U.stat(2, num(p), num(i))
    def getPlayerNumUnitsKilled(self, p, i): return U.stat(3, num(p), num(i))
    def getPlayerNumUnitsLost(self, p, i): return U.stat(4, num(p), num(i))
    def getPlayerNumBuildingsBuilt(self, p, i): return U.stat(5, num(p), num(i))
    def getPlayerReligionFounded(self, p, i): return bool(U.stat(6, num(p), num(i)))
    def getPlayerNumGoldenAges(self, p): return U.stat(7, num(p), 0)
    def getPlayerTimePlayed(self, p): return 0

MSGS = []          # [seq, gone after, line]
_mseq = [0]

def say(seconds, color, text):
    """A message to the player, shown over the map for some seconds."""
    rgb = "255,255,255"
    try:
        if num(color) >= 0:
            c = GC[0].getColorInfo(num(color)).getColor()
            rgb = "%d,%d,%d" % (c.r * 255, c.g * 255, c.b * 255)
    except: pass
    try: turn = GC[2].getGameTurn()
    except: turn = 0
    LOG.append((turn, rgb, _uni(text))); del LOG[:-300]
    if num(seconds) < 0: return             # a fight's report: only the log has it
    seconds = max(4, min(30, num(seconds)))
    _mseq[0] += 1
    MSGS.append([_mseq[0], time.time() + seconds, "MSG\t%d\t%d\t%s\t%s" % (_mseq[0], seconds, rgb, _utf(text))])
    del MSGS[:-12]

def _per_line(w, l):
    """Buttons a line and lines of a list of buttons. A list too long for its box
    keeps 12 px at the right free for the scroll bar."""
    bw = max(1, l['bw']); bh = max(1, l['bh'])
    for room in (w.w, w.w - 12):
        per = max(1, room / bw); lines = 0
        for r in l['rows'].values(): lines += (len(r) + per - 1) / per
        if lines <= max(1, (w.h + 2) / bh): break
    return per, lines

LOG = []           # (turn, "r,g,b", text): all that was said, for the event log

def show_log():
    """The event log, as CONTROL_TURN_LOG opens it; asked again, it closes."""
    try:
        import cv4_popup
        for p in cv4_popup.QUEUE:
            if getattr(p, 'log', 0):
                cv4_popup.QUEUE.remove(p); U.dirty(); return
        p = cv4_popup.CyPopup(); p.log = 1
        p.setHeaderString(GC[1].CyTranslator().getText("TXT_KEY_EVENT_LOG", ()))
        lines = []; last = None
        for turn, rgb, t in LOG[-40:]:
            if turn != last:
                last = turn
                lines.append(u"<color=255,255,0,255>%s</color>" % _uni(GC[1].CyGameTextMgr().getTimeStr(turn, False)))
            if rgb != "255,255,255": t = u"<color=%s,255>%s</color>" % (rgb, t)
            lines.append(t)
        p.setBodyString(u"\n".join(lines), 1)
        p.launch(True)
    except: oops('event log')

def message_lines():
    if U.turn_log(): show_log()
    s = U.messages()
    if s:
        for m in s.split(u"\x02"):
            sec, col, t = m.split(u"\x03", 2)
            say(sec, col, t)
    now = time.time()
    while MSGS and MSGS[0][1] < now: del MSGS[0]
    return "".join([m[2] + "\n" for m in MSGS])

def help_text(seq, text):
    """Answer to 'ui help': shown while the engine still waits for this seq."""
    _state['help'] = "HELP\t%d\t%d\t%d\t%d\t%s\n" % (
        seq, HELPAREA[0], HELPAREA[1], HELPAREA[2], _utf(text.strip()))
    publish()

_signs = [None, ""]
def sign_lines():
    """The names on the map: landmarks, and the active player's own signs."""
    import cv4_globe
    raw = U.signs(); me = GC[2].getActivePlayer()
    key = (raw, me, cv4_globe.strategy(), cv4_globe.FROM[0])
    if _signs[0] != key:
        import cv4_saves
        out = []; all = cv4_saves.signs()
        for kind, x, y, who, t in all:
            if kind != 0 or who not in (-1, me) or not t.strip(): continue
            if t[:4] == u'TXT_' or t[:5] == u'TEXT_': t = _name(t)
            out.append("SIGN\t%d\t%d\t%d\t%s\n" % (x, y, who, _utf(t.strip())))
        _signs[0] = key; _signs[1] = "".join(out) + cv4_globe.line_lines(all, me)
    return _signs[1]

def _name(key):
    import _cv4host
    try: return _cv4host.get_text(str(key))
    except: return key

def publish():
    if _state['base'] is None: return
    try: p = popup_lines()
    except: oops('popup'); p = ""
    try: m = message_lines()
    except: oops('messages'); m = ""
    try:
        import cv4_screens
        import cv4_advstart
        import cv4_worldbuilder
        w = cv4_advstart.lines() + cv4_worldbuilder.lines() + cv4_screens.lines()
    except: oops('screen'); w = ""
    try: g = sign_lines()
    except: oops('signs'); g = ""
    try: g += view_lines()
    except: oops('map view')
    try: g += U.marks()
    except: oops('marks')
    s = _state['base'] + _state.get('path', "") + _state.get('far', "") + g + w + p + m + _state['help']
    if U.done(): s += "QUIT\n"
    if _asked[0]: s += "MOUSE\n"
    if 'ScreenResolution' in sys.modules: s += "HOVER\n"
    if s != _state['last']:
        _state['last'] = s
        U.hud(s)

def menu_screen(id, w, h):
    """A screen over the main menu, before there is a game."""
    import CvScreensInterface
    RES[0] = max(800, num(w)); RES[1] = max(600, num(h))
    try:
        if id == 'civilopedia': CvScreensInterface.pediaShow()
        else:
            import cv4_setup_query
            for p in cv4_setup_query.menu_items(True):
                if p[0] != id: continue
                f = getattr(__import__(p[2]), p[3])
                if len(p) > 4 and p[4]: f(eval(p[4]))
                else: f()
    except: oops('menu screen ' + id)
    menu_refresh()

def menu_refresh():
    import cv4_screens
    _state['base'] = "HUD\t%d\t%d\t\t0\n" % (RES[0], RES[1])
    try: cv4_screens.tick(); cv4_screens.update()
    except: oops('menu screen')
    publish()

def screen_again():
    """Right after a click in a screen: show what it did."""
    import cv4_screens
    cv4_screens.update()
    publish()

HUD = [None]
_state = {'built': None, 'last': None, 'base': None, 'help': "", 'ms': 0.0, 'n': 0}

def _mod_message(self, *data):
    """A mod's own message to all players. Retail sends it round and hands it to
    the mod's event script; alone, it can go there at once."""
    try:
        import CvEventInterface
        CvEventInterface.getEventManager().onModNetMessage(tuple([int(d) for d in data]))
    except: oops("mod message %s" % (data,))


def install(C, MI, themes, assets, resources):
    """C: CvPythonExtensions, MI: the mod's CvMainInterface module."""
    GC[0] = C.CyGlobalContext(); GC[1] = C
    del GC[2:]; GC.append(C.CyGame())
    _styles[0] = themes
    _roots[0] = assets; _roots[1] = resources
    try: NOHIT[0] = int(C.HitTestTypes.HITTEST_NOHIT)
    except: pass
    show = C.InterfaceVisibility.INTERFACE_SHOW
    iface = Iface(show)
    C.CyInterface = lambda: iface
    C.CyAudioGame = CyAudioGame
    C.CyStatistics = CyStatistics
    C.CyMessageControl.sendModNetMessage = _mod_message
    # The mod's modules did "from CvPythonExtensions import *", so each holds
    # its own copy of the old name.
    for m in sys.modules.values():
        if m is not None and hasattr(m, 'CyInterface'):
            try: m.CyInterface = C.CyInterface
            except: pass
        if m is not None and hasattr(m, 'CyAudioGame'):
            try: m.CyAudioGame = CyAudioGame
            except: pass
        if m is not None and hasattr(m, 'CyStatistics') and m is not sys.modules[__name__]:
            try: m.CyStatistics = CyStatistics
            except: pass
    import cv4_compat
    log("renewed: %d" % cv4_compat.renew(C))
    _mouse_install(C); _keys_install(); _tell_size()
    # The one the mod's other scripts talk to.
    HUD[0] = getattr(sys.modules.get('CvScreensInterface'), 'mainInterface', None)
    if not hasattr(HUD[0], 'interfaceScreen'): HUD[0] = MI.CvMainInterface()
    _state['built'] = _state['base'] = _state['last'] = None
    import cv4_screens
    del cv4_screens.OPEN[:]; cv4_screens.MODELS.clear()     # left from the main menu
    log("installed %s" % time.ctime())

# ---- the mouse, for scripts that ask (class Win32 of Caveman2Cosmos' DLL) ----
class _Point:
    def __init__(self, x, y): self.x = x; self.y = y
MOUSE = [0, 0, 0, 0.0]      # place in the interface, buttons, wheel turned in all
_asked = [0, 0]             # somebody wants it; asked for since the last refresh
def _mouse_place():
    _asked[0] = _asked[1] = 1
    return _Point(MOUSE[0], MOUSE[1])
_wheels = {}
def _wheel_new():
    _asked[0] = 1
    n = len(_wheels) + 1
    while _wheels.has_key(n): n += 1
    _wheels[n] = MOUSE[3]
    return n
def _wheel_turned(n):
    d = MOUSE[3] - _wheels.get(n, MOUSE[3])
    _wheels[n] = MOUSE[3]
    return d
def _wheel_end(n):
    if _wheels.has_key(n): del _wheels[n]
def _mouse_install(C):
    W32 = getattr(C, 'Win32', None)
    if W32 is None: return
    for k, f in (('getCursorPos', _mouse_place), ('screenToClient', lambda p: p),
                 ('isLMB', lambda: bool(MOUSE[2] & 1)), ('isRMB', lambda: bool(MOUSE[2] & 2)), ('isMMB', lambda: bool(MOUSE[2] & 4)),
                 ('registerMouseWheelListener', _wheel_new), ('unregisterMouseWheelListener', _wheel_end),
                 ('getMouseWheelDiff', _wheel_turned)):
        setattr(W32, k, staticmethod(f))

def _keys_install():
    """Caveman2Cosmos asks wx for Alt, Ctrl and Shift; only the engine's window knows."""
    if 'ScreenResolution' not in sys.modules: return
    try:
        import InputData
        def held():
            k = U.keys()
            return [bool(k & 4), bool(k & 2), bool(k & 1)]
        InputData.instance.getModifierKeys = held
        InputData.instance.isKeyDown = lambda key: False
    except: oops('keys')

def _tell_size():
    """Caveman2Cosmos keeps the window's size in a module of its own."""
    S = sys.modules.get('ScreenResolution')
    if S is None or not hasattr(S, 'calibrate') or [S.x, S.y] == RES: return
    S.x, S.y = RES
    try: S.calibrate()
    except: oops('window size')

def resize(w, h):
    w = num(w); h = num(h)
    if w > 300 and h > 200 and [w, h] != RES:
        RES[0] = w; RES[1] = h
        _tell_size()
        _state['built'] = None
        import cv4_screens
        cv4_screens.forget_layout()

_seat = [None, {}]
def _handover():
    """Several people at one computer: say whose turn it is when it changes."""
    if not GC[2].isHotSeat(): return
    me = GC[2].getActivePlayer()
    if me == _seat[0]: return
    first = _seat[0] is None
    _seat[0] = me
    import cv4_popup, cv4_options
    if not _seat[1].has_key(me) and not first: cv4_options.started(0)
    _seat[1][me] = 1
    del MSGS[:]
    p = GC[0].getPlayer(me)
    w = cv4_popup.CyPopup()
    w.first = w.notice = 1  # before anything the game asks that player
    w.setHeaderString(p.getName())
    w.setBodyString(u"%s: it is your turn." % p.getCivilizationShortDescription(0))
    w.launch(True, 0)
    cv4_popup.QUEUE.remove(w); cv4_popup.QUEUE.sit(me); cv4_popup.QUEUE.insert(0, w)
    _state['built'] = None

def refresh():
    """Bring the HUD up to date and pass it on."""
    if HUD[0] is None: return
    import cv4_screens
    _tell_size(); _asked[1] = 0
    if _state['base'] is not None and _state['built'] and cv4_screens.playing(): publish(); return
    try:
        import cv4_options
        _handover(); cv4_options.alarm()
        import cv4_advstart
        if not cv4_screens.OPEN or cv4_advstart.SHOWN[0]: cv4_advstart.follow()
        import cv4_worldbuilder
        if not cv4_screens.OPEN or cv4_worldbuilder.ON[0]: cv4_worldbuilder.follow()
    except: oops('handover')
    t0 = time.clock()
    if _state['built'] is None:
        W.clear(); del ORDER[:]; HIDELISTS.clear(); _tex.clear()
        _state['built'] = 1
        try: HUD[0].interfaceScreen()
        except: oops('interfaceScreen')
    try: HUD[0].updateScreen()
    except: oops('updateScreen')
    try: HUD[0].redraw()
    except: oops('redraw')
    for b in VIEW.keys():
        if b in W: W[b].state = VIEW[b]
    try: s = snapshot()
    except: oops('snapshot'); return
    _state['ms'] += (time.clock() - t0) * 1000; _state['n'] += 1
    if _state['n'] == 40:
        log("refresh takes %.0f ms, %d widgets shown" % (_state['ms'] / 40, s.count("\n")))
        _state['ms'] = 0.0; _state['n'] = 0
    _state['base'] = s
    cv4_screens.tick()
    cv4_screens.update()
    try: cv4_advstart.tick()
    except: oops('advanced start')
    try: cv4_worldbuilder.tick()
    except: oops('worldbuilder')
    publish()

# ---- how the map is shown ----------------------------------------------------
# The buttons beside the minimap. The original's program does these itself: the
# rules only name the action. button -> is it on
VIEW = {'Grid': False, 'Yields': False, 'ResourceIcons': False, 'UnitIcons': False,
        'BareMap': False, 'ScoresVisible': True}
_CONTROLS = {'Grid': 'CONTROL_GRID', 'Yields': 'CONTROL_YIELDS', 'ResourceIcons': 'CONTROL_RESOURCE_ALL',
             'UnitIcons': 'CONTROL_UNIT_ICONS', 'BareMap': 'CONTROL_BARE_MAP', 'ScoresVisible': 'CONTROL_SCORES',
             'GlobeToggle': 'CONTROL_GLOBELAYER'}
_view = {'at': -99.0, 'yields': "", 'units': "", 'bonus': None}

def view_action(wt, d1):
    """An action that changes how the map is shown. True when it was one."""
    C = GC[1]
    if wt != int(C.WidgetTypes.WIDGET_ACTION) or d1 < 0: return False
    try: ct = int(GC[0].getActionInfo(d1).getControlType())
    except: return False
    if ct < 0: return False
    for b in _CONTROLS.keys():
        if ct != int(getattr(C.ControlTypes, _CONTROLS[b], -2)): continue
        if b == 'GlobeToggle':
            import cv4_saves
            far_view(not cv4_saves.FAR[0])
            return True
        if b in ('ResourceIcons', 'UnitIcons'):
            # These two are globe layers that also show in the near view.
            import cv4_globe
            cv4_globe.toggle(cv4_globe.find({'ResourceIcons': 'RESOURCES', 'UnitIcons': 'UNITS'}[b]))
            return True
        VIEW[b] = not VIEW[b]; _view['at'] = -99.0
        if b == 'ScoresVisible': C.CyInterface().setDirty(C.InterfaceDirtyBits.Score_DIRTY_BIT, True)
        U.dirty()
        return True
    return False

_far = [0]             # the count of the last request for the far view or the near one
def far_view(on):
    """Ask the engine to go up to the far view (the original's globe view) or back.
    The count is never one an earlier game of this engine used."""
    _far[0] = max(_far[0] + 1, int(time.time() * 10) % 1000000000)
    _state['far'] = "FARVIEW\t%d\t%d\n" % (_far[0], int(bool(on)))
    publish()

def _yields():
    """Food, production and commerce of every plot the player knows, as three
    characters each: "0" and up; blank for an unknown plot."""
    C = GC[1]; m = C.CyMap(); team = GC[2].getActiveTeam(); Y = C.YieldTypes
    f = Y.YIELD_FOOD; p = Y.YIELD_PRODUCTION; c = Y.YIELD_COMMERCE
    out = []; plot = m.plotByIndex
    for i in xrange(m.numPlots()):
        q = plot(i)
        if not q.isRevealed(team, False): out.append("   "); continue
        y = q.calculateYield
        out.append("%c%c%c" % (48 + min(60, max(0, y(f, True))), 48 + min(60, max(0, y(p, True))), 48 + min(60, max(0, y(c, True)))))
    return "YIELDS\t%s\n" % "".join(out)

def _unit_icons():
    g = GC[0]; seen = {}
    for i in xrange(g.getMAX_PLAYERS()):
        p = g.getPlayer(i)
        if not p.isAlive(): continue
        u, it = p.firstUnit(False)
        while u:
            seen[u.getUnitType()] = 1
            u, it = p.nextUnit(it, False)
    return "".join(["ICON\tu\t%d\t%s\n" % (t, texture(g.getUnitInfo(t).getButton(), "")) for t in seen.keys() if t >= 0])

def view_lines():
    mask = 0; bit = 1
    for b in ('Grid', 'Yields', 'ResourceIcons', 'UnitIcons', 'BareMap'):
        if VIEW[b]: mask |= bit
        bit *= 2
    # What the chosen layer of the far view paints, as the DLL says it (cv4_globe.lines()):
    # then the engine shows the DLL's signs and not its own resource and unit icons.
    import cv4_globe
    layer = cv4_globe.lines()
    if layer: mask &= ~12
    if not mask: return layer
    s = layer + "VIEW\t%d\n" % mask
    if mask & 4:
        if _view['bonus'] is None:
            g = GC[0]
            import cv4_globe
            _view['bonus'] = "".join(["ICON\tb\t%d\t%s\n" % (i, texture(g.getBonusInfo(i).getButton(), ""))
                                      for i in xrange(g.getNumBonusInfos()) if cv4_globe.shows_bonus(i)])
        s += _view['bonus']
    if mask & 10:
        # Worked out anew now and then, not with every change of the interface.
        if abs(time.time() - _view['at']) > 3:
            _view['yields'] = _view['units'] = ""
            if VIEW['Yields']: _view['yields'] = _yields()
            if mask & 8: _view['units'] = _unit_icons()
            _view['at'] = time.time()
        s += _view['yields'] + _view['units']
    return s

def widget(wt, d1, d2):
    """Do what the DLL does for a click on this widget. True when it acted."""
    if view_action(int(wt), int(d1)): return True
    import cv4_globe
    if cv4_globe.widget(int(wt), int(d1)): return True
    return U.execute(int(wt), int(d1), int(d2)) == 1

def _wb_page():
    """Escape leaves the editor's diplomacy page before it opens the menu."""
    import cv4_worldbuilder as WB
    if not WB.ON[0] or WB.DIPLO[0] is None: return False
    WB.key('KB_ESCAPE'); return True

def _numpad(C, key):
    """The number pad moves the selected units one plot."""
    n = key - int(C.InputTypes.KB_NUMPAD1)
    if not 0 <= n < 9 or n == 4 or not U.selection(): return
    u = C.CyInterface().getHeadSelectedUnit()
    if u is None: return
    p = C.CyMap().plot(u.getX() + n % 3 - 1, u.getY() + n // 3 - 1)
    if p is not None and not p.isNone(): command('target', p.getX(), p.getY(), 1, 0)

def command(verb, a, b, c, d):
    """An engine-side action: ui <verb> <a> <b> <c> <d>."""
    try:
        C = GC[1]
        if verb == 'size': resize(a, b)
        elif verb == 'mouse':
            MOUSE[0] = a; MOUSE[1] = b; MOUSE[2] = c; MOUSE[3] += d / 120.0
            if _asked[1]: U.dirty()
        elif verb == 'select':
            U.select(a, b)
            import cv4_screens
            if cv4_screens.overlay_hover(-1, -1, 1): publish()
        elif verb == 'mode':
            U.mode(a)
            if a == 0:
                import cv4_globe
                cv4_globe.tool_off()
        elif verb == 'keys': U.keys(a)
        elif verb == 'key':
            import cv4_screens
            if cv4_screens.main_key(a): return
            if a == int(C.InputTypes.KB_Z) and U.keys() == 2 and U.cheats():        # Ctrl+Z, as in the original: the whole map
                GC[2].toggleDebugMode(); U.dirty(); return
            i = U.hotkey(a, b, c)
            if i >= 0: widget(int(C.WidgetTypes.WIDGET_ACTION), i, -1)
            elif not U.keys(): _numpad(C, a)
        elif verb == 'city': U.select_city(a, b)
        elif verb == 'cityplot': U.city_plot(a, b, c)
        elif verb == 'over':
            import cv4_advstart, cv4_worldbuilder
            if cv4_worldbuilder.ON[0]: cv4_worldbuilder.over(a, b, max(0, c))
            else: cv4_advstart.over(a, b)
            publish()
        elif verb == 'place':
            import cv4_advstart, cv4_worldbuilder
            if cv4_worldbuilder.ON[0]: cv4_worldbuilder.place(a, b, int(c > 0))
            else: cv4_advstart.place(a, b, c > 0)
        elif verb == 'worldbuilder':
            import cv4_worldbuilder
            cv4_worldbuilder.switch()
        elif verb == 'scroll':
            if 0 <= a < len(ORDER): SCROLL[ORDER[a]] = max(0, SCROLL.get(ORDER[a], 0) + b)
        elif verb == 'help':
            import cv4_options, cv4_diplo, cv4_advstart, cv4_worldbuilder
            if a == cv4_diplo.HELP: help_text(d, cv4_diplo.help(b, c))
            elif a == cv4_advstart.HELP: help_text(d, cv4_advstart.help(b, c))
            elif a == cv4_worldbuilder.HELP: help_text(d, cv4_worldbuilder.help(b, c))
            elif a == cv4_options.HELP: help_text(d, cv4_options.help(b, c))
            else:
                import cv4_globe
                t = cv4_globe.help(a, b)          # a layer's button, or a sign of the layer on the map
                if t is None: t = U.help(a, b, c)
                help_text(d, t)
        elif verb == 'menu' and _wb_page(): pass
        elif verb == 'menu': U.execute(int(C.WidgetTypes.WIDGET_MENU_ICON), -1, -1)
        elif verb in ('save', 'load', 'quicksave', 'quickload'):
            import cv4_saves as V
            import cv4_worldbuilder
            if cv4_worldbuilder.ON[0] and verb in ('save', 'quicksave'): cv4_worldbuilder.save_window()
            elif verb == 'save': V.asked(V.SAVE)
            elif verb == 'load': V.asked(V.LOAD)
            elif verb == 'quicksave': V.asked(V.QUICK)
            else: V.quick_load()
        elif verb == 'options':
            import CvScreensInterface
            CvScreensInterface.showOptionsScreen()
        elif verb == 'plothelp':
            import cv4_screens
            cv4_screens.overlay_hover(a, b)
            help_text(c, U.plot_help(a, b))
        elif verb == 'farview':
            # The engine's far view came on (1) or went (0): the scripts' globe view.
            import cv4_saves
            if cv4_saves.FAR[0] != (a > 0):
                cv4_saves.FAR[0] = a > 0
                import cv4_globe
                cv4_globe.far(a > 0)
                C.CyInterface().setDirty(C.InterfaceDirtyBits.GlobeInfo_DIRTY_BIT, True)
                U.dirty()
        elif verb == 'aim':
            # The move the player aims (right button held, or a mode that goes to a
            # plot): its route for the engine to show; -1 -1 ends it.
            u = C.CyInterface().getHeadSelectedUnit(); r = ""
            if a >= 0 and b >= 0 and u is not None and not u.isNone() and u.getDomainType() != int(C.DomainTypes.DOMAIN_AIR):
                r = U.path(u.getX(), u.getY(), a, b, U.mode())
            _state['path'] = r and "PATH\t%s\n" % "\t".join(r.split()) or ""
            publish()
        elif verb == 'target':
            # A map click with the selection: the current mode's mission, or a
            # plain move. The DLL checks whether it is allowed.
            import cv4_globe
            if cv4_globe.tool() and c <= 0:         # the strategy layer's tool is in hand
                cv4_globe.click(a, b); publish(); return
            m = U.mode()
            mission = int(C.MissionTypes.MISSION_MOVE_TO)
            if m != 0 and c <= 0:           # c is 1 for the right button, absent (-1) for a click in a mode
                # The mode's own mission: every mode of the game's XML is either
                # MISSION_<its name> or a plain move (go to, air strike, rebase).
                name = str(C.InterfaceModeTypes.values[m])[len('INTERFACEMODE_'):]
                mission = GC[0].getInfoTypeForString('MISSION_' + name)
                if mission < 0: mission = int(C.MissionTypes.MISSION_MOVE_TO)
            U.mode(0)
            if mission == int(C.MissionTypes.MISSION_MOVE_TO) and U.selection():
                # Asks before a move that would mean war.
                C.CyGame().selectionListMove(C.CyMap().plot(a, b), bool(U.keys() & 4), bool(U.keys() & 1), bool(U.keys() & 2))
            elif mission >= 0 and U.selection():
                C.CyGame().selectionListGameNetMessage(
                    int(C.GameMessageTypes.GAMEMESSAGE_PUSH_MISSION), mission, a, b, 0, False, False)
        else: log("unknown command %s" % verb)
    except: oops('command ' + str(verb))
