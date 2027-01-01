# cv4_globe.py - CyGlobeLayerManager and CyGlobeLayer, which in retail are EXE classes.
#
# The layers of the far view (the original's globe view): the row of buttons
# beside the minimap there, and the list of a layer's options above them. The
# mod's main interface draws both from what these classes tell it
# (CvMainInterface.updateGlobeviewButtons). Python 2.4.
#
# What there is comes from the DLL, through the host (Cv4LiveInterface.h):
# CvGame::getGlobeLayers() (name, help text, button style, number of options,
# needs the far view, cities zoom), CvGameTextMgr::getGlobeLayerName() (the
# options' texts) and CvPlayer::getGlobeLayerColors() (what a layer paints: a
# colour for each plot and signs standing on plots). The strategy layer is the
# EXE's own (GLOBE_LAYER_STRATEGY, -1), last in the original's row; the DLL only
# knows its options' names.
#
# Shown on the map by the engine (layer_overlay.cpp) from lines(): the signs in
# both views, the plots' colours in the far view. The strategy layer's own
# drawing is at the end of this file: lines and signs the player puts on the map.

import time

# The EXE's own layer: type, name, help text, button style, options, needs the far view, cities zoom
_EXE = ((-1, 'STRATEGY', 'TXT_KEY_GLOBELAYER_STRATEGY', 'Button_HUDGlobeStrategy_Style', 5, True, False),)
# The buttons beside the minimap in the near view that stand for a layer.
ICONS = {'RESOURCES': 'ResourceIcons', 'UNITS': 'UnitIcons'}

LAYERS = []
CURRENT = [-1]
LOG = [None]

def _C():
    import CvPythonExtensions as C
    return C

def _text(key):
    try:
        t = _C().CyTranslator().getText(key, ())
        if t and t[:8] != "TXT_KEY_": return t
    except: pass
    return u""

def _U():
    import _cv4ui
    return _cv4ui

class CyGlobeLayer(object):
    """row: type, name, help text, button style, options, needs the far view, cities zoom."""
    def __init__(self, row=None):
        self.row = row; self.option = 0; self.names = {}
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return lambda *a: 0
    def isNone(self): return self.row is None
    def getType(self):
        if self.row is None: return -2
        return self.row[0]
    def getName(self): return self.row and self.row[1] or ""
    def getButtonStyle(self): return self.row and self.row[3] or ""
    def helpText(self): return self.row and _text(self.row[2]) or u""
    def getNumOptions(self):
        if self.row is None: return 0
        return self.row[4]
    def getCurrentOption(self):
        if self.option >= self.getNumOptions(): self.option = 0
        return self.option
    def getOptionName(self, i):
        i = int(i)
        if not 0 <= i < self.getNumOptions(): return u""
        if i not in self.names:
            try: self.names[i] = _U().globe_option(self.row[0], i)
            except: self.names[i] = u""
        return self.names[i]
    def _religions(self):
        try: return self.row[0] == int(_C().GlobeLayerTypes.GLOBE_LAYER_RELIGION)
        except: return self.row[1] == 'RELIGION'
    def getOptionButton(self, i):
        i = int(i)
        if self.row is not None and 0 <= i < self.getNumOptions() and self._religions():
            return _C().CyGlobalContext().getReligionInfo(i).getButton()
        return ""
    def isGlobeviewRequired(self): return bool(self.row and self.row[5])
    def shouldCitiesZoom(self): return bool(self.row and self.row[6])
    def needsPlayerFilter(self): return False
    def registerGlobeLayer(self): pass

_NONE = CyGlobeLayer()

class SwitchLayer(CyGlobeLayer):
    """A layer of the map that the player can turn off and on (docs/MAP_LAYERS.md,
    switch="1"): a button in the far view's row whose list has one line, the layer's
    label, in the colour of the chosen option while the layer is shown. A click on the
    line switches it. Texts and the button's style are the layer file's."""
    def __init__(self, number, one):
        CyGlobeLayer.__init__(self, (-100 - number, one['name'], one['label'] or one['name'], one['button'], 1, True, False))
    def _label(self):
        t = self.row[2]
        if t[:8] == 'TXT_KEY_': return _text(t) or unicode(t)
        return unicode(t)
    def helpText(self): return self._label()
    def getOptionName(self, i):
        if int(i) == 0: return self._label()
        return u""
    def getCurrentOption(self):
        import cv4_layers
        if cv4_layers.shown(self.row[1]): return 0
        return -1
    def flip(self):
        import cv4_layers
        cv4_layers.show(self.row[1], not cv4_layers.shown(self.row[1]))
        if LOG[0]: LOG[0]("map layer %s shown %d" % (self.row[1], cv4_layers.shown(self.row[1])))

def _switches():
    try:
        import cv4_layers
        s = cv4_layers.switches()
        return [SwitchLayer(i, s[i]) for i in range(len(s))]
    except:
        import sys
        if LOG[0]: LOG[0]("map layer switches: %s" % str(sys.exc_info()[1])[:200])
        return []

def layers():
    """The DLL's layers, then the EXE's own. Asked once there is a game."""
    if not LAYERS:
        rows = []
        try:
            for r in _U().globe_layers().split(u"\x02"):
                f = r.split(u"\x03")
                if len(f) >= 7: rows.append((int(f[0]), str(f[1]), str(f[2]), str(f[3]), int(f[4]), f[5] == u"1", f[6] == u"1"))
        except:
            import sys
            if LOG[0]: LOG[0]("globe layers: %s" % str(sys.exc_info()[1])[:200])
        if not rows: return [CyGlobeLayer(r) for r in _EXE] + _switches()          # no game yet: ask again
        LAYERS.extend([CyGlobeLayer(r) for r in rows + list(_EXE)] + _switches())
        if LOG[0]: LOG[0]("globe layers from the DLL: %s" % " ".join(["%s(%d)" % (l.getName(), l.getNumOptions()) for l in LAYERS]))
    return LAYERS

def layer(i):
    try: i = int(i)
    except: return _NONE
    l = layers()
    if 0 <= i < len(l): return l[i]
    return _NONE

def current(): return layer(CURRENT[0])

def find(name):
    l = layers()
    for i in range(len(l)):
        if l[i].getName() == name: return i
    return -1

def _changed():
    """The current layer or its option is another one: the icon views follow,
    and the script draws its buttons and list again."""
    try:
        import cv4_hud_live as L
        name = current().getName()
        for k in ICONS.keys(): L.VIEW[ICONS[k]] = name == k
        L._view['at'] = -99.0; L._view['bonus'] = None
        _paint['at'] = -99.0
        C = _C()
        C.CyInterface().setDirty(C.InterfaceDirtyBits.GlobeInfo_DIRTY_BIT, True)
        C.CyInterface().setDirty(C.InterfaceDirtyBits.GlobeLayer_DIRTY_BIT, True)
        L.U.dirty()
    except:
        import sys
        if LOG[0]: LOG[0]("globe layers: %s" % str(sys.exc_info()[1])[:200])

def set_current(i):
    """A layer by its number; -1 or the one that shows: none."""
    try: i = int(i)
    except: i = -1
    if not 0 <= i < len(layers()): i = -1
    if i == CURRENT[0]: return
    tool_off()
    CURRENT[0] = i
    if LOG[0]: LOG[0]("globe layer %d %s" % (i, current().getName()))
    if i >= 0 and current().isGlobeviewRequired():
        import cv4_saves, cv4_hud_live
        if not cv4_saves.FAR[0]: cv4_hud_live.far_view(True)
    _changed()

def toggle(i):
    if int(i) == CURRENT[0]: set_current(-1)
    else: set_current(i)

def set_option(i):
    l = current(); i = int(i)
    if isinstance(l, SwitchLayer):
        if i == 0: l.flip(); _changed()
        return
    if l.isNone() or not 0 <= i < l.getNumOptions(): return
    if l.getName() == 'STRATEGY': i = _strategy_option(i)
    if i == l.option: return
    l.option = i
    if LOG[0]: LOG[0]("globe layer %s option %d" % (l.getName(), i))
    _changed()

def far(on):
    """The far view came or went. A layer that needs it goes with it."""
    if not on and current().isGlobeviewRequired():
        tool_off()
        CURRENT[0] = -1
    _changed()
    try:
        # The row beside the minimap changes between the near view's buttons and the layers'.
        C = _C()
        C.CyInterface().setDirty(C.InterfaceDirtyBits.SelectionButtons_DIRTY_BIT, True)
    except: pass

def widget(wt, d1):
    """A click on a layer's button or on one of its options. True when it was one."""
    W = _C().WidgetTypes
    if wt == int(W.WIDGET_GLOBELAYER): toggle(d1); return True
    if wt == int(W.WIDGET_GLOBELAYER_OPTION): set_option(d1); return True
    return False

HELP = 100004           # widget number that marks the help of a sign on the map (layer_overlay.cpp)

def help(wt, d1):
    """Help of a layer's button: the EXE's, not the DLL's. Or of a sign of the
    layer on the map: CvPlotIndicatorData.m_strHelpText. None: not ours."""
    if wt == HELP: return sign_help(d1)
    if wt != int(_C().WidgetTypes.WIDGET_GLOBELAYER): return None
    return layer(d1).helpText()

def shows_bonus(i):
    """The resource layer's choice, as CvPlayer::getResourceLayerColors():
    everything; general (neither happy nor healthy); luxuries; food. Only used
    when the DLL could not be asked (lines() gave nothing)."""
    l = current()
    if l.getName() != 'RESOURCES' or l.getCurrentOption() == 0: return True
    b = _C().CyGlobalContext().getBonusInfo(i)
    happy = b.getHappiness() != 0; healthy = b.getHealth() != 0
    return (not happy and not healthy, happy and not healthy, healthy and not happy)[l.option - 1]

# ---- what the current layer paints -------------------------------------------
# For the engine, among the lines about the map (cv4_ipc.h, "LAYER"). Asked from
# the DLL again when the layer, its option, the turn or the player is another
# one, and every few seconds while it shows (units move).
# The serial is never one an earlier game of this engine used.
_paint = {'key': None, 'at': -99.0, 'body': "", 'serial': int(time.time()) % 100000000, 'signs': 0}

def _build(l):
    C = _C(); g = C.CyGame(); m = C.CyMap()
    import cv4_hud_live as L
    raw = _U().globe_layer(l.getType(), l.getCurrentOption())
    me = g.getActiveTeam(); gc = C.CyGlobalContext()
    out = []; pictures = {}; n = -1
    for r in raw.split(u"\n"):
        f = r.split(u"\t")
        if f[0] == u"C" and len(f) >= 5:
            out.append("LAYERC\t%s\t%s\t%s\t%s\n" % (str(f[1]), str(f[2]), str(f[3]), str(f[4])))
        elif f[0] == u"I" and len(f) >= 9:
            n += 1
            x = int(f[1]); y = int(f[2]); colour = str(f[3]); flags = int(f[5])
            if x < 0 or y < 0: continue
            if flags & 2:
                # m_bTestEnemyVisibility (the "enemies in our land" choice): the EXE's test.
                # Taken as: a unit we are at war with, on our own land. Its colour is meant
                # to be red (the DLL sets one part of it three times).
                p = m.plot(x, y); o = int(f[6])
                if p.isNone() or p.getTeam() != me or o < 0: continue
                t = gc.getPlayer(o).getTeam()
                if t == me or not gc.getTeam(me).isAtWar(t): continue
                colour = "ff0000"
            t = L.texture(str(f[8]), "")
            if t not in pictures:
                pictures[t] = len(pictures)
                out.append("LAYERT\t%d\t%s\n" % (pictures[t], t))
            out.append("LAYERI\t%d\t%d\t%d\t%s\t%s\t%d\n" % (n, x, y, colour, str(f[4]), pictures[t]))
    _paint['signs'] = n + 1
    return "".join(out)

def lines():
    """'' when no layer of the DLL is chosen, or when it could not be asked."""
    l = current()
    if l.isNone() or l.getType() < 0:
        _paint['key'] = None; _paint['body'] = ""
        return ""
    C = _C(); g = C.CyGame()
    key = (l.getName(), l.getCurrentOption(), g.getGameTurn(), g.getActivePlayer())
    now = time.time()
    if key != _paint['key'] or abs(now - _paint['at']) > 3:
        _paint['at'] = now
        try: body = _build(l)
        except:
            import sys
            if LOG[0]: LOG[0]("globe layer %s: %s" % (l.getName(), str(sys.exc_info()[1])[:200]))
            _paint['key'] = None; _paint['body'] = ""
            return ""
        if body != _paint['body'] or key[:2] != (_paint['key'] or ())[:2]:
            _paint['serial'] += 1
            if LOG[0] and key != _paint['key']:
                LOG[0]("globe layer %s option %d paints %d signs, %d bytes" % (key[0], key[1], _paint['signs'], len(body)))
        _paint['key'] = key; _paint['body'] = body
    return "LAYER\t%d\t%s\t%d\n%s" % (_paint['serial'], l.getName(), l.getCurrentOption(), _paint['body'])

def sign_help(n):
    """The help text of a sign of the current layer (CvPlotIndicatorData.m_strHelpText)."""
    try: return _U().globe_help(int(n))
    except: return u""

# ---- the strategy layer: lines and signs the player puts on the map -------------
# The options, by CvGameTextMgr::getGlobeLayerName: 0 view, 1 new line, 2 new sign,
# 3 delete, 4 delete all lines. In the original the EXE does the drawing; how it
# takes the clicks has not been read, so this is ours: with "new line" each click
# on the map is a corner of the line, with "new sign" a click asks for the words,
# with "delete" a click takes away the player's sign there and the lines that end
# there. A right click or Esc puts the tool down. Lines are kept with the signs
# (kind 1, text "x2 y2") and so saved with the game; they show while the layer does.
FROM = [None]           # where the line being drawn has come to

def strategy():
    return current().getName() == 'STRATEGY'

def tool():
    """1 line, 2 sign, 3 delete; 0: none in hand."""
    l = current()
    if l.getName() != 'STRATEGY' or l.option not in (1, 2, 3): return 0
    return l.option

def _mode(on):
    C = _C(); m = 0
    if on:
        for n in ('INTERFACEMODE_SIGN', 'INTERFACEMODE_PING', 'INTERFACEMODE_GO_TO'):
            if hasattr(C.InterfaceModeTypes, n): m = int(getattr(C.InterfaceModeTypes, n)); break
    try: _U().mode(m)
    except: pass

def _strategy_option(i):
    """What the layer's option becomes when the player clicks option i."""
    FROM[0] = None
    if i == 4:
        import cv4_saves
        me = _C().CyGame().getActivePlayer()
        cv4_saves.keep([s for s in cv4_saves.signs() if not (s[0] == 1 and s[3] == me)])
        if LOG[0]: LOG[0]("strategy layer: all lines deleted")
        i = 0
    _mode(i in (1, 2, 3))
    return i

def tool_off():
    """The tool is put down: another layer, the near view, a right click, Esc."""
    l = current()
    had = l.getName() == 'STRATEGY' and (l.option != 0 or FROM[0] is not None)
    FROM[0] = None
    if l.getName() == 'STRATEGY' and l.option != 0:
        l.option = 0
        _mode(False)
    if had: _changed()

def click(x, y):
    """A click on the map with a tool in hand."""
    import cv4_saves
    C = _C(); me = C.CyGame().getActivePlayer(); t = tool()
    x = int(x); y = int(y)
    if t == 1:
        if FROM[0] is not None and FROM[0] != (x, y):
            l = cv4_saves.signs(); l.append([1, FROM[0][0], FROM[0][1], me, u"%d %d" % (x, y)])
            cv4_saves.keep(l)
        FROM[0] = (x, y)
    elif t == 2:
        def done(r, p):
            if p is None and r.getEditBoxString(0).strip(): cv4_saves.put(x, y, me, r.getEditBoxString(0).strip())
            _changed()
        w = cv4_saves.Window(_text("TXT_KEY_GLOBELAYER_STRATEGY_NEW_SIGN") or current().getOptionName(2) or u"Sign", done)
        w.createEditBox(u"", 0); w.setEditBoxMaxCharCount(40, 40, 0)
        w.cancel(_text("TXT_KEY_SCREEN_CANCEL") or u"Cancel"); w.open(True)
    elif t == 3:
        def ends(s):
            if (s[1], s[2]) == (x, y): return True
            try: return tuple([int(v) for v in s[4].split()]) == (x, y)
            except: return False
        cv4_saves.keep([s for s in cv4_saves.signs()
                        if not (s[3] == me and ((s[0] == 0 and (s[1], s[2]) == (x, y)) or (s[0] == 1 and ends(s))))])
    _mode(tool() != 0)              # a click leaves the tool in hand
    _changed()

def line_lines(signs, me):
    """For the engine: the player's lines, and the corner the next one starts from."""
    if not strategy(): return ""
    out = []
    for s in signs:
        if s[0] != 1 or s[3] != me: continue
        try: x2, y2 = [int(v) for v in s[4].split()]
        except: continue
        out.append("SLINE\t%d\t%d\t%d\t%d\t%d\n" % (s[1], s[2], x2, y2, me))
    if FROM[0] is not None: out.append("SLINE\t%d\t%d\t%d\t%d\t%d\n" % (FROM[0][0], FROM[0][1], FROM[0][0], FROM[0][1], me))
    return "STRATEGY\n" + "".join(out)           # the layer shows: the names on the map too, also in the far view

class CyGlobeLayerManager(object):
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return lambda *a: 0
    def getNumLayers(self): return len(layers())
    def getLayer(self, i): return layer(i)
    def getLayerID(self, name): return find(str(name))
    def getCurrentLayerID(self): return CURRENT[0]
    def getCurrentLayer(self): return current()
    def getCurrentLayerName(self): return current().getName()
    def setCurrentLayer(self, i): set_current(i)

def install(C, logger=None):
    """Before the mod's modules copy the names."""
    LOG[0] = logger
    C.CyGlobeLayerManager = CyGlobeLayerManager; C.CyGlobeLayer = CyGlobeLayer
    try:
        import __builtin__
        __builtin__.CyGlobeLayerManager = CyGlobeLayerManager
    except: pass
