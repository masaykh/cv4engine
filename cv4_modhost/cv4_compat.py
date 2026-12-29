# Calls that our scripts and other mods' use, for a rules DLL that doesn't publish them
# (Caveman2Cosmos dropped or renamed about forty). Only gaps are filled; where Python has
# no other way to the value, the DLL's own function answers (_cv4host.ask).
import _cv4host
import CvPythonExtensions as C

ask = _cv4host.ask

def _fill(cls, **what):
    c = getattr(C, cls, None)
    if c is None: return
    for n, f in what.items():
        if not hasattr(c, n): setattr(c, n, f); DONE.append('%s.%s' % (cls, n))

DONE = []
_IDX = {}

def _index(info):
    t = info.getType()
    if t not in _IDX: _IDX[t] = C.CyGlobalContext().getInfoTypeForString(t)
    return _IDX[t]

def _plot(sym):   # (team, debug)
    return lambda s, team, debug=False: ask('plot', C.CyMap().plotNum(s.getX(), s.getY()), 0, sym, int(team), int(debug))

def _of(kind, sym):
    if kind == 'plot': return lambda s, *a: ask('plot', C.CyMap().plotNum(s.getX(), s.getY()), 0, sym, *[int(x) for x in a])
    if kind in ('unit', 'city'): return lambda s, *a: ask(kind, s.getOwner(), s.getID(), sym, *[int(x) for x in a])
    return lambda s, *a: ask(kind, _index(s), 0, sym, *[int(x) for x in a])

class _Tag:
    def __init__(self, p): self.p = p
    def getTag(self): return ask('object', self.p, 0, '?getTag@CvAssetInfoBase@@QBEPBDXZ')

def _unit_art(s, i, era):
    p = _of('unit', '?getArtInfo@CvUnit@@QBEPBVCvArtInfoUnit@@HW4EraTypes@@@Z')(s, i, era)
    if p: return _Tag(p)
    return None

class _Action:
    """An action with its number: what it does isn't published."""
    def __init__(self, info, i): self.info = info; self.i = i
    def __getattr__(self, n):
        if n[:2] == '__': raise AttributeError(n)
        return getattr(self.info, n)
for _n, _ret in (('MissionData', 'QBEHXZ'), ('MissionType', 'QBEHXZ'), ('CommandType', 'QBEHXZ'), ('CommandData', 'QBEHXZ'),
                 ('ControlType', 'QBEHXZ'), ('AutomateType', 'QBEHXZ'), ('InterfaceModeType', 'QBEHXZ')):
    setattr(_Action, 'get' + _n, lambda s, sym='?get%s@CvActionInfo@@%s' % (_n, _ret): ask('action', s.i, 0, sym))
_Action.isVisible = lambda s: bool(ask('action', s.i, 0, '?isVisible@CvActionInfo@@QBE_NXZ'))

def install():
    _fill('CyPlot',
        getRevealedImprovementType=_of('plot', '?getRevealedImprovementType@CvPlot@@QBE?AW4ImprovementTypes@@W4TeamTypes@@_N@Z'),
        getRevealedRouteType=_of('plot', '?getRevealedRouteType@CvPlot@@QBE?AW4RouteTypes@@W4TeamTypes@@_N@Z'),
        isBeingWorked=_of('plot', '?isBeingWorked@CvPlot@@QBE_NXZ'),
        isIrrigated=_of('plot', '?isIrrigated@CvPlot@@QBE_NXZ'),
        calculateYield=_of('plot', '?calculateYield@CvPlot@@QBEHW4YieldTypes@@_N@Z'),
        isFighting=lambda s: 0)
    _fill('CyUnit',
        maxHitPoints=lambda s: s.getMaxHP(),
        isFighting=lambda s: s.isInBattle(),
        isAlive=lambda s: not s.isDead(),
        getBuildType=_of('unit', '?getBuildType@CvUnit@@QBE?AW4BuildTypes@@XZ'),
        getArtInfo=_unit_art)
    _fill('CyCity',
        getNumBuilding=lambda s, b: int(s.hasBuilding(b)),
        getProduction=lambda s: s.getProductionProgress(),
        isWorkingPlotByIndex=_of('city', '?isWorkingPlot@CvCity@@QBE_NH@Z'))
    _fill('CvUnitInfo',
        getGroupSize=_of('unitinfo', '?getGroupSize@CvUnitInfo@@QBEHXZ'),
        getGroupDefinitions=_of('unitinfo', '?getGroupDefinitions@CvUnitInfo@@QBEHXZ'),
        getUnitGroupRequired=_of('unitinfo', '?getUnitGroupRequired@CvUnitInfo@@QBEHH@Z'))
    _fill('CvBuildInfo', getEntityEvent=_of('buildinfo', '?getEntityEvent@CvBuildInfo@@QBEHXZ'))
    _fill('CvBuildingInfo', isAreaBorderObstacle=lambda s: False)
    for n in ('CyPlot', 'CyUnit', 'CyCity', 'CyPlayer', 'CyTeam', 'CyGame', 'CyMap', 'CyArea', 'CySelectionGroup'):
        _fill(n, isNone=lambda s: False)
    G = C.CyGlobalContext
    if hasattr(G, 'getPlayerOptionsInfo'):
        _fill('CyGlobalContext', getPlayerOptionsInfoByIndex=lambda s, i: s.getPlayerOptionsInfo(C.PlayerOptionTypes(i)))
    _fill('CyGlobalContext', getNumPlayerOptionInfos=lambda s: int(C.PlayerOptionTypes.NUM_PLAYEROPTION_TYPES))
    if hasattr(G, 'getMAX_PC_PLAYERS'):
        _fill('CyGlobalContext', getMAX_CIV_PLAYERS=lambda s: s.getMAX_PC_PLAYERS())
    if hasattr(C, 'CvActionInfo') and not hasattr(C.CvActionInfo, 'getMissionData'):
        inner = G.getActionInfo
        G.getActionInfo = lambda s, i: _Action(inner(s, i), i)
        DONE.append('CvActionInfo')
    return DONE

def renew(C):
    """Scripts keep what they were given: "CyIF = CyInterface()" at the top of a module, or
    the class itself from an import with a star. Put today's objects where a stand-in from an
    earlier step (map generation) is still held."""
    import sys
    names = {'_Iface': 'CyInterface'}
    n = 0
    for m in sys.modules.values():
        d = getattr(m, '__dict__', None)
        if d is None or m is C or getattr(m, '__name__', '')[:4] in ('cv4_', 'ui_b'): continue
        for k, v in d.items():
            try: c = getattr(v, '__class__', None)      # wx has an object that raises here
            except: continue
            if type(v).__name__ in ('classobj', '_DummyMeta'): c, made = v, 0
            else: made = 1
            if getattr(c, '__module__', '') != 'cv4_mapenv' and not getattr(c, 'STAND_IN', 0): continue
            now = getattr(C, names.get(c.__name__, c.__name__), None)
            if now is None or now is c: continue
            try:
                if made: d[k] = now()
                else: d[k] = now
                n += 1
            except: pass
    return n
