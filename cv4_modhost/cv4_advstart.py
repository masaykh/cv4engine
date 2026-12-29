# The advanced start: before the first turn the player buys cities, units,
# improvements, sight and techs. The screen is the mod's own CvWorldBuilderScreen
# (it knows prices and places what was chosen); the window with the tabs of
# pictures was the EXE's, and so is everything here. Python 2.4.
import cv4_hud_live as L
import cv4_screens as S

HELP = 100002           # widget number that marks the palette's help texts
CELL = 32
PLOT = [None]           # under the mouse
OVER = [0]
AIM = [None]            # what the script wants marked
SHOWN = [0]
DATA = {}               # tab -> list number -> [(type, picture, help)]
_points = [None]

def _script():
    import CvScreensInterface as SI
    return SI.getWorldBuilderScreen()
def _enum():
    import CvScreenEnums
    return CvScreenEnums.WORLDBUILDER_SCREEN

class Tabs(object):
    """The window's CyGTabCtrl, as far as the scripts use it."""
    def __init__(self): self.names = []; self.cols = []; self.n = 1; self.tab = 0; self.on = 1
    def setNumColumns(self, n): self.n = max(1, L.num(n))
    def addTabSection(self, t): self.names.append(L._uni(t)); self.cols.append(self.n)
    def getActiveTab(self): return self.tab
    def setActiveTab(self, i): self.tab = L.num(i)
    def isEnabled(self): return bool(self.on)
    def enable(self, on): self.on = int(bool(on))
    def isNone(self): return False
    def __getattr__(self, n):
        if n[:2] == '__': raise AttributeError(n)
        return lambda *a, **k: 0

PALETTE = [Tabs()]

def data(tab):
    """What can be bought at all; the numbers of the lists are the scripts' own."""
    if not DATA.has_key(tab):
        d = DATA[tab] = {}
        for r in L.U.shop(tab).split(u"\x02"):
            if not r: continue
            l, id, pic, t = r.split(u"\x03", 3)
            d.setdefault(int(l), []).append((int(id), str(pic), t))
    return DATA[tab]

def _type(tab, l, i):
    try: q = data(tab).get(l, [])
    except: L.oops('advanced start'); return -1
    if 0 <= i < len(q): return q[i][0]
    return -1

def _begin():
    PALETTE[0] = Tabs(); DATA.clear()

def install(C):
    """Before the mod's modules copy the names."""
    import __builtin__
    off = lambda *a: OFF
    OFF = Tabs(); OFF.on = 0
    names = {
        'getASBuilding': lambda i: _type(0, 2, i), 'getASUnit': lambda i: _type(1, 0, i),
        'getASRoute': lambda i: _type(2, 0, i), 'getASImprovement': lambda i: _type(2, 1, i),
        'initWBToolAdvancedStartControl': _begin, 'getWBToolAdvancedStartTabCtrl': lambda: PALETTE[0],
        'addWBAdvancedStartControlTabs': lambda: None, 'initWBToolPlayerControl': lambda: None,
        'addWBPlayerControlTabs': lambda: None, 'initWBToolEditCtrl': lambda *a: None,
        'getWBToolNormalPlayerTabCtrl': off, 'getWBToolNormalMapTabCtrl': off,
        'getWBToolDiplomacyTabCtrl': off, 'getWBToolEditTabCtrl': off,
        'setWBInitialCtrlTabPlacement': lambda: None, 'setFocusToCVG': lambda: None,
        'isMouseOverGameSurface': lambda: bool(OVER[0]),
    }
    for k, f in names.items():
        setattr(C, k, f); setattr(__builtin__, k, f)
    class CyCamera(object):
        def JustLookAtPlot(self, p):
            if p is not None and not p.isNone(): L.U.look_plot(p.getX(), p.getY())
        def __getattr__(self, n):
            if n[:2] == '__': raise AttributeError(n)
            return lambda *a: 0
    C.CyCamera = __builtin__.CyCamera = CyCamera

def leave():
    """The script's "Begin": what is left of the points becomes gold."""
    C = L.GC[1]
    C.CyMessageControl().sendAdvancedStartAction(C.AdvancedStartActionTypes.ADVANCEDSTARTACTION_EXIT,
                                                 L.GC[2].getActivePlayer(), -1, -1, -1, True)
    L.log("advanced start: done")

def follow():
    """Opens and closes the screen as the DLL says. True when that changed."""
    on = int(L.U.advanced())
    if on == SHOWN[0]: return False
    SHOWN[0] = on; PLOT[0] = AIM[0] = None; OVER[0] = 0; _points[0] = None
    import CvScreensInterface as SI
    try:
        if on: SI.showWorldBuilderScreen(); draw()
        else: SI.hideWorldBuilderScreen()
    except: L.oops('advanced start')
    L.log("advanced start: %d" % on)
    return True

def _state_now():
    p = L.GC[0].getPlayer(L.GC[2].getActivePlayer())
    return L.RES[0], L.RES[1], p.getAdvancedStartPoints(), L.GC[0].getTeam(p.getTeam()).getTotalLand(), p.getNumCities(), p.getNumUnits()

def tick():
    if not SHOWN[0]: return
    s = _state_now()
    if s != _points[0]:
        # Something was bought: a tech may bring new things. Keep what is chosen.
        first = _points[0] is None; _points[0] = s
        if not first:
            h = _script(); t = PALETTE[0].tab; old = -1
            try:
                l = h.m_iAdvancedStartCurrentList[t]; i = h.m_iAdvancedStartCurrentIndexes[t]
                old = _type(t, l, i); DATA.clear()
                q = [e[0] for e in data(t).get(l, [])]
                if old in q: h.m_iAdvancedStartCurrentIndexes[t] = q.index(old)
            except: L.oops('advanced start')
        aim(); draw()
    S._updating[0] = 1              # so that only what the DLL marked counts as changed
    try:
        try: _script().updateScreen()
        except: L.oops('advanced start')
    finally: S._updating[0] = 0

def aim():
    h = _script()
    try: r = h.getHighlightPlot(())
    except: L.oops('advanced start'); r = None
    if not r or not OVER[0]: r = None
    AIM[0] = r

def lines():
    if not SHOWN[0] or not AIM[0]: return ""
    return "AIM\t%d\t%d\n" % (AIM[0][0], AIM[0][1])

def over(x, y):
    """The mouse went to another plot; -1: off the map."""
    if not SHOWN[0]: return
    OVER[0] = int(x >= 0)
    if x >= 0:
        PLOT[0] = L.GC[1].CyMap().plot(x, y)
        _script().mouseOverPlot(())
    aim()

def place(x, y, right):
    if not SHOWN[0]: return
    over(x, y); h = _script(); k = L.U.keys()
    a = (bool(k & 1), bool(k & 2), bool(k & 4))
    if right: h.rightMouseDown((_enum(),) + a)       # as CvScreensInterface hands it on
    else: h.leftMouseDown(a)
    h.m_bLeftMouseDown = h.m_bRightMouseDown = False

def click(name, d1, d2):
    p = PALETTE[0]
    if name[:7] == '~as.tab': p.setActiveTab(d2)
    else:
        import CvScreensInterface as SI
        SI.WorldBuilderOnAdvancedStartBrushSelected((d1 % 10, d2, d1 // 10))
    aim(); draw(); L.U.dirty()

def help(d1, d2):
    q = data(d1 // 10).get(d1 % 10, [])
    if 0 <= d2 < len(q): return q[d2][2]
    return u""

def draw():
    """The window at the right edge: tabs, below them the chosen one's pictures."""
    p = PALETTE[0]; s = S.Screen("WorldBuilderScreen", _enum()); h = _script()
    for n in [k for k in s.ORDER if k[:4] == '~as.']: s.deleteWidget(n)
    if not p.names: return
    C = L.GC[1]; d = data(p.tab); step = CELL + 2; edge = 12
    size = [S.measure(n)[0] + 24 for n in p.names]
    room = L.RES[0] - 240 - 2 * edge
    per = max(1, min(max([len(q) for q in d.values()] + [1]), p.cols[p.tab], room / step - 1))
    w = max(sum(size) + 4 * (len(size) - 1), per * step)
    lines = 0
    for q in d.values(): lines += (len(q) + w / step - 1) / (w / step)
    low = max(1, min(lines, (L.RES[1] - 190 - 34 - 2 * edge) / step))
    if lines > low: w += 14
    x = L.RES[0] - w - 2 * edge
    s.addPanel("~as.panel", u"", u"", True, False, x, 0, w + 2 * edge, low * step + 40 + 2 * edge, C.PanelStyles.PANEL_STYLE_MAIN)
    at = x + edge
    for i in range(len(p.names)):
        s.setButtonGFC("~as.tab%d" % i, p.names[i], "", at, edge, size[i], 26, HELP, 990, i, C.ButtonStyles.BUTTON_STYLE_STANDARD)
        s.W["~as.tab%d" % i].state = (i == p.tab)
        at += size[i] + 4
    try: chosen = (h.m_iAdvancedStartCurrentList[p.tab], h.m_iAdvancedStartCurrentIndexes[p.tab])
    except: chosen = (0, 0)
    s.addMultiListControlGFC("~as.list", u"", x + edge, edge + 34, w, low * step + 4, max(d.keys() + [0]) + 1, CELL, CELL)
    rows = s.W["~as.list"].extra['rows']
    for l in d.keys():
        rows[l] = [[d[l][i][1], HELP, p.tab * 10 + l, i, True, (l, i) == chosen] for i in range(len(d[l]))]
    s.m.dim = [0, 0, L.RES[0], L.RES[1]]; s.m.rev += 1
