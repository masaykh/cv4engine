# -*- coding: utf-8 -*-
# cv4_mapenv.py — Python environment for running real Civ4 map scripts.
#
# ModHost execfile()s this once, before CvMap::init, after setting the asset
# roots on a `Cv4Env` module. Two jobs:
#
#   1. sys.path. Map scripts `import CvMapGeneratorUtil, CvUtil,
#      MapScriptTools` and pull in stdlib (random, math, array, operator,
#      time). None of that is importable under Py_NoSiteFlag with a bare
#      embedded interpreter, so we lay the search path out the way Civ4
#      does: the 2.4 stdlib first, then every Assets/Python tree
#      mod -> BTS -> Warlords -> vanilla, then the map directories.
#
#   2. The four Cy classes the RETAIL EXE used to publish, which the mod DLL
#      does not: CyFractal, CyTranslator, CyEngine, CyPythonMgr. See
#      cv4_pyshim.h for why these are missing and why CyFractal is the one
#      that needs native backing. They are injected as attributes of
#      CvPythonExtensions, because that is where a map script's
#      `from CvPythonExtensions import *` looks for them.
#
# Python 2.4 ONLY — no `with`, no `x if c else y`, no `except E as e`, no
# generator expressions in argument position. The interpreter really is 2.4.

import sys

_STATUS = []


def _note(s):
    _STATUS.append(s)
    try:
        import _cv4host
        _cv4host.host_log(s)
    except Exception:
        pass


# ── Asset roots ──────────────────────────────────────────────────────────
# ModHost sets these; fall back to nothing rather than guessing a path
# (per the project rule that asset roots come from the mod install, never
# from a hardcoded drive).
try:
    import Cv4Env
    _MOD = getattr(Cv4Env, 'mod_root', '')
    _BTS = getattr(Cv4Env, 'bts_root', '')
    _BASE = getattr(Cv4Env, 'base_root', '')
except ImportError:
    _MOD = _BTS = _BASE = ''

_WARLORDS = ''
if _BASE:
    _WARLORDS = _BASE + '/Warlords'


def _norm(p):
    return p.replace('\\', '/').rstrip('/')


_MOD, _BTS, _BASE, _WARLORDS = _norm(_MOD), _norm(_BTS), _norm(_BASE), _norm(_WARLORDS)
# Mods may read the player's CivilizationIV.ini. What they write (Caveman2Cosmos: its era
# and itself as the start mod) goes to a copy here: the file belongs to the original game.
def _guard_ini():
    import __builtin__
    if hasattr(__builtin__, '_cv4_open'): return
    real = __builtin__._cv4_open = __builtin__.open
    home = _norm(getattr(Cv4Env, 'options', '') or (Cv4Env.host_dir + '/x')).split('/')
    copy = '/'.join(home[:-1] + ['CivilizationIV.%s.ini' % (_MOD or 'x').split('/')[-1]])
    def opened(name, mode='r', *more):
        if isinstance(name, basestring) and _norm(name).lower().endswith('/civilizationiv.ini'):
            if mode[:1] in 'wa' or '+' in mode: return real(copy, mode, *more)
            try: return real(copy, mode, *more)
            except IOError: pass
        return real(name, mode, *more)
    __builtin__.open = opened
_guard_ini()
# Scripts find the game's folder by the program that runs (Caveman2Cosmos).
if _BTS: sys.executable = _BTS.replace('/', '\\') + '\\Civ4BeyondSword.exe'

# ── Step 1: stdlib ───────────────────────────────────────────────────────
# The complete 2.4 stdlib ships as .pyc under Warlords/Assets/Python/System,
# with a partial set under the vanilla Assets/Python/System. These must go
# on the path BEFORE anything imports `os`, since os.pyc itself lives there.
_stdlib = []
for _p in (_WARLORDS + '/Assets/Python/System', _BASE + '/Assets/Python/System'):
    if _p and _p not in _stdlib:
        _stdlib.append(_p)

# Evict any python27 contamination a previous probe may have cached: 2.7
# .py files shadow the real 2.4 .pyc and blow up on import.
for _name in list(sys.modules.keys()):
    _m = sys.modules.get(_name)
    if _m is not None:
        _f = getattr(_m, '__file__', '') or ''
        if 'python27' in _f.lower():
            del sys.modules[_name]

sys.path[:] = _stdlib + [p for p in sys.path
                         if ('python27' not in p.lower()) and (p not in _stdlib)]

try:
    import os as _os
except ImportError:
    _os = None
    _note('FATAL: stdlib not importable; checked %r' % (_stdlib,))

# ── Step 2: Assets/Python trees + map directories ────────────────────────
if _os is not None:
    # Civ4 tolerates case-mismatched module filenames (the mod has
    # `import CvUnVictoryScreen` against CvUNVictoryScreen.py); the retail
    # game effectively runs with PYTHONCASEOK, so match it or those imports
    # fail under Python 2's PEP 235 case check.
    _os.environ['PYTHONCASEOK'] = '1'

    _front = list(_stdlib)

    # Content layering: the mod wins, then BTS, then Warlords, then vanilla.
    _bases = []
    for _r in (_MOD, _BTS, _WARLORDS, _BASE):
        if _r:
            _bases.append(_r + '/Assets/Python')
    # Recurse: MapScriptTools lives at the top of the mod's Python dir but
    # CvMapGeneratorUtil's helpers and the screen sets live in subdirs, and
    # a one-level scan misses them.
    for _b in _bases:
        if _os.path.isdir(_b):
            try:
                for _root, _subs, _files in _os.walk(_b):
                    _root = _norm(_root)
                    if _root not in _front:
                        _front.append(_root)
            except Exception:
                pass

    # Map script directories. PrivateMaps is the mod's own set; PublicMaps
    # is where BTS/vanilla keep theirs. UnsupportedMaps is included because
    # AoE ships scripts there and the setup screen lists what it finds.
    _mapdirs = []
    for _r in (_MOD, _BTS, _WARLORDS, _BASE):
        if not _r:
            continue
        for _sub in ('/PrivateMaps', '/PublicMaps', '/UnsupportedMaps'):
            _d = _r + _sub
            if _os.path.isdir(_d) and _d not in _mapdirs:
                _mapdirs.append(_d)
    # What the host has registered besides: the engine's own map scripts, last.
    try:
        _have = [_x.replace('\\', '/').rstrip('/').lower() for _x in _mapdirs]
        for _d in Cv4Env.map_dirs:
            _d = _os.path.normpath(_d).replace('\\', '/')
            if _os.path.isdir(_d) and _d.rstrip('/').lower() not in _have: _mapdirs.append(_d); _have.append(_d.rstrip('/').lower())
    except Exception: pass
    for _d in _mapdirs:
        if _d not in _front:
            _front.append(_d)

    _rest = [p for p in sys.path
             if ('python27' not in p.lower()) and (p not in _front)]
    sys.path[:] = _front + _rest
    _note('sys.path: %d entries (%d map dirs)' % (len(sys.path), len(_mapdirs)))
    try:
        import cv4_import
        cv4_import.install()
        _note('import index installed')
    except Exception, _e: _note('no import index: %s' % _e)

# ── Step 3: the allowDefaultImpl flag module ─────────────────────────────
# Cv4PythonFacade reads `Cv4PyMgr.defaultImpl` after every dispatched call
# to answer CvDLLPythonIFaceBase::pythonUsingDefaultImpl(). A map script
# calling CyPythonMgr().allowDefaultImpl() is saying "I implement this hook
# but want the C++ default this time", and several AoE scripts rely on it
# (WorldOfErebus.normalizeStartingPlotLocations, for one).
import imp

if 'Cv4PyMgr' in sys.modules:
    _mgr = sys.modules['Cv4PyMgr']
else:
    _mgr = imp.new_module('Cv4PyMgr')
    _mgr.__file__ = '<cv4_mapenv>'
    sys.modules['Cv4PyMgr'] = _mgr
_mgr.defaultImpl = 0

# ── Step 4: the EXE-side Cy classes ──────────────────────────────────────
try:
    import _cv4host
except ImportError:
    _cv4host = None
    _note('WARNING: _cv4host native module missing - CyFractal will be inert')


class CyPythonMgr:
    """Retail EXE class. allowDefaultImpl() is the map-script contract for
    deferring a hook back to the DLL's C++ implementation."""

    def allowDefaultImpl(self):
        import Cv4PyMgr
        Cv4PyMgr.defaultImpl = 1

    def debugMsg(self, msg):
        if _cv4host:
            _cv4host.host_log('debug: %s' % (msg,))

    def debugMsgWide(self, msg):
        self.debugMsg(msg)

    def errorMsg(self, msg):
        if _cv4host:
            _cv4host.host_log('ERROR: %s' % (msg,))

    def errorMsgWide(self, msg):
        self.errorMsg(msg)


class CyFractal:
    """Retail EXE class, wrapping the DLL's DllExport CvFractal.

    The `random` argument every fracInit* takes is accepted and ignored:
    ModHost owns the CvRandom the native side feeds to CvFractal (seeded
    from CvInitCore's map rand seed), because a boost.python CyRandom
    cannot be unwrapped to a CvRandom* without boost headers. See the
    RANDOMNESS note in cv4_pyshim.h."""

    class FracVals:
        """CvFractal::FracVals, which retail exposed as a nested enum.
        Scripts reach for it as CyFractal.FracVals.DEFAULT_FRAC_X_EXP at
        class-definition time, so a missing FracVals is an AttributeError
        at *import*: CvMapGeneratorUtil and MapScriptTools both fail to
        load and every map script that imports them goes with them.
        Values are from CvFractal.h and are unchanged since vanilla."""
        FRAC_WRAP_X         = 0x0001
        FRAC_WRAP_Y         = 0x0002
        FRAC_PERCENT        = 0x0004   # return raw data as a percent
        FRAC_POLAR          = 0x0008   # zero the polar regions
        FRAC_CENTER_RIFT    = 0x0010   # rift down the middle of the world too
        FRAC_INVERT_HEIGHTS = 0x0020
        DEFAULT_FRAC_X_EXP  = 7
        DEFAULT_FRAC_Y_EXP  = 6

    def __init__(self):
        self._h = -1
        if _cv4host:
            self._h = _cv4host.fractal_new()

    def __del__(self):
        try:
            if _cv4host and self._h >= 0:
                _cv4host.fractal_free(self._h)
                self._h = -1
        except Exception:
            pass

    def fracInit(self, iNewXs, iNewYs, iGrain, random, iFlags,
                 iFracXExp=FracVals.DEFAULT_FRAC_X_EXP,
                 iFracYExp=FracVals.DEFAULT_FRAC_Y_EXP):
        if _cv4host:
            _cv4host.fractal_init(self._h, iNewXs, iNewYs, iGrain, iFlags,
                                  -1, iFracXExp, iFracYExp)

    def fracInitRifts(self, iNewXs, iNewYs, iGrain, random, iFlags, rifts,
                      iFracXExp=7, iFracYExp=6):
        _rh = -1
        if rifts is not None:
            _rh = getattr(rifts, '_h', -1)
        if _cv4host:
            _cv4host.fractal_init(self._h, iNewXs, iNewYs, iGrain, iFlags,
                                  _rh, iFracXExp, iFracYExp)

    def fracInitHints(self, iNewXs, iNewYs, iGrain, random, iFlags, hints,
                      iFracXExp=7, iFracYExp=6):
        if not _cv4host:
            return
        try:
            _h = list(hints)
        except TypeError:
            _h = []
        _cv4host.fractal_init_hinted(self._h, iNewXs, iNewYs, iGrain, iFlags,
                                     _h, iFracXExp, iFracYExp)

    def getHeight(self, x, y):
        if not _cv4host:
            return 0
        return _cv4host.fractal_height(self._h, x, y)

    def getHeightFromPercent(self, iPercent):
        if not _cv4host:
            return 0
        return _cv4host.fractal_height_pct(self._h, iPercent)


class CyTranslator:
    """Retail EXE class. Routed to the same GameText map ModHost's
    Cv4UtilityFacade::getText uses, so a TXT_KEY resolves identically
    whether the DLL or a map script asks for it."""

    def getText(self, key, args=None):
        if _cv4host:
            try:
                return _cv4host.get_text(key)
            except Exception:
                pass
        return key

    def getObjectText(self, key, form=0, bNoSubs=False):
        return self.getText(key)

    def stripHTML(self, s):
        return s

    def changeTextColor(self, s, color):
        return s

    def getColorText(self, s, color):
        return s


SIGNS = []        # what a script put on the map; cv4_saves.py takes it over

class CyEngine:
    """Retail EXE class. Everything here is presentation the 3D engine owns
    (map signs, landmark labels, coloured plot overlays, fog of war), none
    of which affects the generated map. Map scripts call the sign/landmark
    methods to annotate regions — MapScriptTools does this heavily — so
    these must exist and be harmless rather than raise mid-generation.
    Wiring them to real engine overlays is renderer work, not setup work."""

    def addSign(self, plot, player, caption):
        SIGNS.append((plot.getX(), plot.getY(), int(player), caption))

    def removeSign(self, plot, player):
        return None

    def getNumSigns(self):
        return 0

    def getSignByIndex(self, i):
        return None

    def addLandmark(self, plot, caption):
        SIGNS.append((plot.getX(), plot.getY(), -1, caption))

    def addLandmarkPopup(self, plot, caption):
        return None

    def removeLandmark(self, plot):
        return None

    def isNone(self):
        return False

    def isGlobeviewUp(self):
        return False

    def __getattr__(self, name):
        # Any other presentation call is a no-op returning 0 rather than an
        # AttributeError that would abort generation.
        def _noop(*a, **k):
            return 0
        return _noop


def NiTextOut(msg):
    """Retail EXE global: status text on the loading screen.

    Map scripts call this to report progress ("Adding Rivers....",
    "Generating Terrain  ..."). Trivial as it looks, its absence was fatal:
    a bare NameError inside generateTerrainTypes/addRivers/addFeatures makes
    callFunction report "not handled", and the DLL then SILENTLY falls back
    to its own C++ generator. The map still generates, so nothing looks
    broken - it just isn't the script's map. Routing it to the host log also
    makes generation progress visible for free."""
    if _cv4host:
        _cv4host.host_log('[NiTextOut] %s' % (msg,))
    return None


def shuffleList(iNum, rand, order):
    """Program function: order becomes 0..iNum-1, shuffled as the DLL's shuffleArray() does."""
    for i in range(iNum): order[i] = i
    for i in range(iNum):
        j = rand.get(iNum - i, "shuffleList") + i
        if i != j: order[i], order[j] = order[j], order[i]


class CyInterface:
    """Retail EXE class - in-game UI. Nothing a map script needs to actually
    do; it only has to exist and be harmless rather than raise."""

    def __getattr__(self, name):
        def _noop(*a, **k):
            return 0
        return _noop


class CyPopupInfo:
    """Retail EXE class - popup construction. Same rationale as CyInterface."""

    def __getattr__(self, name):
        def _noop(*a, **k):
            return 0
        return _noop


# ── Step 5: publish into CvPythonExtensions ──────────────────────────────
# Map scripts do `from CvPythonExtensions import *`, so the names must be
# attributes of that module. It already exists — ModHost pre-creates it so
# the DLL's boost.python class_<> registrations have a scope to attach to —
# and we only fill gaps, never shadow something the DLL published.
try:
    import CvPythonExtensions as _C

    _injected = []
    for _name, _obj in (('CyPythonMgr', CyPythonMgr),
                        ('CyFractal', CyFractal),
                        ('CyTranslator', CyTranslator),
                        ('CyEngine', CyEngine),
                        ('CyInterface', CyInterface),
                        ('CyPopupInfo', CyPopupInfo),
                        ('NiTextOut', NiTextOut),
                        ('shuffleList', shuffleList),
                        # Civ4's lowercase boolean aliases. The retail EXE
                        # publishes these and its Python leans on them -
                        # ErebusContinent.generatePlotTypes returns `true`.
                        ('true', True),
                        ('false', False)):
        if not hasattr(_C, _name):
            setattr(_C, _name, _obj)
            _injected.append(_name)
    import cv4_compat
    if not cv4_compat.DONE: _note('filled in: %s' % ' '.join(cv4_compat.install()))
    _note('injected into CvPythonExtensions: %s' % (', '.join(_injected) or 'none',))
except ImportError:
    _note('FATAL: CvPythonExtensions not importable')

# ── MapScriptTools ───────────────────────────────────────────────────────
# 8 of the mod's 12 map scripts do `import MapScriptTools as mst`, and that
# import used to fail outright with boost.python's "unidentifiable C++
# exception", taking every one of those scripts with it.
#
# Cause: MapScriptTools runs getModInfo() at MODULE SCOPE, which on a first
# run calls mapStats.mapStatistics(), which walks every tech through
#
#     while gc.getTechInfo(t).getPrereqOrTechs(i) in range(numTechs): i += 1
#
# an unbounded walk over a fixed 4-element heap array
# (NUM_OR_TECH_PREREQS). CvTechInfo::getPrereqOrTechs is a raw
# `m_piPrereqOrTechs[i]` with no bounds check, so for any tech that fills
# all four prereq slots the loop reads past the end. Retail gets away with
# it because whatever follows that allocation happens to hold a value
# outside range(numTechs), stopping the loop; under our host the heap is
# laid out differently and the read reaches unmapped memory. The AV comes
# back through boost.python as an unclassifiable C++ exception.
#
# Two fixes, because the import-time crash has to be prevented BEFORE we
# can patch anything:
#
#   1. Pre-seed MapScriptTools' own `bInitialized` global to True before
#      executing its body. getModInfo() guards the statistics pass with
#      `if not bInitialized:`, so this takes the module's own
#      already-initialised path. Nothing is lost: that block only prints a
#      "Mod Capabilities for Maps" banner.
#   2. Replace MapStats.getTechPrereqLists with a bounds-correct version,
#      so a later call during generation cannot hit the same read.


def _bounded_tech_prereqs(self, iTech):
    """MapStats.getTechPrereqLists, bounded by the real array sizes."""
    from CvPythonExtensions import CyGlobalContext
    _gc = CyGlobalContext()
    andTech = []
    orTech = []
    n = _gc.getNumTechInfos()
    if iTech < 0 or iTech >= n:
        return andTech, orTech
    info = _gc.getTechInfo(iTech)
    nAnd = _gc.getDefineINT('NUM_AND_TECH_PREREQS') or 4
    nOr = _gc.getDefineINT('NUM_OR_TECH_PREREQS') or 4
    for i in range(nAnd):
        v = info.getPrereqAndTechs(i)
        if v < 0 or v >= n:
            break
        andTech.append(v)
    for i in range(nOr):
        v = info.getPrereqOrTechs(i)
        if v < 0 or v >= n:
            break
        orTech.append(v)
    return andTech, orTech


def _preload_mapscripttools():
    if 'MapScriptTools' in sys.modules:
        return 'already imported'
    if _os is None:
        return 'no stdlib'
    _path = None
    try:
        _search = _bases
    except NameError:
        _search = []
    for _b in _search:
        _cand = _b + '/MapScriptTools.py'
        if _os.path.isfile(_cand):
            _path = _cand
            break
    if _path is None:
        return 'not found on any Assets/Python root'

    _m = imp.new_module('MapScriptTools')
    _m.__file__ = _path
    # bInitialized is NOT pre-set (it was, until 2027-01-02): the module's own first call of getModInfo()
    # at the end of the file must run as a first call. It is what defines bMars, bPfall, iNumPlotsX and the
    # other flags that the scripts read in getNumCustomMapOptions() and in every generation step; without
    # them each step raised and the map came out without peaks, forests or the script's options. A first
    # call touches no game state (no getModPaths, no climate); its one unsafe part, the statistics pass
    # with the tech walk, is taken out below.
    sys.modules['MapScriptTools'] = _m
    # Neutralise the module-scope getModInfo() call before executing the
    # module. That call is what reaches into live game state at menu time:
    #   getModInfo() -> civFolders.getModPaths() -> CyReplayInfo().createInfo(0)
    #     -> CvReplayInfo::createInfo -> CvPlayer::getName()
    #     -> GC.getLeaderHeadInfo(getLeaderType()).getDescription()
    # No player is initialised yet, so getLeaderType() is NO_LEADER,
    # getLeaderHeadInfo(-1) hands back a garbage reference and getDescription
    # faults on it (an access violation inside the DLL, seen as
    # CvInfoBase::getDescription+0x199). MST wraps the call in try/except so
    # the fault is survivable and silent -- but it is a real AV every boot.
    #
    # MapScriptTools' own author knew: getModPaths carries the comment "this
    # function can't go into __init__() since replay won't be ready". The
    # module-scope getModInfo() is an eager convenience; every MST script
    # calls it again from beforeGeneration(), where the game does exist.
    # Dropping just that one statement leaves every class and singleton
    # intact.
    _why = ''
    _src = ''
    try:
        _f = open(_path, 'r')
        _src = _f.read()
        _f.close()
    except Exception:
        _src = ''
    if _src:
        _srclines = _src.split(chr(10))
        _nstripped = 0
        for _li in range(len(_srclines)):
            if _srclines[_li].strip() == 'mapStats.mapStatistics( False )':
                _ind = _srclines[_li][:len(_srclines[_li]) - len(_srclines[_li].lstrip())]
                _srclines[_li] = _ind + 'pass  # [cv4] statistics pass (tech walk) left out'
                _nstripped += 1
        _src = chr(10).join(_srclines)
        if not _nstripped:
            _note('MapScriptTools: no statistics pass found to leave out')
    try:
        if _src:
            exec(compile(_src, _path, 'exec'), _m.__dict__)
        else:
            execfile(_path, _m.__dict__)
    except Exception:
        _ei = sys.exc_info()
        _why = '%s: %s' % (_ei[0].__name__, str(_ei[1])[:120])
        try:
            import traceback
            _fr = traceback.extract_tb(_ei[2])
            if _fr:
                _last = _fr[-1]
                _why += ' @%s:%d %s' % (_last[0].replace(chr(92), '/').split('/')[-1],
                                        _last[1], (_last[3] or '').strip()[:70])
        except Exception:
            pass

    # Fix 3: KEEP the module even when that trailing getModInfo() raises.
    #
    # The call is the LAST statement in the file (~line 8328): every class
    # and every module-level singleton (mapRegions, riverMaker, mapStats,
    # ...) is already constructed by the time it runs. What it does is read
    # live game state - map.getClimate(), game.getStartEra(),
    # gc.getGame().getHandicapType() - none of which exists at the menu, so
    # the info lookups get -1 and hand back None. Hence "'NoneType' object
    # has no attribute 'getType'".
    #
    # It is also not meant to be the only call. MapScriptTools' own docs say
    # getModInfo() "should be the first MST function executed" from
    # beforeGeneration(), and every MST script does call it there - by which
    # point the game IS initialised and it succeeds. The module-scope call is
    # an eager convenience. Throwing away a fully built module over it is
    # what cost us all 8 MST-based map scripts.
    _usable = hasattr(_m, 'getModInfo') and hasattr(_m, 'MapStats')
    if not _usable:
        del sys.modules['MapScriptTools']
        return 'FAILED (module unusable): %s' % (_why or 'unknown',)

    _cls = getattr(_m, 'MapStats', None)
    if _cls is not None:
        _cls.getTechPrereqLists = _bounded_tech_prereqs   # fix 2

    if _why:
        return ('usable; its first getModInfo() raised (%s)'
                % (_why,))
    return 'ok (statistics pass skipped, getTechPrereqLists bounded); bMars %r' % (getattr(_m, 'bMars', 'UNSET'),)



# The DLL of Caveman2Cosmos runs scripts out of its XML while it loads: for them the
# folders and classes above are set up early; the rest asks the rules, which come later.
if not Cv4Env.early:
    _note('MapScriptTools preload: %s' % (_preload_mapscripttools(),))

    # ── Self-check ───────────────────────────────────────────────────────────
    # One line per import that map generation depends on. When a script fails
    # to load, this is the first thing to read.
    _probe = []
    for _m in ('random', 'math', 'array', 'operator', 'time',
               'CvUtil', 'CvMapGeneratorUtil', 'MapScriptTools'):
        try:
            __import__(_m)
            _probe.append('%s=ok' % _m)
        except Exception:
            _ei = sys.exc_info()
            _probe.append('%s=FAIL(%s)' % (_m, str(_ei[1])[:60]))
            # Log where it actually failed. MapScriptTools in particular runs
            # getModInfo() at module scope, which calls into CyMap/CyGame -- so
            # an import failure here is usually "asked the DLL something before
            # that part of the game existed", not a syntax or path problem.
            try:
                import traceback
                _tb = traceback.format_exc()
                _note('%s import traceback:' % _m)
                for _line in _tb.split(chr(10))[-12:]:
                    if _line.strip():
                        _note('    ' + _line.rstrip())
            except Exception:
                pass
    _note('imports: ' + ' '.join(_probe))

try:
    _f = open(Cv4Env.host_dir + '/mapenv.log', 'w')
    _f.write('\n'.join(_STATUS))
    _f.write('\n\nsys.path:\n')
    for _p in sys.path:
        _f.write('  ' + str(_p) + '\n')
    _f.close()
except Exception:
    pass
