# cv4_scenario.py - scenarios (.CivBeyondSwordWBSave files) for the main menu and
# the start of a game. The file itself is read and applied by the mod's own
# CvWBDesc.py, as in the original.
#
# Python 2.4 ONLY.
import os, sys

EXT = '.civbeyondswordwbsave'
DESC = [None]

def _log(s):
    try:
        import _cv4host
        _cv4host.host_log("scenario: " + s)
    except: pass

def _text(key):
    if key[:4] != 'TXT_': return key
    try:
        import _cv4host
        t = _cv4host.get_text(key)
        if t and t[:4] != 'TXT_': return t
    except: pass
    return ''

def _files():
    import Cv4Env
    dirs = [Cv4Env.mod_root + '/Assets/XML/Scenarios'] + list(Cv4Env.map_dirs)
    if getattr(Cv4Env, 'wb_dir', ''): dirs.append(Cv4Env.wb_dir)
    seen = {}; out = []
    for d in dirs:
        try: names = os.listdir(d)
        except: continue
        names.sort()
        for n in names:
            if n.lower().endswith(EXT) and not seen.has_key(n.lower()):
                seen[n.lower()] = 1; out.append(d.replace('\\', '/') + '/' + n)
    return out

def _head(path):
    """What the menu shows of one file: (description, mod, [(slot, civ, leader)])."""
    f = open(path); desc = ''; mod = ''; players = []; p = None; n = -1
    try:
        while 1:
            l = f.readline()
            if not l or l.startswith('BeginMap'): break
            l = l.strip()
            if l == 'BeginPlayer': n += 1; p = {}
            elif l == 'EndPlayer':
                if p is not None: players.append((n, p))
                p = None
            elif '=' in l:
                k, v = l.split('=', 1); k = k.strip(); v = v.strip()
                if p is not None:
                    if not p.has_key(k): p[k] = v
                elif k == 'Description': desc = v
                elif k == 'ModPath': mod = v
    finally: f.close()
    return desc, mod, players

def listing():
    """Rows for the menu: path, name, description, 'slot;Civ (Leader)|...'."""
    import Cv4Env
    from CvPythonExtensions import CyGlobalContext
    gc = CyGlobalContext()
    civs = {}; leaders = {}
    for i in range(gc.getNumCivilizationInfos()):
        x = gc.getCivilizationInfo(i); civs[x.getType()] = x.getShortDescription(0)
    for i in range(gc.getNumLeaderHeadInfos()):
        x = gc.getLeaderHeadInfo(i); leaders[x.getType()] = x.getDescription()
    here = Cv4Env.mod_root.replace('\\', '/').rstrip('/').split('/')[-1].lower()
    out = []
    for path in _files():
        try:
            desc, mod, players = _head(path)
            m = mod.replace('\\', '/').rstrip('/').split('/')[-1].lower()
            if m and m != here: continue
            who = []
            for n, p in players:
                c = p.get('CivType', 'NONE')
                if not civs.has_key(c) or p.get('PlayableCiv', '1') == '0': continue
                name = _text(p.get('CivShortDesc', '')) or civs[c]
                lead = _text(p.get('LeaderName', '')) or leaders.get(p.get('LeaderType', ''), '')
                if lead: name = u'%s (%s)' % (_u(name), _u(lead))
                who.append(u'%d;%s' % (n, _u(name).replace(u';', u',').replace(u'|', u'/')))
            # Only a map: every player chooses.
            if not who and (not players or _open([p.get('CivType', 'NONE') for n, p in players])):
                who = [u'%d;%s' % (ANY - 1, _u(_text('TXT_KEY_MAIN_MENU_RANDOM') or 'Random'))]
                for i in range(gc.getNumCivilizationInfos()):
                    x = gc.getCivilizationInfo(i)
                    if x.isPlayable(): who.append(u'%d;%s' % (ANY + i, _u(x.getShortDescription(0)).replace(u';', u',').replace(u'|', u'/')))
            if who: out.append((path, path.split('/')[-1][:-len(EXT)], _text(desc), u'|'.join(who)))
        except: _log("%s: %s" % (path, sys.exc_info()[1]))
    return out

def _u(s):
    if isinstance(s, unicode): return s
    return unicode(str(s), 'latin-1')

# "Slot" numbers from here on: the first player, with this civilization (one
# less: a random one).
ANY = 1000

def _open(types):
    return len(types) > 0 and [t for t in types if t not in ('', 'NONE')] == []

def _new_game(human, handicap, out):
    """A file with a name but no map ("Random=1") only stands for the mod's own
    rules: an ordinary new game. A mod that allows only its own maps gets the
    first of those."""
    import cv4_setup_query
    script = ''; civ = -1
    if human >= ANY - 1: civ = human - ANY; human = 0
    maps = cv4_setup_query._enumerate_map_scripts()
    if maps and 'continents' not in [x.lower().replace('erebus', '') for x in maps]: script = maps[0]
    o = [('scenario', ''), ('script', script), ('humanslot', human), ('handicap', handicap)]
    if civ >= 0: o.append(('civ%d' % human, civ))
    f = open(out, 'wb'); f.write('\t'.join(['%s=%s' % x for x in o])); f.close()

def prepare(path, human, handicap, out):
    """Read the file and write the game's set-up, as cv4_gamesetup.h reads it."""
    f = open(path); text = f.read(); f.close()
    if 'BeginPlot' not in text: return _new_game(human, handicap, out)
    import CvWBDesc, CvUtil
    from CvPythonExtensions import CyGlobalContext
    gc = CyGlobalContext()
    d = DESC[0] = CvWBDesc.CvWBDesc()
    if d.read(str(path)) != 0: raise ValueError("the file can't be read")
    if not d.plotDesc: raise ValueError("the file holds no map")
    find = CvUtil.findInfoTypeNum
    chosen = -1
    if human >= ANY - 1: chosen = human - ANY; human = 0
    g = d.gameDesc; m = d.mapDesc
    o = [('scenario', path), ('script', path.replace('\\', '/').split('/')[-1]), ('humanslot', human), ('handicap', handicap)]
    for k, get, n, v in (('worldsize', gc.getWorldInfo, gc.getNumWorldInfos(), m.worldSize),
                         ('climate', gc.getClimateInfo, gc.getNumClimateInfos(), m.climate),
                         ('sealevel', gc.getSeaLevelInfo, gc.getNumSeaLevelInfos(), m.seaLevel),
                         ('era', gc.getEraInfo, gc.getNumEraInfos(), g.eraType),
                         ('gamespeed', gc.getGameSpeedInfo, gc.getNumGameSpeedInfos(), g.speedType),
                         ('calendar', gc.getCalendarInfo, gc.getNumCalendarInfos(), g.calendarType)):
        i = find(get, n, v)
        if i >= 0: o.append((k, i))
    on = {}
    for t in g.options: on[find(gc.getGameOptionInfo, gc.getNumGameOptionInfos(), t)] = 1
    for i in range(gc.getNumGameOptionInfos()): o.append(('opt%d' % i, on.get(i, 0)))
    on = {}
    for t in g.victories: on[find(gc.getVictoryInfo, gc.getNumVictoryInfos(), t)] = 1
    for i in range(gc.getNumVictoryInfos()): o.append(('vic%d' % i, on.get(i, 0)))
    for t in g.forceControls:
        i = find(gc.getForceControlInfo, gc.getNumForceControlInfos(), t)
        if i >= 0: o.append(('force%d' % i, 1))
    o += [('gameturn', g.gameTurn), ('maxturns', g.maxTurns), ('cityelim', g.maxCityElimination),
          ('points', g.numAdvancedStartPoints), ('targetscore', g.targetScore)]
    last = -1; order = range(len(d.playersDesc))
    if _open([p.civType for p in d.playersDesc]):
        # The number of players that the map's size is meant for.
        n = 7
        w = find(gc.getWorldInfo, gc.getNumWorldInfos(), m.worldSize)
        if w >= 0: n = gc.getWorldInfo(w).getDefaultPlayers()
        last = max(2, min(n, gc.getMAX_CIV_PLAYERS(), len(d.playersDesc))) - 1
        o.append(('civ0', chosen)); order = []
    for i in order:
        p = d.playersDesc[i]
        civ = find(gc.getCivilizationInfo, gc.getNumCivilizationInfos(), p.civType)
        if civ < 0: o.append(('closed%d' % i, 1)); continue
        last = i
        o += [('civ%d' % i, civ), ('leader%d' % i, find(gc.getLeaderHeadInfo, gc.getNumLeaderHeadInfos(), p.leaderType)),
              ('color%d' % i, find(gc.getPlayerColorInfo, gc.getNumPlayerColorInfos(), p.color)),
              ('playable%d' % i, p.isPlayableCiv), ('minor%d' % i, p.isMinorNationCiv), ('white%d' % i, p.isWhiteFlag)]
        if p.team >= 0: o.append(('team%d' % i, p.team))
        if i != human: o.append(('hcap%d' % i, find(gc.getHandicapInfo, gc.getNumHandicapInfos(), p.handicap)))
        a = gc.getTypesEnum(p.artStyle)
        if a >= 0: o.append(('art%d' % i, a))
        for k, v in (('desc', p.szCivDesc), ('short', p.szCivShortDesc), ('lname', p.szLeaderName),
                     ('adj', p.szCivAdjective), ('decal', p.szFlagDecal)):
            if v: o.append(('%s%d' % (k, i), v))
    if last < 0: raise ValueError("none of its civilizations are in this mod")
    o.append(('players', last + 1))
    f = open(out, 'wb')
    f.write('\t'.join([k + '=' + _u(v).replace(u'\t', u' ').encode('utf-8') for k, v in o]))
    f.close()

def make_map():
    if DESC[0].applyMap() != 0: raise ValueError("the map can't be made")

def place_items():
    """Cities, units, techs and treaties."""
    from CvPythonExtensions import CyGlobalContext
    d = DESC[0]; gc = CyGlobalContext()
    # Empty slots: the script would look for a starting place for them too.
    for i in range(min(gc.getMAX_CIV_PLAYERS(), len(d.playersDesc))):
        if gc.getPlayer(i).getCivilizationType() < 0: d.playersDesc[i].bRandomStartLocation = "false"
    d.getAssignedStartingPlots()
    if d.applyInitialItems() != 0: raise ValueError("cities and units can't be placed")
    for i in range(gc.getMAX_PLAYERS()):
        p = gc.getPlayer(i)
        if p.isAlive():
            try: p.AI_updateFoundValues(False)
            except: pass
    DESC[0] = None
