# cv4_setup_query.py — enumerate everything the engine's game-setup screen
# needs to offer, straight out of the mod's own loaded XML.
#
# Read through the Cy API rather than by re-parsing XML, because the DLL has
# already resolved layering, modular files and GameText for us: whatever
# CyGlobalContext reports IS what the game will use. That also means this
# file needs no knowledge of which mod is loaded — AoE's 7 world sizes and
# its extra handicaps enumerate exactly like vanilla BTS's.
#
# Output is the SETUP_DATA / MAPSCRIPT_INFO text documented in cv4_ipc.h.
# Written to a file that ModHost reads back and posts (same pattern as the
# unit snapshot); keeps the marshalling in one readable place.
#
# Python 2.4 ONLY.

import sys
import os


def _clean(s):
    """Field text must survive a tab-separated line."""
    if s is None:
        return ''
    try:
        if isinstance(s, unicode):
            s = s.encode('utf-8', 'replace')
        else:
            s = str(s)
    except Exception:
        return ''
    return s.replace('\t', ' ').replace('\r', ' ').replace('\n', ' ')


def _row(parts):
    return '\t'.join([_clean(p) for p in parts])


def _safe(fn, dflt=None):
    """Info getters occasionally raise on mod-specific rows (a bUnique
    specialist resolving to -1 is the classic). One bad row must not cost
    us the whole enumeration."""
    try:
        return fn()
    except Exception:
        return dflt


def _simple_section(out, kind, count_fn, get_fn, extra_fn=None):
    """Emit a K header plus one R row per info entry."""
    n = _safe(count_fn, 0) or 0
    out.append(_row(['K', kind, n]))
    for i in range(n):
        info = _safe(lambda: get_fn(i))
        if info is None:
            out.append(_row(['R', i, '', '']))
            continue
        typ = _safe(lambda: info.getType(), '') or ''
        desc = _safe(lambda: info.getDescription(), '') or typ
        parts = ['R', i, typ, desc]
        if extra_fn is not None:
            parts.extend(extra_fn(info, i))
        out.append(_row(parts))


def _map_dirs():
    """The directories ModHost registered, in content-layering order."""
    try:
        import Cv4Env
        dirs = list(getattr(Cv4Env, 'map_dirs', []))
    except Exception:
        dirs = []
    return [d for d in dirs if d and os.path.isdir(d)]


def _own_maps_only():
    """AllowPublicMaps = 0 in <mod>.ini: the mod offers its own maps only."""
    import Cv4Env
    try: lines = open(Cv4Env.mod_root + '/' + _mod_name() + '.ini').read().splitlines()
    except IOError: return False
    for l in lines:
        kv = l.split('=')
        if len(kv) == 2 and kv[0].strip().lower() == 'allowpublicmaps': return kv[1].strip() == '0'
    return False


def _enumerate_map_scripts():
    """Bare filename stems only. Importing 12 scripts to read their
    descriptions would cost seconds and risk one bad script taking the
    whole list down — retail likewise only reads a script's details when
    you actually select it, which is what dump_mapscript() below does."""
    seen = {}
    order = []
    import Cv4Env
    own = Cv4Env.mod_root.replace('\\', '/').rstrip('/').lower() + '/'
    limit = _own_maps_only()
    # The engine's own map scripts (RenderTest) are offered with every mod.
    engine = [os.path.normpath(Cv4Env.host_dir + x).lower() for x in ('/maps', '/../cv4_engine/maps')]
    for d in _map_dirs():
        # A mod without any map of its own still gets the public ones.
        if limit and order and not d.replace('\\', '/').lower().startswith(own) and os.path.normpath(d).lower() not in engine: continue
        try:
            names = os.listdir(d)
        except Exception:
            continue
        names.sort()
        for fn in names:
            low = fn.lower()
            if not low.endswith('.py'):
                continue
            stem = fn[:-3]
            key = stem.lower()
            # Content layering: the first directory to define a stem wins,
            # exactly as with XML — a mod's PrivateMaps override shadows a
            # same-named BTS PublicMaps script.
            if key in seen:
                continue
            seen[key] = d
            order.append(stem)
    return order


def _list_section(out, kind, fn):
    rows = _safe(fn, []) or []
    out.append(_row(['K', kind, len(rows)]))
    for i in range(len(rows)):
        out.append(_row(['R', i] + list(rows[i])))


def _scenarios():
    import cv4_scenario
    return cv4_scenario.listing()


def _mod_name():
    import Cv4Env
    return Cv4Env.mod_root.replace('\\', '/').rstrip('/').split('/')[-1]


def menu_items(full=False):
    """The mod's own menu entries: (id, label), or all fields with `full`."""
    import Cv4Env
    lines = None
    import cv4_layers
    for p in (Cv4Env.mod_root + '/Cv4MenuItems.txt',
              cv4_layers.folder() + '/menu_items.txt',              # our folder for this mod
              Cv4Env.host_dir + '/menu_items/' + _mod_name() + '.txt'):    # where it was before
        if os.path.isfile(p):
            f = open(p)
            lines = f.read().splitlines()
            f.close()
            break
    out = []
    for l in lines or []:
        p = [x.strip() for x in l.split('\t')]
        if len(p) < 4 or l[:1] == '#':
            continue
        if p[1][:4] == 'TXT_':
            import _cv4host
            p[1] = _cv4host.get_text(p[1])
        if full:
            out.append(p)
        else:
            out.append((p[0], p[1]))
    return out


def _host_info():
    import time, Cv4Env
    out = []
    dll = getattr(Cv4Env, 'dll', '')
    if dll:
        t = os.stat(dll)
        out.append(('Game rules', '%s, %d KB, %s' % (dll.replace('/', '\\').split('\\')[-1], t.st_size // 1024,
                    time.strftime('%Y-%m-%d', time.localtime(t.st_mtime)))))
        if '/mods/' in Cv4Env.mod_root.replace('\\', '/').lower() and not dll.replace('\\', '/').lower().startswith(Cv4Env.mod_root.replace('\\', '/').lower()):
            out.append(('', "The mod has no rules of its own and uses the expansion's."))
    out.append(('Program', 'cv4_modhost, process %d' % os.getpid()))
    return out


def dump_setup(path):
    """Write the full SETUP_DATA payload."""
    from CvPythonExtensions import CyGlobalContext
    gc = CyGlobalContext()
    out = []

    def civ_extra(info, i):
        playable = _safe(lambda: info.isPlayable(), False)
        ai = _safe(lambda: info.isAIPlayable(), False)
        # Which leaders may lead this civ. Civ4 stores it as a per-civ
        # boolean over all leaders, so we invert it into a list the setup
        # screen can use directly to filter its leader dropdown.
        leaders = []
        nlead = _safe(lambda: gc.getNumLeaderHeadInfos(), 0) or 0
        for li in range(nlead):
            if _safe(lambda: info.isLeaders(li), False):
                leaders.append(str(li))
        style = _safe(lambda: info.getArtStyleType(), '') or ''
        short = _safe(lambda: info.getShortDescription(0), '') or ''
        return [playable and 1 or 0, ai and 1 or 0,
                ','.join(leaders), style, short]

    # The traits' short names, as the original's Custom Game shows them behind a
    # leader: "Phi/Spi". None: "" (the mod's "Random Good Leader []").
    ntraits = _safe(lambda: gc.getNumTraitInfos(), 0) or 0
    short = {}
    def trait_short(t):
        if not short.has_key(t):
            info = gc.getTraitInfo(t)
            s = _safe(lambda: info.getShortDescription(), None)
            if isinstance(s, basestring) and s[:4] == 'TXT_':      # some rules hand out the key
                from CvPythonExtensions import CyTranslator
                key = s
                s = _safe(lambda: CyTranslator().getText(key, ()), None)
                if not s or s[:4] == 'TXT_': s = None
            if not isinstance(s, basestring) or not s:
                s = _safe(lambda: info.getDescription(), '') or ''
            short[t] = s
        return short[t]
    def leader_extra(info, i):
        names = []
        for t in range(ntraits):
            if _safe(lambda: info.hasTrait(t), False):
                s = _safe(lambda: trait_short(t), '')
                if s: names.append(_clean(s))
        return ['/'.join(names)]

    def world_extra(info, i):
        return [_safe(lambda: info.getGridWidth(), 0) or 0,
                _safe(lambda: info.getGridHeight(), 0) or 0,
                _safe(lambda: info.getDefaultPlayers(), 0) or 0]

    def option_extra(info, i):
        return [_safe(lambda: info.getDefault(), False) and 1 or 0,
                _safe(lambda: info.getVisible(), True) and 1 or 0]

    _simple_section(out, 'CIV',       gc.getNumCivilizationInfos, gc.getCivilizationInfo, civ_extra)
    _simple_section(out, 'LEADER',    gc.getNumLeaderHeadInfos,   gc.getLeaderHeadInfo, leader_extra)
    _simple_section(out, 'HANDICAP',  gc.getNumHandicapInfos,     gc.getHandicapInfo)
    _simple_section(out, 'WORLDSIZE', gc.getNumWorldInfos,        gc.getWorldInfo, world_extra)
    _simple_section(out, 'CLIMATE',   gc.getNumClimateInfos,      gc.getClimateInfo)
    _simple_section(out, 'SEALEVEL',  gc.getNumSeaLevelInfos,     gc.getSeaLevelInfo)
    _simple_section(out, 'ERA',       gc.getNumEraInfos,          gc.getEraInfo)
    _simple_section(out, 'GAMESPEED', gc.getNumGameSpeedInfos,    gc.getGameSpeedInfo)
    if hasattr(gc, 'getNumTurnTimerInfos'):         # Caveman2Cosmos does not tell scripts
        _simple_section(out, 'TURNTIMER', gc.getNumTurnTimerInfos, gc.getTurnTimerInfo)
    if hasattr(gc, 'getNumCalendarInfos'):
        _simple_section(out, 'CALENDAR',  gc.getNumCalendarInfos,  gc.getCalendarInfo)
    _simple_section(out, 'OPTION',    gc.getNumGameOptionInfos,   gc.getGameOptionInfo, option_extra)
    _simple_section(out, 'VICTORY',   gc.getNumVictoryInfos,      gc.getVictoryInfo)

    # The rules' own numbering of what is drawn: with modules switched off or merged, the
    # order in the XML files says something else.
    for kind, name in (('TERRAINTYPE', 'Terrain'), ('FEATURETYPE', 'Feature'), ('BONUSTYPE', 'Bonus'),
                       ('IMPROVEMENTTYPE', 'Improvement'), ('ROUTETYPE', 'Route'), ('UNITTYPE', 'Unit')):
        n = _safe(getattr(gc, 'getNum%sInfos' % name), 0) or 0
        get = getattr(gc, 'get%sInfo' % name)
        out.append(_row(['K', kind, n]))
        for i in range(n): out.append(_row(['R', i, _safe(lambda: get(i).getType(), '') or '', '']))

    scripts = _enumerate_map_scripts()
    out.append(_row(['K', 'MAPSCRIPT', len(scripts)]))
    for i in range(len(scripts)):
        out.append(_row(['R', i, scripts[i], scripts[i]]))

    # What the menu's Settings, Play Scenario and Mods pages show.
    def player_option_extra(info, i):
        import cv4_options
        return [_safe(lambda: info.getDefault(), False) and 1 or 0,
                _safe(lambda: info.getHelp(), '') or '',
                info.getType()[13:] in cv4_options.IDLE and 1 or 0]
    # As in CvOptionsScreen.py: three spare ones show only when the mod uses them.
    rows = []
    for i in range(gc.getNumPlayerOptionInfos()):
        info = gc.getPlayerOptionsInfoByIndex(i)
        t = info.getType()
        if t[:20] == 'PLAYEROPTION_MODDER_' and not gc.getDefineINT('USE_MODDERS_PLAYEROPTION_' + t[20:]):
            continue
        rows.append([t, info.getDescription()] + player_option_extra(info, i))
    _list_section(out, 'PLAYEROPTION', lambda: rows)
    _list_section(out, 'SCENARIO', _scenarios)
    _list_section(out, 'MENUITEM', menu_items)
    _list_section(out, 'HOSTINFO', _host_info)

    # How many can play, for the host alone (it takes this line out again).
    n = _safe(lambda: gc.getMAX_PC_PLAYERS(), 0) or _safe(lambda: gc.getMAX_CIV_PLAYERS(), 0) or 0
    f = open(path, 'wb')
    f.write('\n'.join(out))
    f.write('\n@civs\t%d\n' % n)
    f.close()
    return len(out)


def dump_mapscript(stem, path):
    """Import one map script and write its MAPSCRIPT_INFO payload.

    This is where a script's user-defined map options come from. They only
    exist in Python — getNumCustomMapOptions / getCustomMapOptionName /
    getNumCustomMapOptionValues / getCustomMapOptionDescAt — which is why
    the setup screen has to ask for them per script instead of getting
    everything up front."""
    out = []
    try:
        mod = __import__(stem)
    except Exception:
        ei = sys.exc_info()
        # Include the traceback tail: a boost.python "unidentifiable C++
        # exception" carries no information on its own, and the interesting
        # part is which Cy call raised it (MapScriptTools, for instance,
        # calls getModInfo() at module scope, which touches CyMap/CyGame).
        detail = '%s: %s' % (ei[0].__name__, str(ei[1])[:160])
        try:
            import traceback
            frames = traceback.extract_tb(ei[2])
            tail = []
            for fr in frames[-4:]:
                fn = fr[0].replace(chr(92), '/').split('/')[-1]
                tail.append('%s:%d %s' % (fn, fr[1], (fr[3] or '').strip()[:60]))
            if tail:
                detail += ' | ' + ' <- '.join(tail)
        except Exception:
            pass
        out.append(_row(['E', stem, detail[:600]]))
        f = open(path, 'wb')
        f.write('\n'.join(out) + '\n')
        f.close()
        return False

    def call(name, args=None, dflt=None):
        fn = getattr(mod, name, None)
        if fn is None:
            return dflt
        try:
            if args is None:
                return fn()
            return fn(args)
        except Exception:
            return dflt

    desc = call('getDescription', None, '') or stem
    # A script's getDescription usually returns a TXT_KEY; resolve it so the
    # setup screen shows the same words the real game does.
    if desc.startswith('TXT_KEY'):
        try:
            from CvPythonExtensions import CyTranslator
            desc = CyTranslator().getText(desc, ())
        except Exception:
            pass
    wrapx = call('getWrapX', None, None)
    wrapy = call('getWrapY', None, None)
    nplayers = call('getNumPlayers', None, -1)

    def flag(v):
        if v is None:
            return -1
        return v and 1 or 0

    out.append(_row(['S', stem, desc, flag(wrapx), flag(wrapy),
                     nplayers is None and -1 or nplayers,
                     flag(call('isClimateMap', None, 1)),
                     flag(call('isSeaLevelMap', None, 1))]))

    nopt = call('getNumCustomMapOptions', None, 0) or 0
    nhidden = call('getNumHiddenCustomMapOptions', None, 0) or 0
    for i in range(nopt):
        name = call('getCustomMapOptionName', [i], '') or ('Option %d' % i)
        if name.startswith('TXT_KEY'):
            try:
                from CvPythonExtensions import CyTranslator
                name = CyTranslator().getText(name, ())
            except Exception:
                pass
        nvals = call('getNumCustomMapOptionValues', [i], 0) or 0
        dflt = call('getCustomMapOptionDefault', [i], 0) or 0
        # The trailing `hidden` options are ones the script wants driven
        # programmatically (usually randomised), not shown to the player.
        hidden = (i >= nopt - nhidden) and 1 or 0
        # The original adds a "Random" entry to an option unless the script says no.
        rnd = call('isRandomCustomMapOption', [i], 1)
        if rnd is None: rnd = 1
        out.append(_row(['O', i, name, nvals, dflt, hidden, rnd and 1 or 0]))
        for v in range(nvals):
            vdesc = call('getCustomMapOptionDescAt', [i, v], '') or str(v)
            if vdesc.startswith('TXT_KEY'):
                try:
                    from CvPythonExtensions import CyTranslator
                    vdesc = CyTranslator().getText(vdesc, ())
                except Exception:
                    pass
            out.append(_row(['V', i, v, vdesc]))

    f = open(path, 'wb')
    f.write('\n'.join(out))
    f.write('\n')
    f.close()
    return True
