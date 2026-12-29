# The WorldBuilder: the map, unit and city editor of a running game. What a click
# does is the mod's own script (CvWorldBuilderScreen, or a replacement such as
# PlatyBuilder); the windows full of pictures, the edit windows, the diplomacy
# page, the small menus and the coloured plots were the EXE's and are here.
# The advanced start (cv4_advstart) uses the same screen. Python 2.4.
import os, time
import cv4_hud_live as L
import cv4_screens as S
import cv4_advstart as A
import cv4_popup

HELP = 100003           # widget number that marks our help texts
ON = [0]
HELD = [0]              # mouse buttons held since a press on the map: 1 left, 2 right
PLAYER = [A.Tabs()]; MAP = [A.Tabs()]; EDIT = [None]; DIPLO = [None]
_drawn = [None]
P = '~wb.'

def _enum(): return A._enum()
def _si():
    import CvScreensInterface as SI
    return SI
def _script(): return _si().getWorldBuilderScreen()
def _call(module, func, arg):
    f = getattr(__import__(str(module)), str(func), None)
    if f is None: L.log("worldbuilder: no %s.%s" % (module, func)); return 0
    return f(arg)
def _t(key): return L._uni(L.GC[1].CyTranslator().getText(key, ()))

# ---- opening and closing -----------------------------------------------------
def follow():
    """As the DLL says: its menu entry and Ctrl+W only change the mode."""
    on = int(L.U.editing())
    if on == ON[0]: return
    ON[0] = on; HELD[0] = 0; A.PLOT[0] = A.AIM[0] = None; A.OVER[0] = 0; _drawn[0] = None
    MARKS.clear()
    try:
        if on:
            EDIT[0] = DIPLO[0] = None; PLAYER[0] = A.Tabs(); MAP[0] = A.Tabs()
            L.U.select(-1, -1); L.U.mode(0)
            _si().showWorldBuilderScreen()
            m = _model()
            if m is not None and m not in S.OPEN: S.Screen(m.name, m.enum).showScreen()
            draw()
        else:
            # Pages opened from the editor go with it.
            m = _model()
            while m in S.OPEN and S.OPEN[-1] is not m: S.Screen(S.OPEN[-1].name, S.OPEN[-1].enum).hideScreen()
            _si().hideWorldBuilderScreen()
            if m in S.OPEN: S.Screen(m.name, m.enum).hideScreen()
    except: L.oops('worldbuilder')
    L._state['built'] = None
    L.log("worldbuilder: %d" % on)

def _model():
    for m in S.MODELS.values():
        if m.enum == _enum(): return m
    return None

def switch():
    """Ctrl+W."""
    C = L.GC[1]
    if ON[0] or (not L.GC[2].isGameMultiPlayer() and not A.SHOWN[0]): L.U.edit_mode(int(not ON[0]))

def tick():
    if not ON[0]: return
    S._updating[0] = 1
    try:
        try: _script().updateScreen()
        except: L.oops('worldbuilder')
    finally: S._updating[0] = 0
    if _drawn[0] != _now(): draw()

def _now():
    e = EDIT[0]
    return (L.RES[0], L.RES[1], PLAYER[0], PLAYER[0].on, PLAYER[0].tab, MAP[0].on, MAP[0].tab, e, e and e.on, DIPLO[0])

# ---- the mouse on the map ----------------------------------------------------
def _aim():
    try: r = _script().getHighlightPlot(())
    except: r = None
    if not r or not A.OVER[0]: r = None
    A.AIM[0] = r

def over(x, y, held):
    if not ON[0]: return
    HELD[0] = held; A.OVER[0] = int(x >= 0); h = _script()
    if not held: h.m_bLeftMouseDown = h.m_bRightMouseDown = False
    if x >= 0:
        A.PLOT[0] = L.GC[1].CyMap().plot(x, y)
        _si().mouseOverPlot((_enum(),))
        S._updating[0] = 1
        try:
            try: h.updateScreen()               # the brush follows the mouse
            except: L.oops('worldbuilder')
        finally: S._updating[0] = 0
    _aim()

def place(x, y, right):
    if not ON[0]: return
    over(x, y, 0)
    HELD[0] = 1 + right; k = L.U.keys()
    a = (_enum(), bool(k & 1), bool(k & 2), bool(k & 4))
    if right: _si().rightMouseDown(a)
    else: _si().leftMouseDown(a)
    _aim(); draw(); L.U.dirty()

# ---- coloured plots ------------------------------------------------------------
MARKS = {}              # (kind, layer) -> {(x, y): colour}
def mark(kind, layer, x, y, color):
    if isinstance(color, (str, unicode)): color = L.GC[0].getInfoTypeForString(str(color))
    m = L.GC[1].CyMap(); x = L.num(x); y = L.num(y)
    if m.isWrapX(): x %= m.getGridWidth()
    if m.isWrapY(): y %= m.getGridHeight()
    if not (0 <= x < m.getGridWidth() and 0 <= y < m.getGridHeight()): return
    c = L.colour(L.num(color)).split(',')
    MARKS.setdefault((kind, int(layer)), {})[(x, y)] = "%02x%02x%02x" % (int(c[0]), int(c[1]), int(c[2]))
def unmark(kind, layer):
    if (kind, int(layer)) in MARKS: del MARKS[(kind, int(layer))]

def lines():
    """MARK colour runs: plots by number, "first" or "first:how many"."""
    out = []
    if ON[0] and A.AIM[0]: out.append("AIM\t%d\t%d\n" % (A.AIM[0][0], A.AIM[0][1]))
    w = 0
    for d in MARKS.values():
        if not w: w = L.GC[1].CyMap().getGridWidth()
        by = {}
        for (x, y), c in d.items(): by.setdefault(c, []).append(y * w + x)
        for c, l in by.items():
            l.sort(); runs = []; a = n = -1
            for i in l + [-9]:
                if n > 0 and i == a + n: n += 1; continue
                if n == 1: runs.append("%d" % a)
                elif n > 1: runs.append("%d:%d" % (a, n))
                a = i; n = 1
            out.append("MARK\t%s\t%s\n" % (c, " ".join(runs)))
    return "".join(out)

# ---- the pictures to choose from -----------------------------------------------
# {list: [(number the script knows it by, picture, name, chosen)]}
def _art(name):
    try: return L.GC[1].CyArtFileMgr().getInterfaceArtInfo(name).getPath()
    except: return ""

def _infos(n, get): return [(i, get(i).getButton(), get(i).getDescription()) for i in range(n)]

def _choice(q, now): return [(e[0], e[1], e[2], e[0] == now) for e in q]

def player_lists(tab):
    g = L.GC[0]; h = _script()
    if tab == 2:
        t = g.getTeam(g.getPlayer(h.m_iCurrentPlayer).getTeam())
        return {0: [(i, p, n, t.isHasTech(i)) for i, p, n in _infos(g.getNumTechInfos(), g.getTechInfo)]}
    if tab == 1:
        q = [(0, _art("WORLDBUILDER_CITY_EDIT"), _t("TXT_KEY_WB_CITY_ADD"))]
        for i, p, n in _infos(g.getNumBuildingInfos(), g.getBuildingInfo): q.append((i + 1, p, n))
    else: q = _infos(g.getNumUnitInfos(), g.getUnitInfo)
    return {0: _choice(q, h.m_iNormalPlayerCurrentIndexes[tab])}

def map_lists(tab):
    g = L.GC[0]; h = _script(); d = {}
    if tab == 0:
        q = []
        for i in range(g.getNumImprovementInfos()):
            o = g.getImprovementInfo(i)             # counted without those that only decorate
            if not o.isGraphicalOnly(): q.append((len(q), o.getButton(), o.getDescription()))
        d[0] = q
    elif tab == 1: d[0] = _infos(g.getNumBonusInfos(), g.getBonusInfo)
    elif tab == 2:
        d[0] = [(i, p, n) for i, p, n in _infos(g.getNumTerrainInfos(), g.getTerrainInfo) if not g.getTerrainInfo(i).isGraphicalOnly()]
        d[1] = [(i, _art("WORLDBUILDER_PLOT_TYPE_" + n), _t("TXT_KEY_WB_PLOT_TYPE_" + n))
                for i, n in ((0, "MOUNTAIN"), (1, "HILL"), (2, "PLAINS"), (3, "OCEAN"))]
        q = d[2] = []; n = 0
        for i in range(g.getNumFeatureInfos()):
            o = g.getFeatureInfo(i)
            for j in range(o.getNumVarieties()): q.append((n, o.getButton(), o.getDescription())); n += 1
        d[3] = _infos(g.getNumRouteInfos(), g.getRouteInfo)
        d[3].append((g.getNumRouteInfos(), _art("WORLDBUILDER_RIVER_PLACEMENT"), _t("TXT_KEY_WB_RIVER_PLACEMENT")))
    else:
        d[0] = q = []
        for i in range(g.getMAX_PLAYERS()):
            p = g.getPlayer(i)
            if p.isEverAlive(): q.append((i, g.getCivilizationInfo(p.getCivilizationType()).getButton(), p.getCivilizationDescription(0)))
    l = h.m_iNormalMapCurrentList[tab]; now = h.m_iNormalMapCurrentIndexes[tab]
    for k in d.keys():
        at = -9
        if k == l: at = now
        d[k] = _choice(d[k], at)
    return d

def edit_lists(tab):
    g = L.GC[0]; h = _script(); e = EDIT[0]
    if e.unit:
        u = h.m_pActivePlot.getUnit(h.m_iCurrentUnit)
        if u is None or u.isNone(): return {}
        return {0: [(i, p, n, u.isHasPromotion(i)) for i, p, n in _infos(g.getNumPromotionInfos(), g.getPromotionInfo)]}
    c = h.m_pActivePlot.getPlotCity()
    if c is None or c.isNone(): return {}
    if tab == 1: return {0: [(i, p, n, c.getNumBuilding(i) > 0) for i, p, n in _infos(g.getNumBuildingInfos(), g.getBuildingInfo)]}
    holy = _t("TXT_KEY_WB_HOLYCITY")
    if tab == 2:
        q = _infos(g.getNumReligionInfos(), g.getReligionInfo)
        return {0: [(i, p, n, c.isHasReligion(i)) for i, p, n in q],
                1: [(i, p, holy + u": " + n, c.isHolyCityByType(i)) for i, p, n in q]}
    q = _infos(g.getNumCorporationInfos(), g.getCorporationInfo)
    return {0: [(i, p, n, c.isHasCorporation(i)) for i, p, n in q],
            1: [(i, p, _t("TXT_KEY_CORPORATION_HEADQUARTERS") + u": " + n, c.isHeadquartersByType(i)) for i, p, n in q]}

# ---- the edit window ------------------------------------------------------------
class Part(object):
    def __init__(self, kind, t, call=None, **k):
        self.kind = kind; self.t = t; self.call = call; self.__dict__.update(k)

class Edit(A.Tabs):
    """What is written on its first page comes from the script; the pages with
    pictures (initWBToolEditCtrlTab) are the program's."""
    def __init__(self): A.Tabs.__init__(self); self.parts = []; self.unit = 0
    def _add(self, *a, **k): self.parts.append(Part(*a, **k))
    def addSectionLabel(self, t, tab=0): self._add('T', L._uni(t))
    def addSectionEditCtrl(self, t, module, func, id, tab=0): self._add('E', L._uni(t), (module, func, id))
    def addSectionDropdown(self, name, items, module, func, id, tab=0, now=0):
        self._add('D', name, (module, func, id), items=[L._uni(i) for i in items], now=L.num(now, 0))
    def addSectionSpinner(self, name, module, func, id, tab, low, high, step, value, *r):
        self._add('N', L._uni(int(value)), (module, func, id), low=int(low), high=int(high), step=max(1, int(step)))
    def addSectionButton(self, t, module, func, id, tab=0): self._add('B', L._uni(t), (module, func, id))
    def addSectionCheckbox(self, t, module, func, id, tab=0, on=0, *r): self._add('C', L._uni(t), (module, func, id), now=int(bool(on)))
    def setDropDownSelection(self, section, name, i):
        for p in self.parts:
            if p.kind == 'D' and p.t == name: p.now = L.num(i, 0)
    def destroy(self):
        self.on = 0
        if EDIT[0] is self: EDIT[0] = None

def _new_edit(*a): EDIT[0] = Edit()
def _edit_pages(unit):
    e = EDIT[0]; e.unit = int(bool(unit))
    if unit: names = ["TXT_KEY_WB_PROMOTIONS"]
    else:
        names = ["TXT_KEY_WB_BUILDINGS", "TXT_KEY_CONCEPT_RELIGION"]
        if L.GC[0].getNumCorporationInfos(): names.append("TXT_KEY_CONCEPT_CORPORATIONS")
    for n in names:
        t = _t(n)
        if t[:4] == u'TXT_': t = t.split(u'_')[-1].capitalize()
        e.addTabSection(t)

def _changed(p, value):
    try: _call(p.call[0], p.call[1], (value, p.call[2]))
    except: L.oops('worldbuilder %s' % p.call[1])

# ---- the diplomacy page ----------------------------------------------------------
class Diplo(A.Tabs):
    """Boxes within boxes in the original. Here each panel becomes a column, a
    row box one line in it, and what is outside of panels goes to the bottom."""
    def __init__(self, title=""):
        A.Tabs.__init__(self); self.title = L._uni(title); self.up = {}; self.kind = {}; self.items = []; self.by = {}; self.panels = []
    def attachPanel(self, parent, name, *r): self.up[name] = parent; self.kind[name] = 'P'; self.panels.append(name)
    def attachVBox(self, parent, name, *r): self.up[name] = parent; self.kind[name] = 'V'
    attachScrollPanel = attachVBox
    def attachHBox(self, parent, name, *r): self.up[name] = parent; self.kind[name] = 'H'
    def _leaf(self, parent, name, part):
        part.up = parent; part.name = str(name); self.items.append(part); self.by[part.name] = part
    def attachLabel(self, parent, name, t, *r): self._leaf(parent, name, Part('T', L._uni(t)))
    def attachButton(self, parent, name, t, module, func, arg, *r): self._leaf(parent, name, Part('B', L._uni(t), (module, func, arg)))
    def attachDropDown(self, parent, name, desc, items, module, func, arg, now, *r):
        self._leaf(parent, name, Part('D', u"", (module, func, arg), items=[L._uni(i) for i in items], now=L.num(now, 0)))
    def attachHSlider(self, parent, name, module, func, arg, low, high, now, *r):
        self._leaf(parent, name, Part('H', u"", (module, func, arg), low=int(low), high=int(high), now=int(now)))
    def attachCheckBox(self, parent, name, t, module, func, arg, on=0, *r):
        self._leaf(parent, name, Part('C', L._uni(t), (module, func, arg), now=int(bool(on))))
    def setText(self, name, t):
        if name in self.by: self.by[name].t = L._uni(t); _drawn[0] = None
    def column(self, name):
        """(panel, row box) an item stands in."""
        row = None; n = self.items and name
        while n in self.up:
            if self.kind[n] == 'P': return n, row
            if self.kind[n] == 'H' and row is None: row = n
            n = self.up[n]
        return None, None
    def destroy(self):
        if DIPLO[0] is self: DIPLO[0] = None

def _new_diplo(title="", *a): DIPLO[0] = Diplo(title)
def _end_diplo(*a): DIPLO[0] = None

# ---- the small menu at the mouse ----------------------------------------------------
class CyGFlyoutMenu(cv4_popup.CyPopup):
    first = 1
    def __init__(self, *a): cv4_popup.CyPopup.__init__(self); self.calls = []
    def addTextItem(self, t, module, func, id): self.addButton(L._uni(t)); self.calls.append((module, func, id))
    def show(self):
        self.addButton(_t("TXT_KEY_SCREEN_CANCEL")); self.escape = len(self.parts) - 1
        self.launch(False)
    def destroy(self):
        if self in cv4_popup.QUEUE: cv4_popup.QUEUE.remove(self)
    hide = destroy
    def finish(self, r, p):
        if p is None or p.id >= len(self.calls): return
        m, f, id = self.calls[p.id]
        try: _call(m, f, (id,))
        except: L.oops('worldbuilder menu')
        draw()

def landmark_popup(plot, *a):
    """CyEngine.addLandmarkPopup: asks for the words."""
    import cv4_saves
    if plot is None or plot.isNone(): return
    x = plot.getX(); y = plot.getY()
    def done(r, p):
        if p is None and r.getEditBoxString(0).strip(): cv4_saves.put(x, y, -1, r.getEditBoxString(0).strip()); L.U.dirty()
    w = cv4_saves.Window(_t("TXT_KEY_WB_LANDMARK_START"), done)
    w.createEditBox(u"", 0); w.setEditBoxMaxCharCount(40, 40, 0)
    w.cancel(_t("TXT_KEY_SCREEN_CANCEL")); w.open(True)

# ---- drawing --------------------------------------------------------------------------
CELL = 32; EDGE = 12

def _pages(s, x, names, tab, window, w):
    """The tabs, in as many lines as they need. Returns how high they are."""
    C = L.GC[1]; at = 0; top = 0
    for i in range(len(names)):
        a = S.measure(names[i])[0] + 24
        if at and at + a > w: at = 0; top += 30
        s.setButtonGFC(P + "tab%d" % i, names[i], "", x + at, EDGE + top, a, 26, HELP, 9900 + window, i, C.ButtonStyles.BUTTON_STYLE_STANDARD)
        s.W[P + "tab%d" % i].state = (i == tab)
        at += a + 4
    return top + 34

def _grid(s, x, y, w, high, window, tab, d):
    step = CELL + 2; per = max(1, w / step); n = 0
    for q in d.values(): n += (len(q) + per - 1) / per
    low = max(1, min(n, high / step))
    if n > low: w += 14
    s.addMultiListControlGFC(P + "list", u"", x, y, w, low * step + 4, max(d.keys() + [0]) + 1, CELL, CELL)
    rows = s.W[P + "list"].extra['rows']
    for l in d.keys():
        rows[l] = [[e[1], HELP, window * 1000 + tab * 10 + l, e[0], True, bool(e[3])] for e in d[l]]
    return low * step + 4

def _parts(s, x, y, w, parts, tag):
    """One below the other: pull-downs, boxes, buttons. Returns the lower end."""
    C = L.GC[1]; std = C.ButtonStyles.BUTTON_STYLE_STANDARD
    for i in range(len(parts)):
        p = parts[i]; n = P + "%s%d" % (tag, i)
        if p.kind == 'T': s.setLabel(n, "", p.t, 1, x, y, 0, 1); y += 22
        elif p.kind == 'D':
            s.addDropDownBoxGFC(n, x, y, w)
            for j in range(len(p.items)): s.addPullDownString(n, p.items[j], j, j, j == p.now)
            y += 30
        elif p.kind == 'E': s.addEditBoxGFC(n, x, y, w, 26); s.setEditBoxString(n, p.t); y += 32
        elif p.kind == 'N':
            s.addEditBoxGFC(n, x, y, w - 64, 26); s.setEditBoxString(n, p.t)
            s.setButtonGFC(P + "less%d" % i, u"-", "", x + w - 60, y, 30, 26, HELP, 9950, i, std)
            s.setButtonGFC(P + "more%d" % i, u"+", "", x + w - 28, y, 30, 26, HELP, 9950, i, std)
            y += 32
        elif p.kind == 'H': s.addSlider(n, x, y + 4, w, 14, p.now, p.low, p.high); y += 26
        else:
            s.setButtonGFC(n, p.t, "", x, y, w, 26, HELP, 9951, i, std)
            if p.kind == 'C': s.W[n].state = bool(p.now)
            y += 32
    return y

def draw():
    if not ON[0]: return
    _drawn[0] = _now()
    s = S.Screen("WorldBuilderScreen", _enum())
    for n in [k for k in s.ORDER if k[:4] == P]: s.deleteWidget(n)
    s.m.dim = [0, 0, L.RES[0], L.RES[1]]; s.m.rev += 1
    try:
        if DIPLO[0] is not None: _draw_diplo(s, DIPLO[0]); return
        e = EDIT[0]
        if e is not None and e.on: _window(s, 2, e, edit_lists)
        elif PLAYER[0].on and PLAYER[0].names: _window(s, 0, PLAYER[0], player_lists)
        elif MAP[0].on and MAP[0].names: _window(s, 1, MAP[0], map_lists)
    except: L.oops('worldbuilder window')

def _window(s, k, t, lists):
    """At the upper left; the script's own buttons are at the upper right."""
    C = L.GC[1]; main = C.PanelStyles.PANEL_STYLE_MAIN
    w = 14 * (CELL + 2); x = 0
    if k == 2 and t.tab == 0: w = 320
    s.addPanel(P + "panel", u"", u"", True, False, x, 0, w + 2 * EDGE + 14, 100, main)
    y = EDGE + _pages(s, x + EDGE, t.names, t.tab, k, w)
    if k == 2 and t.tab == 0: y = _parts(s, x + EDGE, y, w, t.parts, "sec")
    else: y += _grid(s, x + EDGE, y, w, L.RES[1] - 230 - y, k, t.tab, lists(t.tab)) + 4
    if k == 2:
        s.setButtonGFC(P + "close", _t("TXT_KEY_PEDIA_SCREEN_EXIT"), "", x + EDGE, y, 120, 26, HELP, 9952, 0, C.ButtonStyles.BUTTON_STYLE_STANDARD)
        y += 30
    s.W[P + "panel"].h = y + EDGE

def _draw_diplo(s, t):
    C = L.GC[1]; main = C.PanelStyles.PANEL_STYLE_MAIN; std = C.ButtonStyles.BUTTON_STYLE_STANDARD
    # The panels as they were attached; the chosen player's own comes first.
    own = [p for p in t.panels if p.startswith("ActivePlayer")]
    order = own + [p for p in t.panels if p not in own]
    order = [p for p in order if [1 for i in t.items if t.column(i.up)[0] == p]]
    cols = [[] for p in order]; at = {}; low = []
    for i in range(len(order)): at[order[i]] = i
    for i in range(len(t.items)):
        q, row = t.column(t.items[i].up)
        if q is None: low.append(i); continue
        c = cols[at[q]]
        if row is not None and c and c[-1][0] == row: c[-1][1].append(i)
        else: c.append((row, [i]))
    w = 196; high = max([len(c) for c in cols] + [1]) * 28 + 12
    per = max(1, min(len(cols), (L.RES[0] - 2 * EDGE - 20) / (w + 8))); n = (len(cols) + per - 1) / per
    ww = per * (w + 8) + 2 * EDGE; hh = n * (high + 8) + 34 + 40 + 2 * EDGE
    x0 = max(0, (L.RES[0] - ww) / 2); y0 = max(90, min((L.RES[1] - hh) / 2, L.RES[1] - hh))
    s.addPanel(P + "panel", t.title, u"", True, False, x0, y0, ww, hh, main)
    for c in range(len(cols)):
        x = x0 + EDGE + c % per * (w + 8); y = y0 + EDGE + 26 + c / per * (high + 8)
        s.addPanel(P + "col%d" % c, u"", u"", True, False, x, y, w, high, C.PanelStyles.PANEL_STYLE_IN)
        y += 6
        for row, l in cols[c]:
            sliders = [i for i in l if t.items[i].kind == 'H']
            left = x + 8; room = w - 16
            for i in l:
                p = t.items[i]; name = P + "dip%d" % i
                if p.kind == 'T':
                    a = S.measure(p.t)[0]
                    if len(l) == 1: s.setLabel(name, "", p.t, 4, x + w / 2, y + 2, 0, 1)
                    else: s.setLabel(name, "", p.t, 1, left, y + 2, 0, 1); left += a + 4
                elif p.kind == 'D':
                    s.addDropDownBoxGFC(name, left, y, room)
                    for j in range(len(p.items)): s.addPullDownString(name, p.items[j], j, j, j == p.now)
                elif p.kind == 'H': s.addSlider(name, left, y + 5, 100, 14, p.now, p.low, p.high); left += 106
                else: s.setButtonGFC(name, p.t, "", left, y, room, 24, HELP, 9951, i, std)
            y += 28
    x = x0 + EDGE; y = y0 + hh - EDGE - 30
    for i in low:
        a = max(100, S.measure(t.items[i].t)[0] + 30)
        s.setButtonGFC(P + "dip%d" % i, t.items[i].t, "", x, y, a, 26, HELP, 9951, i, std); x += a + 8

# ---- clicks -----------------------------------------------------------------------------
def act(name, verb, a, b):
    """In our windows. a, b: widget data of a click; the choice, stop or text otherwise."""
    n = name[4:]; SI = _si(); C = L.GC[1]
    if n[:3] in ('sec', 'dip'):
        i = int(n[3:])
        if n[:3] == 'sec': parts = EDIT[0].parts
        else: parts = DIPLO[0].items
        p = parts[i]
        if verb == 'pick': p.now = a; _changed(p, a)
        elif verb == 'slide': p.now = p.low + a; _changed(p, p.now)
        elif verb == 'edit':
            p.t = a
            if p.kind == 'N':
                try: _changed(p, max(p.low, min(p.high, int(a))))
                except ValueError: pass          # nothing typed yet
            else: _changed(p, a)
            return                              # the box keeps what is being typed
        elif verb == 'click':
            if p.kind == 'C': p.now = 1 - p.now; _changed(p, p.now)
            else: _changed(p, p.call[2])
    elif verb != 'click': return
    elif n[:4] in ('less', 'more'):
        p = EDIT[0].parts[b]; k = L.U.keys(); step = p.step
        if k & 1: step *= 10
        if n[:4] == 'less': step = -step
        try: v = int(p.t)
        except ValueError: v = p.low
        v = max(p.low, min(p.high, v + step)); p.t = L._uni(v); _changed(p, v)
    elif n == 'close': EDIT[0].enable(False)
    elif n[:3] == 'tab': (PLAYER[0], MAP[0], EDIT[0])[a - 9900].setActiveTab(b)
    elif n == 'list':
        window = a // 1000; tab = a % 1000 // 10; l = a % 10; v = (l, b, tab)
        if window == 0: SI.WorldBuilderOnNormalPlayerBrushSelected(v)
        elif window == 1: SI.WorldBuilderOnNormalMapBrushSelected(v)
        elif tab < 2: SI.WorldBuilderOnWBEditBrushSelected(v)
        elif tab == 2: (SI.WorldBuilderOnWBEditReligionSelected, SI.WorldBuilderOnWBEditHolyCitySelected)[l](v)
        else: (SI.WorldBuilderOnWBEditCorporationSelected, SI.WorldBuilderOnWBEditHeadquartersSelected)[l](v)
    _aim(); draw(); L.U.dirty()

def help(d1, d2):
    if d1 >= 9900: return u""
    window = d1 // 1000; tab = d1 % 1000 // 10
    for e in (player_lists, map_lists, edit_lists)[window](tab).get(d1 % 10, []):
        if e[0] == d2: return L._uni(e[2])
    return u""

# The buttons with a WIDGET_WB_ number. Not every mod has every callback.
CALLS = {'ALL_PLOTS_BUTTON': 'AllPlotsCB', 'LANDMARK_BUTTON': 'LandmarkCB', 'ERASE_BUTTON': 'EraseCB', 'EXIT_BUTTON': 'ExitCB',
         'UNIT_EDIT_BUTTON': 'ToggleUnitEditCB', 'CITY_EDIT_BUTTON': 'ToggleCityEditCB',
         'NORMAL_PLAYER_TAB_MODE_BUTTON': 'NormalPlayerTabModeCB', 'NORMAL_MAP_TAB_MODE_BUTTON': 'NormalMapTabModeCB',
         'REVEAL_TAB_MODE_BUTTON': 'RevealTabModeCB', 'DIPLOMACY_MODE_BUTTON': 'DiplomacyModeCB',
         'REVEAL_ALL_BUTTON': 'RevealAllCB', 'UNREVEAL_ALL_BUTTON': 'UnRevealAllCB'}
def widget(wt):
    """True if the button was one of these."""
    W = L.GC[1].WidgetTypes
    if wt < 0 or wt == int(W.WIDGET_GENERAL): return False
    for k, f in CALLS.items():
        if wt == int(getattr(W, 'WIDGET_WB_' + k, -2)):
            f = getattr(_si(), 'WorldBuilder' + f, None)
            if f is None: return False
            f(); draw(); L.U.dirty()
            return True
    if wt == int(W.WIDGET_WB_SAVE_BUTTON): save_window()
    elif wt == int(W.WIDGET_WB_LOAD_BUTTON): load_window()
    elif wt == int(getattr(W, 'WIDGET_WB_REGENERATE_MAP', -2)): regenerate()
    else: return False
    return True

def key(name):
    """Return and Escape go to the script."""
    I = L.GC[1].InputTypes; N = L.GC[1].NotifyCode
    try: _script().handleInput(S.Input(_enum(), "", int(N.NOTIFY_CHARACTER), data=int(getattr(I, name))))
    except: L.oops('worldbuilder key')
    draw(); L.U.dirty()

def regenerate():
    import cv4_saves
    def go():
        r = 0                                   # a scenario's map has no script to make another
        if not str(L.GC[1].CyMap().getMapScriptName()).lower().endswith('wbsave'): r = L.U.regenerate()
        L.log("worldbuilder: new map %s" % r)
        if not r: cv4_saves.say("This map can't be made anew.", "COLOR_RED")
        L.U.dirty()
    cv4_saves.ask(_t("TXT_KEY_WB_REGENERATE_MAP"), u"All cities and units are lost.", _t("TXT_KEY_MAIN_MENU_OK"), go)

# ---- files ------------------------------------------------------------------------------
EXT = '.CivBeyondSwordWBSave'
def folder():
    d = os.path.join(os.path.dirname(L.U.save_dir().replace('\\', '/')), 'WorldBuilder')
    if not os.path.isdir(d): os.makedirs(d)
    return d

def write(path):
    """The mod's own CvWBDesc writes it; then the mod's name goes in, as the
    original has it, so that Play Scenario offers it under this mod only."""
    import cv4_saves, CvWBInterface
    try:
        t0 = time.clock(); part = path[:-len(EXT)] + '_part' + EXT   # the ending has to be right
        r = CvWBInterface.writeDesc((part,))
        f = open(part, 'rb'); t = f.read(); f.close()
        if 'BeginMap' not in t: raise IOError("incomplete, answer %s" % r)
        import Cv4Env
        root = Cv4Env.mod_root.replace('\\', '/').rstrip('/').split('/')
        mod = ''                                # the plain game has none
        if len(root) > 1 and root[-2].lower() == 'mods': mod = 'Mods\\' + root[-1]
        if mod: t = t.replace('ModPath=\r\n', 'ModPath=%s\r\n' % mod, 1).replace('ModPath=\n', 'ModPath=%s\n' % mod, 1)
        f = open(part, 'wb'); f.write(t); f.close()
        if os.path.exists(path): os.remove(path)
        os.rename(part, path)
        L.log("worldbuilder: saved %s, %d bytes, %.1f s" % (path, len(t), time.clock() - t0))
        cv4_saves.say(u"Saved. It is in the main menu under Play Scenario.")
    except: L.oops('worldbuilder save'); cv4_saves.say("The scenario could NOT be saved.", "COLOR_RED")

def save_window():
    import cv4_saves as V
    def done(r, p):
        if p is not None: return
        n = V.filename(r.getEditBoxString(0))
        if not n: save_window(); V.say("That name can't be used for a file.", "COLOR_RED"); return
        path = folder() + '/' + n + EXT
        if os.path.exists(path): V.ask("Replace this scenario?", "%s already exists." % n, "Replace", lambda: write(path))
        else: write(path)
    w = V.Window("Save Scenario", done)
    w.setBodyString("Name of the scenario:")
    w.createEditBox(V.default_name(), 0); w.setEditBoxMaxCharCount(60, 60, 0)
    w.cancel("Cancel"); w.open(True)

def load_window():
    import cv4_saves as V
    files = []
    for n in os.listdir(folder()):
        if n.lower().endswith(EXT.lower()): files.append((os.stat(folder() + '/' + n).st_mtime, folder() + '/' + n, n[:-len(EXT)]))
    files.sort(); files.reverse()
    def go(f):
        g = L.GC[2]
        L.U.restart("", "startgame\tscenario=%s\thumanslot=%d\thandicap=%d" % (f[1], g.getActivePlayer(), int(g.getHandicapType())))
    def done(r, p):
        if p is None or p is w.no: return
        f = files[p.id]
        V.ask("Load Scenario", u"Load %s?\nThis game ends; what you did since your last save is lost." % cv4_popup.text(f[2]), "Load", lambda: go(f))
    w = V.Window("Load Scenario", done)
    if not files: w.setBodyString("There are no saved scenarios yet.")
    for f in files[:500]: w.addButton(cv4_popup.text(f[2]))
    w.cancel("Cancel"); w.open(False)

class Order(object):
    """A copy of what a city has in production, or a group has to do."""
_orders = []
def _safe_orders(C):
    """The rules hand out the city's own OrderData, and a group's MissionData,
    as if they were Python's to delete. The EXE's memory lived with that; here
    it ends the game. So these are never let go, and the script gets a copy."""
    def guard(cls, name, parts):
        real = getattr(cls, name, None)
        if real is None: return             # Caveman2Cosmos: no such call
        def get(self, i):
            o = real(self, i)
            if o is None: return None
            _orders.append(o); c = Order()
            for k in parts: setattr(c, k, getattr(o, k, -1))
            return c
        setattr(cls, name, get)
    guard(C.CyCity, 'getOrderFromQueue', ('eOrderType', 'iData1', 'iData2', 'bSave'))
    guard(C.CySelectionGroup, 'getMissionFromQueue', ('eMissionType', 'iData1', 'iData2', 'iFlags', 'iPushTurn'))

def install(C):
    """After cv4_advstart, before the mod's modules copy the names."""
    import __builtin__
    _safe_orders(C)
    def player(*a): PLAYER[0] = _again(PLAYER[0])
    def edit(*a):
        if EDIT[0] is None: return Edit()
        return EDIT[0]
    names = {
        'initWBToolPlayerControl': player, 'getWBToolNormalPlayerTabCtrl': lambda: PLAYER[0],
        'getWBSaveExtension': lambda: EXT, 'getWBToolNormalMapTabCtrl': lambda: MAP[0], 'initWBToolEditCtrl': _new_edit,
        'getWBToolEditTabCtrl': edit, 'initWBToolEditCtrlTab': _edit_pages,
        'refreshWBEditCtrlReligionButtons': lambda *a: None, 'refreshWBEditCtrlCorporationButtons': lambda *a: None,
        'initWBDiplomacyCtrl': _new_diplo, 'destroyWBDiplomacyCtrl': _end_diplo, 'getWBToolDiplomacyTabCtrl': lambda: DIPLO[0],
        'saveDiplomacySettings': lambda *a: None, 'setDiplomacySettings': lambda *a: None, 'CyGFlyoutMenu': CyGFlyoutMenu,
    }
    for k, f in names.items(): setattr(C, k, f); setattr(__builtin__, k, f)

def _again(old):
    """Another player was chosen: the same page stays open."""
    t = A.Tabs(); t.tab = old.tab; t.on = old.on
    return t
