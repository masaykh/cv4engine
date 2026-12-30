# cv4_globe.py - CyGlobeLayerManager and CyGlobeLayer, which in retail are EXE classes.
#
# The layers of the far view (the original's globe view): the row of buttons
# beside the minimap there, and the list of a layer's options above them. The
# mod's main interface draws both from what these classes tell it
# (CvMainInterface.updateGlobeviewButtons). Python 2.4.
#
# What there is comes from the DLL: CvGame::getGlobeLayers() (name, help text,
# button style, number of options, needs the globe view, cities zoom) and
# CvGameTextMgr::getGlobeLayerName() (the options' texts). Neither can be called
# from a script, so their contents are repeated here; the strategy layer is the
# EXE's own (GLOBE_LAYER_STRATEGY), last in the original's row.
#
# Shown on the map: the resource layer (with its choice of resources) and the
# unit layer are the two icon views beside the minimap (cv4_hud_live.VIEW).
# Culture, trade, religion and the strategy layer's drawing are not drawn yet.

# name, help text, button style, options, needs the far view, cities zoom
#   options: a list of text keys, or 'religions'
_DLL = (
    ('UNITS', 'TXT_KEY_GLOBELAYER_UNITS', 'Button_HUDGlobeUnit_Style',
     ['TXT_KEY_GLOBELAYER_UNITS_ALLMILITARY', 'TXT_KEY_GLOBELAYER_UNITS_TEAMMILITARY',
      'TXT_KEY_GLOBELAYER_UNITS_ENEMY_TERRITORY_MILITARY', 'TXT_KEY_GLOBELAYER_UNITS_ENEMYMILITARY',
      'TXT_KEY_GLOBELAYER_UNITS_DOMESTICS'], False, False),
    ('RESOURCES', 'TXT_KEY_GLOBELAYER_RESOURCES', 'Button_HUDBtnResources_Style',
     ['TXT_KEY_GLOBELAYER_RESOURCES_EVERYTHING', 'TXT_KEY_GLOBELAYER_RESOURCES_GENERAL',
      'TXT_KEY_GLOBELAYER_RESOURCES_LUXURIES', 'TXT_KEY_GLOBELAYER_RESOURCES_FOOD'], False, False),
    ('CULTURE', 'TXT_KEY_GLOBELAYER_CULTURE', 'Button_HUDGlobeCulture_Style', [], True, True),
    ('TRADE', 'TXT_KEY_GLOBELAYER_TRADE', 'Button_HUDGlobeTrade_Style', [], True, True),
    ('RELIGION', 'TXT_KEY_GLOBELAYER_RELIGION', 'Button_HUDGlobeReligion_Style', 'religions', True, True),
    ('STRATEGY', 'TXT_KEY_GLOBELAYER_STRATEGY', 'Button_HUDGlobeStrategy_Style',
     ['TXT_KEY_GLOBELAYER_STRATEGY_VIEW', 'TXT_KEY_GLOBELAYER_STRATEGY_NEW_LINE',
      'TXT_KEY_GLOBELAYER_STRATEGY_NEW_SIGN', 'TXT_KEY_GLOBELAYER_STRATEGY_DELETE',
      'TXT_KEY_GLOBELAYER_STRATEGY_DELETE_LINES'], True, False),
)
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

class CyGlobeLayer(object):
    def __init__(self, row=None):
        self.row = row; self.option = 0
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return lambda *a: 0
    def isNone(self): return self.row is None
    def getName(self): return self.row and self.row[0] or ""
    def getButtonStyle(self): return self.row and self.row[2] or ""
    def helpText(self): return self.row and _text(self.row[1]) or u""
    def getNumOptions(self):
        if self.row is None: return 0
        if self.row[3] == 'religions': return _C().CyGlobalContext().getNumReligionInfos()
        return len(self.row[3])
    def getCurrentOption(self):
        if self.option >= self.getNumOptions(): self.option = 0
        return self.option
    def getOptionName(self, i):
        i = int(i)
        if not 0 <= i < self.getNumOptions(): return u""
        if self.row[3] == 'religions': return _C().CyGlobalContext().getReligionInfo(i).getDescription()
        return _text(self.row[3][i])
    def getOptionButton(self, i):
        i = int(i)
        if self.row is not None and self.row[3] == 'religions' and 0 <= i < self.getNumOptions():
            return _C().CyGlobalContext().getReligionInfo(i).getButton()
        return ""
    def isGlobeviewRequired(self): return bool(self.row and self.row[4])
    def shouldCitiesZoom(self): return bool(self.row and self.row[5])
    def needsPlayerFilter(self): return False
    def registerGlobeLayer(self): pass

_NONE = CyGlobeLayer()

def layers():
    if not LAYERS: LAYERS.extend([CyGlobeLayer(r) for r in _DLL])
    return LAYERS

def layer(i):
    try: i = int(i)
    except: return _NONE
    if 0 <= i < len(layers()): return LAYERS[i]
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
    CURRENT[0] = i
    if LOG[0]: LOG[0]("globe layer %d %s" % (i, current().getName()))
    if i >= 0 and LAYERS[i].isGlobeviewRequired():
        import cv4_saves, cv4_hud_live
        if not cv4_saves.FAR[0]: cv4_hud_live.far_view(True)
    _changed()

def toggle(i):
    if int(i) == CURRENT[0]: set_current(-1)
    else: set_current(i)

def set_option(i):
    l = current(); i = int(i)
    if l.isNone() or not 0 <= i < l.getNumOptions() or i == l.option: return
    l.option = i
    if LOG[0]: LOG[0]("globe layer %s option %d" % (l.getName(), i))
    _changed()

def far(on):
    """The far view came or went. A layer that needs it goes with it."""
    if not on and current().isGlobeviewRequired():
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

def help(wt, d1):
    """Help of a layer's button: the EXE's, not the DLL's. None: not ours."""
    if wt != int(_C().WidgetTypes.WIDGET_GLOBELAYER): return None
    return layer(d1).helpText()

def shows_bonus(i):
    """The resource layer's choice, as CvPlayer::getResourceLayerColors():
    everything; general (neither happy nor healthy); luxuries; food."""
    l = current()
    if l.getName() != 'RESOURCES' or l.getCurrentOption() == 0: return True
    b = _C().CyGlobalContext().getBonusInfo(i)
    happy = b.getHappiness() != 0; healthy = b.getHealth() != 0
    return (not happy and not healthy, happy and not healthy, healthy and not happy)[l.option - 1]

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
