import sys, Cv4Env
# Make the py2.4 stdlib (.pyc) importable IMMEDIATELY, before any other code runs.
# Otherwise a re-exec that raises before the main path-setup block (line ~615) leaves
# stdlib off sys.path, so even the execfile wrapper's `import traceback` fails -> the
# real error is swallowed and the bootstrap silently dies (-> no cv4_hud.tsv -> no UI).
# This guarantees os/re/traceback are always available. (Idempotent across re-execs.)
_R0 = Cv4Env.base_root
for _sd0 in (_R0 + "/Warlords/Assets/Python/System", _R0 + "/Assets/Python/System"):
    if _sd0 not in sys.path: sys.path.insert(0, _sd0)
_mhdir = Cv4Env.host_dir
LOG = _mhdir + '/ui_bootstrap.log'
def _w(s):
    try:
        f = open(LOG, 'w'); f.write(s); f.close()
    except:
        pass

import time as _time0
_T_BOOT = _time0.time()
def _chk(s):
    # stage tracer: last value in ui_chk.txt = where the bootstrap hung
    try:
        f = open(_mhdir + '/ui_chk.txt', 'w'); f.write(s); f.close()
    except: pass

_THEME_BY_SUFFIX = {}   # setStyle name -> (atlasRel, cols, rows, col, row)
_THEME_LOADED = [False]
def _load_themes(resource_dirs):
    """Parse Civ4 .thm theme files: map a control style name to the atlas cell
    its .Default GBitmap references, e.g.
      style SF_CtrlTheme_Civ4_Control_Button_HUDAdvisorDomestic_Style {
        with GFC_Control_Button_Image {
          .Default = GBitmap("Civ4/HUD/HUD_icons.tga", HVGrid, 10, 10, 0, 0); }}
    Keyed by the setStyle() name (suffix after 'Control_')."""
    if _THEME_LOADED[0]: return _THEME_BY_SUFFIX
    _THEME_LOADED[0] = True
    import os, re
    pstyle = re.compile(r'^\s*style\s+(\S+)')
    pdef   = re.compile(r'\.Default\s*=\s*GBitmap\(\s*"([^"]+)"\s*,\s*HVGrid\s*,'
                        r'\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)')
    for rd in resource_dirs:
        if not os.path.isdir(rd): continue
        for root, dirs, files in os.walk(rd):
            for fn in files:
                if not fn.lower().endswith('.thm'): continue
                try:
                    cur = None
                    for line in open(os.path.join(root, fn), 'r'):
                        ms = pstyle.match(line)
                        if ms: cur = ms.group(1); continue
                        md = pdef.search(line)
                        if md and cur:
                            key = cur.split("Control_", 1)[-1]   # -> "Button_..._Style"
                            if key not in _THEME_BY_SUFFIX:
                                _THEME_BY_SUFFIX[key] = (md.group(1),
                                    int(md.group(2)), int(md.group(3)),
                                    int(md.group(4)), int(md.group(5)))
                except: pass
    return _THEME_BY_SUFFIX


# -- GameText formatting for CyTranslator().getText().
_GT_ARG = [None]   # lazily-compiled regex holder (NO module-level import: this
                   # file is execfile'd before sys.path has the py2.4 stdlib, so a
                   # top-level `import re` here aborts the WHOLE bootstrap on a
                   # fresh process -> no cv4_hud.tsv -> no HUD. Import at call time.)
def _gt_format(s, args):
    # Same rules as Cv4UtilityFacade::getText: %s1 %d1 %D1 (signed) %f1, with an
    # optional :form and _Name, and [NUM1:turn:turns]. String arguments that are
    # text keys are translated.
    if _GT_ARG[0] is None:
        import re
        _GT_ARG[0] = re.compile(u'%([sdDfFc])([1-9])(?::([0-9]))?(?:_[A-Za-z0-9_]*|[A-Za-z0-9]+_[A-Za-z0-9_]*|[A-Z][a-z][A-Za-z0-9]*)?\x02?')
        _GT_ARG.append(re.compile(u'\\[NUM([1-9]):([^:\\]]*):([^\\]]*)\\]'))
        _GT_ARG.append(re.compile(u'%\\[([sdDfFc][1-9][^\\]]*)\\]'))
    if args is None: args = ()
    elif not isinstance(args, (tuple, list)): args = (args,)
    s = s.replace(u"%%", u"\x01")
    # %[s3_leader] is %s3_leader with its end marked.
    s = _GT_ARG[2].sub(u'%\\1\x02', s)
    def _sub(mo):
        i = int(mo.group(2)) - 1
        if i >= len(args): return u""
        v = args[i]; t = mo.group(1)
        try:
            if t == 'd': return u"%d" % int(v)
            if t == 'D': return u"%+d" % int(v)
            # The mod passes text icons as numbers to %F and %c.
            if t in 'cF' and isinstance(v, (int, long)) and v >= 8483: return unichr(v)
            if t in 'fF': return u"%g" % round(float(v), 2)
            if isinstance(v, str): v = unicode(v, 'latin-1')
            v = unicode(v)
            if v[:4] == u'TXT_': v = _gt_lookup(v)
            return _gt_form(v, int(mo.group(3) or 1) - 1)
        except: return u""
    def _num(mo):
        i = int(mo.group(1)) - 1
        try:
            if abs(int(args[i])) == 1: return mo.group(2)
        except: pass
        return mo.group(3)
    s = _GT_ARG[1].sub(_num, s)
    return _GT_ARG[0].sub(_sub, s).replace(u"\x01", u"%")

def _gt_form(v, n):
    # "Roman:Romans": one word in several forms (see _gtForm in the host).
    if u':' not in v or u': ' in v or u'<' in v or u'[' in v: return v
    f = v.split(u':')
    if 0 <= n < len(f) and f[n]: return f[n]
    return f[0] or v

def _gt_lookup(key):
    # The host's text table, so Python and the DLL always agree.
    import _cv4host
    try: k = str(key)
    except: return key
    return _cv4host.get_text(k)


# -- HUD click dispatch ----------------------------------------------------
# The engine hit-tests a click and sends "hud\t<name>\t<wtype>\t<d1>\t<d2>";
# modhost calls _hud_click(...) which replays it into the mod's OWN handleInput
# via a fake inputClass (so we reuse Civ4's dispatch instead of reimplementing).
class _HudInput(object):
    def __init__(self, name, code, d1, d2):
        self._n = name; self._c = code; self._d1 = d1; self._d2 = d2
        self._bt = 0; self._pyfile = None
    def getNotifyCode(self):   return self._c
    def getFunctionName(self): return self._n
    def getData(self):  return self._d1
    def getData1(self): return self._d1
    def getData2(self): return self._d2
    def getID(self):    return self._d1
    def getButtonType(self): return self._bt     # real widget type (for screen dispatch)
    def getPythonFile(self): return self._pyfile
    def getFlags(self): return 0
    def getMouseX(self): return 0
    def getMouseY(self): return 0
    def isShiftKeyDown(self): return False
    def isCtrlKeyDown(self):  return False
    def isAltKeyDown(self):   return False
    def __getattr__(self, n):
        def _m(*a, **k): return 0
        return _m

_G_MAININTERFACE = [None]
_CLICKLOG = _mhdir + '/ui_click.log'

# Advisor buttons are WIDGET_ACTION: the EXE opens the screen itself.
# button -> (CvScreensInterface function, its arguments)
_CONTROL_SCREENS = {
    'DomesticAdvisorButton':  ('showDomesticAdvisor', ([],)),
    'FinanceAdvisorButton':   ('showFinanceAdvisor', ()),
    'CivicsAdvisorButton':    ('showCivicsScreen', ()),
    'ForeignAdvisorButton':   ('showForeignAdvisorScreen', ([-1],)),
    'MilitaryAdvisorButton':  ('showMilitaryAdvisor', ()),
    'TechAdvisorButton':      ('showTechChooser', ()),
    'ReligiousAdvisorButton': ('showReligionScreen', ()),
    'EspionageAdvisorButton': ('showEspionageAdvisor', ()),
    'VictoryAdvisorButton':   ('showVictoryScreen', ()),
    'InfoAdvisorButton':      ('showInfoScreen', ([0, 0],)),
    'GuildButton':            ('showGuildScreen', ()),
    'TrophyButton':           ('showTrophyHall', ()),
    'SomniumButton':          ('showSomniumIntroPopUp', None),
}

def _open_control_screen(name):
    e = _CONTROL_SCREENS[name]
    try:
        if e[1] is None:        # the card game asks for an opponent first
            import CvSomniumInterface as SO, CvPythonExtensions as C
            getattr(SO, e[0])([C.CyGame().getActivePlayer()])
            return
        import CvScreensInterface as SI
        getattr(SI, e[0])(*e[1])
    except:
        import traceback
        _clog("%s (%s) CRASH\n%s" % (name, e[0], traceback.format_exc()[-900:]))

def _hud_screen(line):
    import cv4_screens
    cv4_screens.act(line, _clog)

def _clog(s):
    try: open(_CLICKLOG, 'a').write(s + "\n")
    except: pass

def _hud_started(loaded):
    """What retail's EXE tells the mod's event script when a game begins."""
    try:
        import cv4_options
        cv4_options.started(loaded)
    except:
        import traceback
        _clog("options ERR %s" % traceback.format_exc()[-900:])
    try:
        import cv4_saves
        cv4_saves.started(loaded)
    except: _clog("saves ERR %s" % sys.exc_info()[1])
    # A map script may have things to place that need a running game (the engine's
    # RenderTest): its cv4AfterStart() is called once a new game on it has begun.
    if not loaded:
        try:
            _ms = sys.modules.get(C.CyMap().getMapScriptName())
            if _ms is not None and hasattr(_ms, 'cv4AfterStart'):
                import cv4_popup, time
                # What it places is not news: a map with every hero and wonder on it
                # would open hundreds of announcements and films. Nothing new is
                # shown while it works and for a while after (the rules tell the
                # scripts of it a little later).
                cv4_popup.QUIET[0] = time.time() + 600
                try: _ms.cv4AfterStart()
                finally: cv4_popup.QUIET[0] = time.time() + 12
                _clog("map script's cv4AfterStart ran")
        except:
            import traceback
            _clog("map script's cv4AfterStart ERR %s" % traceback.format_exc()[-1200:])
    try:
        import CvEventInterface
        if loaded: CvEventInterface.onEvent(('OnLoad', '', 0, 0, 0, 0, 0, 0))
        else: CvEventInterface.onEvent(('GameStart', 0, 0, 0, 0, 0, 0))
        _clog("told the event script: loaded=%d" % loaded)
    except:
        import traceback
        _clog("game start ERR %s" % traceback.format_exc()[-900:])

def _hud_popup(serial, item):
    """An answer to a pop-up. It may open one of the mod's screens."""
    import sys, os
    try:
        import CvPythonExtensions as C
        import CvPath
        import _cv4ui
        import cv4_popup
        if serial >= cv4_popup.FIRST: cv4_popup.click(serial, item)
        else: _cv4ui.popup_click(serial, item)
        _clog("popup %s item %s" % (serial, item))
    except:
        import traceback
        _clog("popup ERR %s" % traceback.format_exc()[:600])

def _hud_click(name, wt, d1, d2):
    """A click on the main interface. Same order as retail: the mod's own
    handleInput first, then what the DLL does for the widget. Buttons that open
    an advisor go through the EXE there, so they are looked up here."""
    import sys, os
    try:
        import CvPythonExtensions as C
        import CvPath
        import cv4_hud_live as L
        code = 0
        try: code = int(C.NotifyCode.NOTIFY_CLICKED)
        except: pass
        wti = -1
        try: wti = int(wt)
        except: pass
        import cv4_screens                      # splits "Name12" as the original does
        ic = cv4_screens.Input(0, name, code, wti, int(d1), int(d2), int(d1))
        rc = 0
        if name in _CONTROL_SCREENS: _open_control_screen(name)
        else:
            if L.HUD[0] is not None:
                try: rc = L.HUD[0].handleInput(ic)
                except: rc = "handleInput ERR " + str(sys.exc_info()[1])[:80]
            if not rc and wti >= 0: rc = L.widget(wti, d1, d2)
        _clog("click %s wt=%s d1=%s d2=%s -> %s" % (name, wt, d1, d2, rc))
    except:
        import traceback
        _clog("click %s ERR %s\n%s" % (name, sys.exc_info()[1], traceback.format_exc()[:400]))


R    = Cv4Env.base_root
BTS  = Cv4Env.bts_root
MOD  = Cv4Env.mod_root + "/Assets/Python"
SYS1 = R + "/Warlords/Assets/Python/System"      # full 2.4 stdlib (.pyc)
SYS2 = R + "/Assets/Python/System"               # vanilla stdlib part

try:
    # Evict any python27 contamination from a previous probe (the interpreter
    # persists across execfile, and 2.7 .py shadowed the real 2.4 .pyc).
    for name in list(sys.modules.keys()):
        m = sys.modules.get(name)
        if m is not None and 'python27' in (getattr(m, '__file__', '') or '').lower():
            del sys.modules[name]
    # Bootstrap stdlib first (so os/re load from the real 2.4 .pyc), then walk
    # each Assets/Python (mod -> BTS -> Warlords -> vanilla) + its subdirs, the
    # way Civ4 layers its Python search path. mod wins (listed first).
    # Make the stdlib importable FIRST (prepend the System dirs) so we can then
    # use os.walk to discover the rest of the path. Importing os before this
    # would fail -- os.pyc lives in SYS1/SYS2.
    _stdlib = [SYS1, SYS2]
    sys.path[:] = _stdlib + [p for p in sys.path
                             if ('python27' not in p.lower()) and (p not in _stdlib)]
    import os as _os
    _chk("0: entered main-try, os imported")
    # Disable Python 2.x's case-sensitive import check (PEP 235) - the AoE/BTS
    # Python has case-mismatched filenames (e.g. import CvUnVictoryScreen vs
    # CvUNVictoryScreen.py) that the real game tolerates via PYTHONCASEOK. Without
    # this, importing CvScreensInterface fails and every advisor screen is blocked.
    _os.environ['PYTHONCASEOK'] = '1'
    front = list(_stdlib)
    bases = [MOD,
             BTS + "/Assets/Python",
             R + "/Warlords/Assets/Python",
             R + "/Assets/Python"]
    # Recurse into nested subdirs (Screens/PlatyBuilder, etc.) the way Civ4 does;
    # a one-level walk misses the WorldBuilder screen set CvScreensInterface needs.
    for b in bases:
        if _os.path.isdir(b):
            try:
                for root, subs, files in _os.walk(b):
                    if root not in front: front.append(root)
            except: pass
    rest = [p for p in sys.path if ('python27' not in p.lower()) and (p not in front)]
    sys.path[:] = front + rest
    _chk("A: path setup done")

    out = []
    out.append("--- stdlib (real 2.4 .pyc) ---")
    for mod in ['codecs', 'encodings', 'os', 'string', 're', 'traceback', 'types', 'copy']:
        try:
            __import__(mod); out.append("  %-12s OK" % mod)
        except:
            ei = sys.exc_info(); out.append("  %-12s FAIL %s: %s" % (mod, ei[0].__name__, str(ei[1])[:90]))
    _chk("B: stdlib imported")

    import CvPythonExtensions as C
    _chk("C: CvPythonExtensions imported")
    # Civ4 mod code uses lowercase true/false everywhere (normally pulled in via
    # `from CvPythonExtensions import *`). Our embedded boost module exports the
    # Cy classes/enums but not these aliases -- inject them into the module and
    # builtins so both star-imports and bare references resolve.
    try:
        if not hasattr(C, 'true'):  C.true = True
        if not hasattr(C, 'false'): C.false = False
        import __builtin__ as _bi
        if not hasattr(_bi, 'true'):  _bi.true = True
        if not hasattr(_bi, 'false'): _bi.false = False
        # NotifyCode enum is missing from the embedded CvPythonExtensions but
        # CvMainInterface.handleInput compares against it. The numbers matter:
        # many scripts (Caveman2Cosmos, Ashes of Erebus) compare with 0, 4, 11...
        if not hasattr(C, 'NotifyCode'):
            class _NotifyCode(object):
                NOTIFY_CURSOR_MOVE_ON = 4
                NOTIFY_CURSOR_MOVE_OFF = 5
                NOTIFY_CHARACTER = 6
                NOTIFY_CLICKED = 0
                NOTIFY_DOUBLE_CLICKED = 1
                NOTIFY_NEW_HILITE = 101
                NOTIFY_LISTBOX_ITEM_SELECTED = 11
                NOTIFY_FLYOUT_ITEM_SELECTED = 12
                NOTIFY_FOCUS = 2
                NOTIFY_UNFOCUS = 3
                NOTIFY_SLIDER_NEWVALUE = 102
                NOTIFY_MOVIE_DONE = 19
                NOTIFY_SLIDER_NEWSTOP = 20
            C.NotifyCode = _NotifyCode
        if not hasattr(_bi, 'NotifyCode'): _bi.NotifyCode = C.NotifyCode
        # And for the keys: InputTypes was the EXE's too.
        if not hasattr(C, 'InputTypes'):
            class _InputTypes(object): NO_INPUT = -1
            # In the order of the SDK's FInputDevice.h: the game counts keys the same way.
            _k = ['NONE', 'ESCAPE'] + [str(_i) for _i in range(10)] + ['MINUS'] + [chr(65 + _i) for _i in range(26)]
            _k += ['EQUALS', 'BACKSPACE', 'TAB', 'LBRACKET', 'RBRACKET', 'RETURN', 'LCONTROL', 'SEMICOLON', 'APOSTROPHE', 'GRAVE',
                   'LSHIFT', 'BACKSLASH', 'COMMA', 'PERIOD', 'SLASH', 'RSHIFT', 'NUMPADSTAR', 'LALT', 'SPACE', 'CAPSLOCK']
            _k += ['F%d' % _i for _i in range(1, 13)] + ['NUMLOCK', 'SCROLL'] + ['NUMPAD%d' % _i for _i in range(10)]
            _k += ['NUMPADMINUS', 'NUMPADPLUS', 'NUMPADPERIOD', 'NUMPADEQUALS', 'AT', 'UNDERLINE', 'COLON', 'NUMPADENTER', 'RCONTROL',
                   'VOLUMEDOWN', 'VOLUMEUP', 'NUMPADCOMMA', 'NUMPADSLASH', 'SYSRQ', 'RALT', 'PAUSE', 'HOME', 'UP', 'PGUP', 'LEFT',
                   'RIGHT', 'END', 'DOWN', 'PGDN', 'INSERT', 'DELETE']
            for _i in range(len(_k)): setattr(_InputTypes, 'KB_' + _k[_i], _i)
            C.InputTypes = _InputTypes
        if not hasattr(_bi, 'InputTypes'): _bi.InputTypes = C.InputTypes
        # The same for which button it was; tested as bits.
        if not hasattr(C, 'MouseFlags'):
            class _MouseFlags(object):
                MOUSE_LBUTTONDOWN = 8192
                MOUSE_LBUTTONUP = 16384
                MOUSE_LBUTTONDBLCLK = 32768
                MOUSE_RBUTTONDOWN = 65536
                MOUSE_RBUTTONUP = 131072
                MOUSE_RBUTTONDBLCLK = 262144
                MOUSE_MBUTTONDOWN = 524288
                MOUSE_MBUTTONUP = 1048576
            C.MouseFlags = _MouseFlags
        if not hasattr(_bi, 'MouseFlags'): _bi.MouseFlags = C.MouseFlags
    except: pass
    CMDS = []
    # A chameleon that quacks as both number and string, so the HUD's layout
    # arithmetic (x = screen.getFoo() + 4) and text use both survive against the
    # fake toolkit -- letting interfaceScreen() run end-to-end while we record
    # every widget call into CMDS instead of crashing on the first None+int.
    class _Any(object):
        def __int__(self): return 0
        def __index__(self): return 0
        def __long__(self): return 0
        def __float__(self): return 0.0
        def __str__(self): return ""
        def __unicode__(self): return u""
        def __nonzero__(self): return False
        def __len__(self): return 0
        def __add__(s, o): return o
        def __radd__(s, o): return o
        def __sub__(s, o): return s
        def __rsub__(s, o): return o
        def __mul__(s, o): return 0
        def __rmul__(s, o): return 0
        def __div__(s, o): return 0
        def __mod__(s, o): return s
        def __neg__(s): return s
        def __call__(s, *a, **k): return s
        def __getitem__(s, k): return s
        def __iter__(s): return iter([])
        def __getattr__(s, n): return s
        def __cmp__(s, o): return 0
        def __hash__(s): return 0
    _ANY = _Any()
    class _Screen(object):
        def __init__(self, *a, **k): self._n = a and a[0] or "?"
        def getXResolution(self): return 1296
        def getYResolution(self): return 759
        def isNone(self): return False
        def __getattr__(self, name):
            def _m(*a, **k):
                CMDS.append((name, a))      # store RAW args for the normalizer
                return _ANY
            return _m
    class _DummyMeta(type):
        # class-level attr access (e.g. CyFractal.FracVals, an enum on the class)
        # must also resolve to the chameleon, else `import`-time NameError/AttributeError.
        def __getattr__(cls, name): return _ANY
    class _Dummy(object):
        """Generic shim for an EXE-published Cy* class: any method returns _ANY."""
        __metaclass__ = _DummyMeta
        STAND_IN = 1
        def __init__(self, *a, **k): pass
        def __getattr__(self, name):
            def _m(*a, **k): return _ANY
            return _m
    # CyInterface gates the whole HUD on getShowInterface()==INTERFACE_SHOW and
    # various should*/is* predicates. The _ANY chameleon breaks this (its __cmp__
    # returns 0 so `!= X` is always False). Give it a real interface shim that
    # returns the actual INTERFACE_SHOW int and sane predicate values.
    try:    _SHOW_VAL = int(C.InterfaceVisibility.INTERFACE_SHOW)
    except: _SHOW_VAL = 0
    class _Iface(object):
        STAND_IN = 1
        def getShowInterface(self):  return _SHOW_VAL
        def isCityScreenUp(self):    return False
        def getXResolution(self):    return 1296
        def getYResolution(self):    return 759
        def __getattr__(self, name):
            def _m(*a, **k):
                # Conservative: avoid the should*/is* full-display + unit-specific
                # paths that call real Cy methods and throw headless. The static
                # chrome (advisor bar, minimap, panels) is gated on
                # getShowInterface()==INTERFACE_SHOW, not these predicates.
                if name.startswith('should') or name.startswith('can') \
                   or name.startswith('is') or name.startswith('has'):
                    return False
                return _ANY
            return _m
    _iface_singleton = _Iface()
    # The main interface and the full-window screens are live models.
    if _mhdir not in sys.path: sys.path.insert(0, _mhdir)
    # sys.path has over two hundred folders: answer "where is module X" from one listing.
    try:
        import cv4_import
        cv4_import.install()
    except: pass
    import cv4_hud_live, cv4_screens
    def _ScreenCls(*a):
        if a and a[0] == "MainInterface": return cv4_hud_live.MainScreen(*a)
        return cv4_screens.Screen(*a)
    C.CyGInterfaceScreen = _ScreenCls
    try:
        import __builtin__ as _bi4
        _bi4.CyGInterfaceScreen = _ScreenCls
    except: pass
    C.CyInterface = lambda : _iface_singleton   # always our shim (real one absent)
    out.append("  CyInterface shim: INTERFACE_SHOW=%d" % _SHOW_VAL)
    # CvPath derives installDir from os.getcwd(), which is modhost's dir, not the
    # BTS install root -- so its assetsPath[2] (used by the modular Python loader
    # for Modules\NormalModules) points at a path that doesn't exist. Override it
    # with the real mod/BTS Assets dirs (backslashes: the mod concatenates "\\..").
    try:
        try: import CvPath
        except ImportError:             # only AoE has it; ours look here for the folders
            CvPath = type(sys)('CvPath')
            sys.modules['CvPath'] = CvPath
        _ma = (MOD[:-len("/Python")]).replace("/", "\\")          # real mod Assets
        _ba = (R + "/Beyond the Sword/Assets").replace("/", "\\")  # real BTS Assets
        CvPath.assetsPath = [_ma, _ba, _ma, _ba]
        CvPath.installDir = (R + "/Beyond the Sword").replace("/", "\\")
        CvPath.installActiveModAssetsDir = _ma
        out.append("patched CvPath.assetsPath[2] -> %s" % CvPath.assetsPath[2])
    except:
        ei = sys.exc_info()
        out.append("CvPath patch FAIL %s: %s" % (ei[0].__name__, str(ei[1])[:90]))

    # CyTranslator is an EXE class; ours reads the host's text table.
    try:
        class _GTrans(object):
            def getText(self, key, args=()):
                s = _gt_format(_gt_lookup(key), args)
                if u'[ICON_' in s:
                    L = sys.modules.get('cv4_hud_live')
                    if L is not None and L.GC[0] is not None: s = L.icons(s)
                return s
            def getTextKeyValue(self, key): return self.getText(key, ())
            def getColorText(self, key, args, iColor):
                return self.changeTextColor(self.getText(key, args), iColor)
            def changeTextColor(self, s, iColor):
                if iColor is None or int(iColor) < 0: return s
                c = C.CyGlobalContext().getColorInfo(int(iColor)).getColor()
                return u"<color=%d,%d,%d,%d>%s</color>" % (int(c.r*255), int(c.g*255), int(c.b*255), int(c.a*255), s)
            def getObjectText(self, key, uiForm):
                parts = self.getText(key, ()).split(u":")
                if 0 <= uiForm < len(parts): return parts[uiForm]
                return parts[0]
            def getCurrentLanguage(self): return 0
            def changeTextTime(self, *a): return None
            def isNone(self): return False
            def __getattr__(self, n):
                def _m(*a, **k): return ""
                return _m
        _gtrans_singleton = _GTrans()
        C.CyTranslator = lambda : _gtrans_singleton
        try:
            import __builtin__ as _bi3
            _bi3.CyTranslator = C.CyTranslator
        except: pass
        out.append("  CyTranslator: host text table")
    except:
        out.append("  CyTranslator load FAIL %s" % str(sys.exc_info()[1])[:90])
    # Other EXE-published classes the HUD/import-chain reference; shim if absent.
    _chk("D: before shim loop")
    _shimmed = []
    for nm in ['CyEngine', 'CyCamera', 'CyArtFileMgr',
               'CyAudioGame', 'CyUserProfile', 'CyGameTextMgr', 'CyHallOfFame',
               'CyGlobeLayerManager', 'CyMessageControl',
               # advisor/screen import-chain references our DLL doesn't export:
               'CyFractal', 'CyReplayInfo', 'CyStatistics', 'CyMainMenu',
               'CyPropertyManipulators', 'CyDeal', 'CyArea', 'CyInfoBase',
               'CyPathFinder', 'CyConsole', 'CyDiplomacy', 'CyPopup',
               'CyPopupInfo', 'CyFlagEntity']:
        if not hasattr(C, nm):
            setattr(C, nm, _DummyMeta(nm, (_Dummy,), {})); _shimmed.append(nm)
    # Also publish every shim into __builtin__: modules already imported in a
    # prior probe tick did their `from CvPythonExtensions import *` before these
    # existed, so a bare reference (CyGlobeLayerManager()) only resolves via
    # builtins now. Real EXE classes stay untouched (only missing ones shimmed).
    try:
        import __builtin__ as _bi2
        for nm in _shimmed:
            if not hasattr(_bi2, nm): setattr(_bi2, nm, getattr(C, nm))
    except: pass
    out.append("shimmed EXE classes: %s" % _shimmed)

    import cv4_popup, cv4_options, cv4_globe
    cv4_popup.install(C)
    cv4_globe.install(C, _clog)
    cv4_options.install(C, _os.path.dirname(cv4_popup.__file__), _clog)
    import cv4_saves
    cv4_saves.install(C, _clog)
    import cv4_diplo
    cv4_diplo.install(C)
    import cv4_end
    cv4_end.install(C)
    import cv4_advstart
    cv4_advstart.install(C)
    import cv4_worldbuilder
    cv4_worldbuilder.install(C)
    import cv4_compat
    out.append("renewed: %d" % cv4_compat.renew(C))
    import time as _time
    out.append("--- mod imports --- (host parts took %.1f s)" % (_time.time() - _T_BOOT))
    # The original loads this one first (its PythonDbg.log). Scripts that import each other
    # in circles (BUG, Caveman2Cosmos) work in that order only.
    for mod in ['CvEventInterface', 'CvUtil', 'CvScreenEnums', 'CvScreensInterface',
                'CvMainInterface',
                # last: the screens import it, and it imports the screens
                'CvGameInterface']:
        try:
            _t0 = _time.time(); __import__(mod); out.append("  %-18s OK  %.1f s" % (mod, _time.time() - _t0))
        except:
            ei = sys.exc_info(); out.append("  %-18s FAIL %s: %s" % (mod, ei[0].__name__, str(ei[1])[:160]))

    # Force the mod's data layer to initialize. CvEventManager.loadData() sets
    # .cf (CustomFunctions) + the Tools dicts (Units/Heroes/Improvements/...).
    # Normally a game-start EVENT triggers it, but our Python iface no-ops the
    # DLL->Python events, so screens reading em.cf (e.g. Tech: cf.getHero) hit
    # None and crash mid-build. verifyLoaded() runs the mod's own init; it self-
    # guards on a loaded flag, so it's cheap on the ~5s re-execs.
    try:
        import CvEventInterface as _CEI
        _em = _CEI.getEventManager()
        _t0 = _time.time()
        if hasattr(_em, 'verifyLoaded'): _em.verifyLoaded(False)
        out.append("  mod data init: cf set=%s  %.1f s" % (getattr(_em, 'cf', None) is not None, _time.time() - _t0))
    except:
        out.append("  mod data init FAIL %s" % str(sys.exc_info()[1])[:110])
    # These read the mod's data tables while they load.
    for mod in ['CvSpellInterface', 'CvRandomEventInterface']:
        try:
            __import__(mod); out.append("  %-18s OK" % mod)
        except:
            ei = sys.exc_info(); out.append("  %-18s FAIL %s: %s" % (mod, ei[0].__name__, str(ei[1])[:160]))
    # --- the live main interface -----------------------------------------
    out.append("--- main interface ---")
    try:
        import CvMainInterface as MI
        MI.CyGInterfaceScreen = _ScreenCls
        cv4_options.hook()
        # What only code can mend for this one mod: host.py in our folder for it
        # (cv4_engine/mods/README.md). It runs with the mod's scripts loaded.
        try:
            import cv4_layers, os as _osq
            _own = cv4_layers.folder() + '/host.py'
            if cv4_layers.folder() and _osq.path.isfile(_own):
                execfile(_own, {'__name__': 'cv4_mod_host', '__file__': _own, 'C': C})
                out.append("  the mod's host.py ran")
        except:
            ei = sys.exc_info(); out.append("  the mod's host.py FAILED %s: %s" % (ei[0].__name__, str(ei[1])[:160]))
        # Modules keep the translator they saw at import time.
        for _m in sys.modules.values():
            if _m is not None and hasattr(_m, 'CyTranslator') and _m is not C:
                try:
                    _m.CyTranslator = C.CyTranslator
                    if hasattr(_m, 'localText'): _m.localText = _gtrans_singleton
                except: pass
        _res = []
        for ad in CvPath.assetsPath:
            _rd = _os.path.dirname(ad) + "\\Resource"
            if _rd not in _res: _res.append(_rd)
        # What neither the mod nor the expansion has comes from the first game.
        _ga = [(R + d + "/Assets").replace("/", "\\") for d in ("/Warlords", "")]
        _res.append((R + "/Resource").replace("/", "\\"))
        cv4_hud_live.install(C, MI, _load_themes(_res), CvPath.assetsPath[:2] + _ga, _res)
        out.append("  installed")
    except:
        import traceback as _tb
        out.append("  FAIL " + _tb.format_exc()[:900])
    _w("\n".join(out))
except:
    ei = sys.exc_info()
    _w("TOPLEVEL FAIL %s: %s" % (ei[0].__name__, str(ei[1])))
