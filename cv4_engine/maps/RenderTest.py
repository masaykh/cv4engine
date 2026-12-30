#
#   RenderTest.py - a map that shows everything once, to check how it is drawn.
#
#   A map script of the engine, not of a mod: it reads what the mod that runs
#   defines and lays it all out, so it works with any mod. The map is exactly as
#   large as that needs.
#
#     - every terrain as a block of 3 x 3 plots: flat, and for land also as hills;
#       one block of peaks
#     - every feature once, every resource once
#     - every improvement once, every route as a short line
#     - every plot effect once (mods that have them)
#     - every unit once, each on a plot of its own (ships on water), for the
#       person who plays
#     - a city for every civilization, with every building that civilization
#       can have; every wonder of the world stands in exactly one of them. The
#       cities belong to players of their own, never to the person who plays.
#
#   What is ground is made while the map is generated. Units, cities, buildings,
#   improvements, routes and plot effects need a running game: afterStart()
#   places them. The engine calls it once a new game on this map has begun. In
#   the original game, call it from the Python console:
#       import RenderTest; RenderTest.afterStart()
#
#   where('UNIT_WARRIOR') tells the plot of a thing, summary() what was placed
#   and what could not be.
#
from CvPythonExtensions import *

gc = CyGlobalContext()

PLAN = [None]
DONE = [False]
REPORT = {}


def getDescription():
    return "Render test: every terrain, feature, resource, improvement, unit, building and effect once"

def isAdvancedMap():     return 0
def isClimateMap():      return 0
def isSeaLevelMap():     return 0
def getWrapX():          return False
def getWrapY():          return False
def getTopLatitude():    return 30
def getBottomLatitude(): return 30
def isBonusIgnoreLatitude(): return True


# ---- the plan ----------------------------------------------------------------
class Plan:
    """Where everything goes. Sections follow each other from south to north,
    each filled in rows of cells from west to east."""
    def __init__(self):
        self.items = []          # (kind, type number, x, y, extra)
        self.water = {}          # (x, y) -> 1
        self.hills = {}
        self.peaks = {}
        self.terrain = {}        # (x, y) -> terrain number
        self.w = 0; self.h = 0
        self.sections = []       # (name, first row, last row)

    def at(self, kind, i):
        for k, t, x, y, e in self.items:
            if k == kind and t == i: return (x, y)
        return None


def _types(count, info):
    return [(i, info(i)) for i in range(count)]

def _land_terrain():
    t = gc.getInfoTypeForString("TERRAIN_GRASS")
    if t >= 0: return t
    for i in range(gc.getNumTerrainInfos()):
        if not gc.getTerrainInfo(i).isWater(): return i
    return 0

def _water_terrain():
    t = gc.getInfoTypeForString("TERRAIN_COAST")
    if t >= 0: return t
    for i in range(gc.getNumTerrainInfos()):
        if gc.getTerrainInfo(i).isWater(): return i
    return 0

def _terrain_for(info):
    """A terrain the feature or resource may stand on, else the usual land."""
    for i in range(gc.getNumTerrainInfos()):
        try:
            if info.isTerrain(i): return i
        except: break
    return _land_terrain()

def _civs():
    out = []
    for i in range(gc.getNumCivilizationInfos()):
        c = gc.getCivilizationInfo(i)
        if c.isPlayable() or c.isAIPlayable(): out.append(i)
    return out

def _is_sea(u):
    try: return gc.getUnitInfo(u).getDomainType() == DomainTypes.DOMAIN_SEA
    except: return False

def _plot_effects():
    try: return gc.getNumPlotEffectInfos()
    except: return 0


def _cells():
    """The sections: (name, cell width, cell height, [(kind, number, water, extra)])."""
    land = _land_terrain(); sea = _water_terrain()
    s = []
    # Terrain: 3 x 3 of each, flat and hills; one of peaks.
    t = []
    for i in range(gc.getNumTerrainInfos()):
        info = gc.getTerrainInfo(i)
        if info.isGraphicalOnly(): continue
        t.append(('terrain', i, info.isWater(), 'flat'))
        if not info.isWater(): t.append(('terrain', i, 0, 'hills'))
    t.append(('terrain', land, 0, 'peak'))
    s.append(('TERRAIN', 4, 4, t))
    f = []
    for i in range(gc.getNumFeatureInfos()):
        tt = _terrain_for(gc.getFeatureInfo(i))
        f.append(('feature', i, gc.getTerrainInfo(tt).isWater(), tt))
    s.append(('FEATURES', 2, 2, f))
    b = []
    for i in range(gc.getNumBonusInfos()):
        tt = _terrain_for(gc.getBonusInfo(i))
        b.append(('bonus', i, gc.getTerrainInfo(tt).isWater(), tt))
    s.append(('RESOURCES', 2, 2, b))
    m = []
    for i in range(gc.getNumImprovementInfos()):
        info = gc.getImprovementInfo(i)
        if info.isGraphicalOnly(): continue
        w = 0
        try: w = info.isWater()
        except: pass
        m.append(('improvement', i, w, w and sea or land))
    s.append(('IMPROVEMENTS', 2, 2, m))
    s.append(('ROUTES', 4, 2, [('route', i, 0, land) for i in range(gc.getNumRouteInfos())]))
    s.append(('PLOT EFFECTS', 2, 2, [('ploteffect', i, 0, land) for i in range(_plot_effects())]))
    units = range(gc.getNumUnitInfos())
    s.append(('UNITS', 2, 2, [('unit', i, 0, land) for i in units if not _is_sea(i)]))
    s.append(('SHIPS', 2, 2, [('unit', i, 1, sea) for i in units if _is_sea(i)]))
    s.append(('CITIES', 5, 5, [('city', i, 0, land) for i in _civs()]))
    return s


def plan():
    if PLAN[0] is not None: return PLAN[0]
    p = Plan()
    sections = _cells()
    area = 0
    for name, cw, ch, cells in sections: area += len(cells) * cw * ch
    # About square, a little wider than high; the grid counts in fours.
    w = 40
    while w * w < area * 1.25: w += 4
    START = 4                     # rows at the south for the players' first units
    y = START
    land = _land_terrain(); sea = _water_terrain()
    for name, cw, ch, cells in sections:
        if not cells: continue
        first = y; x = 1
        for kind, number, water, extra in cells:
            if x + cw > w: x = 1; y += ch
            if kind == 'terrain':
                for dx in range(3):
                    for dy in range(3):
                        q = (x + dx, y + dy)
                        p.terrain[q] = number
                        if water: p.water[q] = 1
                        elif extra == 'hills': p.hills[q] = 1
                        elif extra == 'peak': p.peaks[q] = 1
                p.items.append((kind, number, x + 1, y + 1, extra))
            elif kind == 'city':
                p.items.append((kind, number, x + 2, y + 2, extra))
            elif kind == 'route':
                p.items.append((kind, number, x, y, extra))
            else:
                p.items.append((kind, number, x, y, extra))
                if kind in ('feature', 'bonus'): p.terrain[(x, y)] = extra
                if water:
                    # The whole cell is water, so that a ship or a fish lies in a pond.
                    for dx in range(cw):
                        for dy in range(ch):
                            p.water[(x + dx, y + dy)] = 1
                            p.terrain.setdefault((x + dx, y + dy), sea)
            x += cw
        y += ch + 1
        p.sections.append((name, first, y - 2))
    h = y + 1
    while h % 4: h += 1
    p.w = w; p.h = h
    PLAN[0] = p
    return p


def getGridSize(argsList):
    if argsList and argsList[0] == -1: return []
    p = plan()
    return (p.w // 4, p.h // 4)


# ---- the ground ----------------------------------------------------------------
def generatePlotTypes():
    p = plan()
    out = []
    for y in range(p.h):
        for x in range(p.w):
            q = (x, y)
            if p.water.has_key(q): out.append(PlotTypes.PLOT_OCEAN)
            elif p.peaks.has_key(q): out.append(PlotTypes.PLOT_PEAK)
            elif p.hills.has_key(q): out.append(PlotTypes.PLOT_HILLS)
            else: out.append(PlotTypes.PLOT_LAND)
    return out

def generateTerrainTypes():
    p = plan()
    land = _land_terrain(); sea = _water_terrain()
    out = []
    for y in range(p.h):
        for x in range(p.w):
            q = (x, y)
            if p.terrain.has_key(q): out.append(p.terrain[q])
            elif p.water.has_key(q): out.append(sea)
            else: out.append(land)
    return out

def addRivers():  return None
def addLakes():   return None
def addGoodies(): return None

def addFeatures():
    p = plan(); m = CyMap()
    for kind, number, x, y, extra in p.items:
        if kind == 'feature': m.plot(x, y).setFeatureType(number, 0)
    return None

def addBonuses():
    p = plan(); m = CyMap()
    for kind, number, x, y, extra in p.items:
        if kind == 'bonus': m.plot(x, y).setBonusType(number)
    return None

# Nothing is to be made better afterwards.
def normalizeAddRiver():          return None
def normalizeRemovePeaks():       return None
def normalizeAddLakes():          return None
def normalizeRemoveBadFeatures(): return None
def normalizeRemoveBadTerrain():  return None
def normalizeAddFoodBonuses():    return None
def normalizeAddGoodTerrain():    return None
def normalizeAddExtras():         return None

def assignStartingPlots():
    """Everyone begins in the empty rows at the south, side by side."""
    p = plan(); m = CyMap(); x = 1
    for i in range(gc.getMAX_CIV_PLAYERS()):
        player = gc.getPlayer(i)
        if not player.isAlive(): continue
        player.setStartingPlot(m.plot(x, 1), True)
        x += 2
        if x >= p.w - 1: x = 2
    return None


# ---- what needs a running game ---------------------------------------------------
def _note(kind, ok, name):
    r = REPORT.setdefault(kind, [0, []])
    if ok: r[0] += 1
    else: r[1].append(name)

def _player_of(civ):
    """The player of a civilization, brought to life if there is none yet. Never the
    person who plays: a city of their own would ask them what to build, what to
    research and how to answer every event, in front of what is to be looked at.
    Their civilization gets a second player for its city."""
    me = CyGame().getActivePlayer()
    for i in range(gc.getMAX_CIV_PLAYERS()):
        p = gc.getPlayer(i)
        if i != me and p.isAlive() and p.getCivilizationType() == civ: return p
    info = gc.getCivilizationInfo(civ)
    leader = -1
    for l in range(gc.getNumLeaderHeadInfos()):
        if info.isLeaders(l): leader = l; break
    if leader < 0: return None
    for i in range(gc.getMAX_CIV_PLAYERS()):
        p = gc.getPlayer(i)
        if not p.isEverAlive():
            CyGame().addPlayer(i, leader, civ)
            return gc.getPlayer(i)
    return None

def _wonders():
    """World wonders by building class, each for one city: the n-th wonder for the n-th city."""
    out = []
    for bc in range(gc.getNumBuildingClassInfos()):
        try:
            if isWorldWonderClass(bc): out.append(bc)
        except: pass
    return out

def afterStart():
    """Units, cities, buildings, improvements, routes and plot effects. Once."""
    if DONE[0]: return
    DONE[0] = True
    p = plan(); m = CyMap(); game = CyGame()
    me = gc.getPlayer(game.getActivePlayer()); myTeam = me.getTeam()
    # Improvements, routes, plot effects.
    for kind, number, x, y, extra in p.items:
        try:
            if kind == 'improvement':
                m.plot(x, y).setImprovementType(number)
                _note(kind, m.plot(x, y).getImprovementType() == number, gc.getImprovementInfo(number).getType())
            elif kind == 'route':
                for dx in range(3): m.plot(x + dx, y).setRouteType(number)
                _note(kind, True, '')
            elif kind == 'ploteffect':
                m.plot(x, y).setPlotEffectType(number)
                _note(kind, True, '')
        except:
            _note(kind, False, '%s %d' % (kind, number))
    # Cities, each with what its civilization can build.
    cities = [it for it in p.items if it[0] == 'city']
    wonders = _wonders(); placed = {}
    n = 0
    for kind, civ, x, y, extra in cities:
        name = gc.getCivilizationInfo(civ).getType()
        try:
            owner = _player_of(civ)
            if owner is None: _note('city', False, name); n += 1; continue
            if owner.getTeam() != myTeam:
                # Known at once, without the greeting.
                try: gc.getTeam(myTeam).meet(owner.getTeam(), False)
                except: pass
            city = owner.initCity(x, y)
            if city is None or city.isNone(): _note('city', False, name); n += 1; continue
            _note('city', True, name)
            info = gc.getCivilizationInfo(civ)
            for bc in range(gc.getNumBuildingClassInfos()):
                b = info.getCivilizationBuildings(bc)
                if b < 0: continue
                if bc in wonders:
                    # A wonder of the world: in the city whose turn it is, and only there.
                    if placed.has_key(bc) or wonders.index(bc) % len(cities) != n: continue
                    placed[bc] = 1
                try:
                    city.setNumRealBuilding(b, 1)
                    _note('building', city.getNumRealBuilding(b) > 0, gc.getBuildingInfo(b).getType())
                except: _note('building', False, gc.getBuildingInfo(b).getType())
        except:
            _note('city', False, name)
        n += 1
    # A wonder whose turn fell on a civilization that cannot have it: in any city that can.
    for bc in wonders:
        if placed.has_key(bc): continue
        for i in range(gc.getMAX_CIV_PLAYERS()):
            owner = gc.getPlayer(i)
            if placed.has_key(bc) or not owner.isAlive(): continue
            b = gc.getCivilizationInfo(owner.getCivilizationType()).getCivilizationBuildings(bc)
            if b < 0: continue
            city, it = owner.firstCity(False)
            if city is None or city.isNone(): continue
            try: city.setNumRealBuilding(b, 1); placed[bc] = 1; _note('building', True, '')
            except: pass
    # Units: all the person's own.
    for kind, number, x, y, extra in p.items:
        if kind != 'unit': continue
        name = gc.getUnitInfo(number).getType()
        try:
            u = me.initUnit(number, x, y, UnitAITypes.NO_UNITAI, DirectionTypes.DIRECTION_SOUTH)
            _note('unit', u is not None and not u.isNone(), name)
        except: _note('unit', False, name)
    # Everything in sight.
    for i in range(m.numPlots()):
        plot = m.plotByIndex(i)
        try: plot.setRevealed(myTeam, True, False, -1)
        except: pass
        try: plot.changeVisibilityCount(myTeam, 1, InvisibleTypes.NO_INVISIBLE)
        except: pass


def cv4AfterStart():
    """The engine's call when a new game on this map has begun."""
    afterStart()


# ---- for the one who checks ---------------------------------------------------------
KINDS = (('TERRAIN_', 'terrain'), ('FEATURE_', 'feature'), ('BONUS_', 'bonus'), ('IMPROVEMENT_', 'improvement'),
         ('ROUTE_', 'route'), ('PLOT_EFFECT_', 'ploteffect'), ('UNIT_', 'unit'), ('CIVILIZATION_', 'city'))

def where(typeName):
    """(x, y) of a thing by its type name, None if it is not on the map. A building: its first city."""
    i = gc.getInfoTypeForString(typeName)
    if i < 0: return None
    for prefix, kind in KINDS:
        if typeName.startswith(prefix): return plan().at(kind, i)
    if typeName.startswith('BUILDING_'):
        for s in range(gc.getMAX_CIV_PLAYERS()):
            owner = gc.getPlayer(s)
            if not owner.isAlive(): continue
            city, it = owner.firstCity(False)
            if city is not None and not city.isNone() and city.getNumRealBuilding(i) > 0: return (city.getX(), city.getY())
    return None

def summary():
    """Lines: the size, the sections with their rows, what was placed and what was not."""
    p = plan()
    out = ['map %d x %d' % (p.w, p.h)]
    for name, a, b in p.sections: out.append('%-13s rows %d to %d' % (name, a, b))
    counts = {}
    for it in p.items: counts[it[0]] = counts.get(it[0], 0) + 1
    ks = counts.keys(); ks.sort()
    out.append('planned: ' + ', '.join(['%d %s' % (counts[k], k) for k in ks]))
    ks = REPORT.keys(); ks.sort()
    for k in ks:
        ok, bad = REPORT[k]
        out.append('%s: %d placed, %d not%s' % (k, ok, len(bad), bad and ': ' + ', '.join(bad[:12]) or ''))
    return out
