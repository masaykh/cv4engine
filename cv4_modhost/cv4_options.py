# cv4_options.py - the options screen in a game, and the player's options file.
#
# The original's four tabs: Game, Graphics, Audio, Other. For Game the original's
# own CvOptionsScreen.drawGameOptionsTab() runs here: it decides which options
# there are, their texts and what a click calls. The EXE classes it needs
# (CyGTabCtrl, CyUserProfile) are below. The other tabs are filled here, with the
# rules' own texts: the graphics options the rules list, the six volumes with
# their "No Sound", the clock and alarm. What sets up retail's renderer or sound
# card (resolution, quality levels, speakers, voice, profiles) is not there.
# Other also has the two settings of this engine alone (mouse at the edge, quick
# moves' speed), with the texts of the main menu's Settings page.
# The window is a pop-up with a strip of tabs; what a tab holds stands in columns
# (the volumes as the original has them: six upright sliders side by side, each
# with its name above and its "No Sound" below), and Restore Defaults and Exit
# side by side at the bottom. It has the size the mod's script gives its window
# (CvOptionsScreen: setSize), the same on every tab.
import os, sys
import cv4_popup

FILE = [None]          # where the choices are kept
CHOSEN = {}            # option number -> 0/1, only what the player has set here
LOG = [None]
HELP = 100000          # widget number that marks our own help texts
# File name of each volume, the original's text for it: 0..STOPS-1.
VOLUMES = (('VOLUME_MASTER', 'TXT_KEY_OPTIONS_MASTERVOLUME'), ('VOLUME_MUSIC', 'TXT_KEY_OPTIONS_MUSICVOLUME'),
           ('VOLUME_EFFECTS', 'TXT_KEY_OPTIONS_EFFECTSVOLUME'), ('VOLUME_SPEECH', 'TXT_KEY_OPTIONS_SPEECHVOLUME'),
           ('VOLUME_AMBIENCE', 'TXT_KEY_OPTIONS_AMBIENCEVOLUME'), ('VOLUME_INTERFACE', 'TXT_KEY_OPTIONS_INTERFACEVOLUME'))
STOPS = 20
LEVEL = [16, 19, 19, 19, 19, 19]     # as cv4_engine/main.cpp
USUAL_LEVEL = tuple(LEVEL)
NO_MOVIES = [0]        # GRAPHICOPTION_NO_MOVIES, for the film screens
TAB = [0]              # the tab that shows: 0 Game, 1 Graphics, 2 Audio, 3 Other
SIZE = [800, 600]      # the window, as the original's script sets it (read in hook())
PUT = {}               # other lines of the file that were set here: name -> number
# The graphics options the engine acts on while a game runs (cv4_engine/main.cpp,
# applySettings); the other ones are grey, as in the main menu's Settings.
GRAPHICS = ('SINGLE_UNIT_GRAPHICS', 'HEALTH_BARS', 'NO_COMBAT_ZOOM', 'FROZEN_ANIMATIONS',
            'EFFECTS_DISABLED', 'NO_MOVIES')
# What is on while the file says nothing: as the engine and the main menu have it.
GRAPHICS_ON = ('HEALTH_BARS', 'CITY_DETAIL', 'HIRES_TERRAIN')
CALLBACKS = "CvOptionsScreenCallbackInterface"
# What nothing in this engine acts on yet.
IDLE = ('MINIMIZE_POP_UPS', 'SHOW_FRIENDLY_MOVES', 'SHOW_ENEMY_MOVES',
        'NUMPAD_HELP', 'NO_UNIT_CYCLING', 'RIGHT_CLICK_MENU')

def log(s):
    if LOG[0]: LOG[0]("options: " + s)

def _C():
    import CvPythonExtensions as C
    return C

def _count(): return int(_C().PlayerOptionTypes.NUM_PLAYEROPTION_TYPES)
def _me():
    C = _C()
    return C.CyGlobalContext().getPlayer(C.CyGame().getActivePlayer())
def _info(i): return _C().CyGlobalContext().getPlayerOptionsInfoByIndex(i)

# ---- the file ----------------------------------------------------------------
# One "PLAYEROPTION_X 0|1" per line: by name, as another mod may number them
# differently.
# The main menu's Settings page (cv4_engine/settings.cpp) keeps its lines there
# too: they are read into OTHER and left as they are.
OTHER = {}
def _mod():
    """The section of the mod that runs: its folder's name."""
    try:
        import Cv4Env
        return Cv4Env.mod_root.replace('\\', '/').rstrip('/').split('/')[-1]
    except: return ''

def _doc():
    """The settings file as it is now, {} when it is not there or cannot be read."""
    import cv4_settings
    try: return cv4_settings.load(FILE[0]) or {}
    except: log("settings file not understood: %s" % str(sys.exc_info()[1])); return None

def read():
    """What holds for this mod: "default" with the mod's own part on top."""
    import cv4_settings
    CHOSEN.clear(); OTHER.clear(); PUT.clear()
    doc = _doc()
    if not doc: return
    names = {}
    for i in range(_count()): names[_info(i).getType()] = i
    for k, v in cv4_settings.merged(doc, _mod()).items():
        v = str(v).strip()
        OTHER[k] = v
        if k in names: CHOSEN[names[k]] = int(v == '1')
        if k == 'GRAPHICOPTION_NO_MOVIES': NO_MOVIES[0] = int(v == '1')
        for i in range(6):
            if k == VOLUMES[i][0] and v.isdigit(): LEVEL[i] = min(STOPS - 1, int(v))

def write():
    try:
        ks = CHOSEN.keys(); ks.sort()
        mine = [(_info(i).getType(), CHOSEN[i]) for i in ks]
        mine.append(('GRAPHICOPTION_NO_MOVIES', NO_MOVIES[0]))
        for i in range(6): mine.append((VOLUMES[i][0], LEVEL[i]))
        ks = PUT.keys(); ks.sort()
        mine += [(k, PUT[k]) for k in ks if k != 'GRAPHICOPTION_NO_MOVIES']
        # The file as it is now (the engine writes it too), with ours put in: a
        # setting of the machine under "default", any other in this mod's part.
        import cv4_settings
        doc = _doc()
        if doc is None: return                 # a file we cannot read is not replaced
        mod = _mod()
        # What the file does not name and we hold at its usual value stays unnamed:
        # a mod's part says only what the player changed for it.
        usual = {'GRAPHICOPTION_NO_MOVIES': 0}
        for i in range(6): usual[VOLUMES[i][0]] = USUAL_LEVEL[i]
        now = cv4_settings.merged(doc, mod); before = cv4_settings.text_of(doc)
        for k, v in mine:
            if not now.has_key(k) and usual.get(k) == int(v): continue
            cv4_settings.put(doc, mod, k, int(v))
        if cv4_settings.text_of(doc) != before: cv4_settings.save(FILE[0], doc)
    except: log("not saved: %s" % str(sys.exc_info()[1]))

def send_volumes():
    v = list(LEVEL)
    for i in range(6):
        if OTHER.get(VOLUMES[i][0] + '_OFF', '0') == '1': v[i] = 0
    cv4_popup.U.sound("VOL %d %d %d %d %d %d" % tuple(v))

def set_volume(i, v):
    LEVEL[i] = max(0, min(STOPS - 1, int(v)))
    send_volumes(); write()

def put(key, v):
    """Another line of the file, e.g. CLOCK_ON: the engine and the main menu read it too."""
    PUT[key] = int(v); OTHER[key] = str(int(v))
    write()

def _graphic_count(): return int(_C().GraphicOptionTypes.NUM_GRAPHICOPTION_TYPES)
def _graphic_info(i): return _C().CyGlobalContext().getGraphicOptionsInfoByIndex(i)
def graphic_usual(i): return int(_graphic_info(int(i)).getType()[14:] in GRAPHICS_ON)
def _graphic_key(i):
    t = _graphic_info(int(i)).getType()
    if t == 'GRAPHICOPTION_FULLSCREEN': return 'VIDEO_FULLSCREEN'      # the main menu's name for it
    return t
def graphic(i):
    v = OTHER.get(_graphic_key(i))
    if v is None: return graphic_usual(i)
    return int(v == '1')
def set_graphic(i, on):
    t = _graphic_key(i); on = int(bool(on))
    if t == 'GRAPHICOPTION_NO_MOVIES': NO_MOVIES[0] = on
    put(t, on)
    cv4_popup.U.sound("SETTINGS")          # the engine reads the file again
    log("%s = %d" % (t, on))

def choose(i, on):
    i = int(i); on = int(bool(on))
    _me().setOption(i, on)
    CHOSEN[i] = on
    write()
    log("%s = %d" % (_info(i).getType(), on))

def started(loaded):
    """Retail gives the player's profile to every game. Here a save keeps its own
    options, except those that were set in this program."""
    read()
    send_volumes()
    me = _me()
    if not loaded:
        for i in range(_count()): me.setOption(i, bool(_info(i).getDefault()))
    for i in CHOSEN.keys(): me.setOption(i, CHOSEN[i])
    log("on at start: %s" % [_info(i).getType()[13:] for i in range(_count()) if me.isOption(i)])

# ---- EXE classes -------------------------------------------------------------
class CyUserProfile(object):
    def __getattr__(self, n):
        if n.startswith('__'): raise AttributeError(n)
        return lambda *a: 0
    def getPlayerOption(self, i): return _me().isOption(int(i))
    def getGraphicOption(self, i):
        try: return bool(graphic(i))
        except: return False
    def setGraphicOption(self, i, on): set_graphic(i, on)
    def isClockOn(self): return OTHER.get('CLOCK_ON', '0') == '1'
    def setClockOn(self, on): put('CLOCK_ON', bool(on))
    def set24Hours(self, on): put('CLOCK_24', bool(on))
    def is24Hours(self): return OTHER.get('CLOCK_24', '1') == '1'
    def getProfileName(self): return ""
    # What the buttons beside the small map are set to; the main interface asks when it redraws them.
    def _view(self, name):
        try:
            import cv4_hud_live
            return bool(cv4_hud_live.VIEW.get(name, False))
        except: return False
    def getGrid(self): return self._view('Grid')
    def getYields(self): return self._view('Yields')
    def getScores(self): return self._view('ScoresVisible')
    def getMap(self): return self._view('BareMap')
    def getResolution(self): return 0
    def getResolutionString(self, i):
        import CvPythonExtensions as C
        s = C.CyGInterfaceScreen("MainInterface", 0)
        return "%d x %d" % (s.getXResolution(), s.getYResolution())
    def getMusicPath(self): return ""
    def resetOptions(self, group):
        if int(group) != int(_C().TabGroupTypes.TABGROUP_GAME): return
        for i in range(_count()): choose(i, _info(i).getDefault())

def restore(name):
    """Restore Defaults on the tabs that are filled here."""
    if TAB[0] == 1:
        for i in range(_graphic_count()):
            if _graphic_info(i).getType()[14:] in GRAPHICS: set_graphic(i, graphic_usual(i))
    elif TAB[0] == 2:
        LEVEL[:] = [16, 19, 19, 19, 19, 19]
        for i in range(6): PUT[VOLUMES[i][0] + '_OFF'] = 0; OTHER[VOLUMES[i][0] + '_OFF'] = '0'
        send_volumes(); write()
    elif TAB[0] == 3:
        menu_settings()
        for k, v in (('CLOCK_ON', 0), ('CLOCK_24', 1), ('ALARM_ON', 0), ('ALARM_HOUR', 0), ('ALARM_MINUTE', 0),
                     ('MOUSE_SCROLLING', int(USUAL['MOUSE_SCROLLING'])), ('QUICK_MOVES_SPEED', int(USUAL['QUICK_MOVES_SPEED']))):
            PUT[k] = v; OTHER[k] = str(v)
        write()
        cv4_popup.U.sound("SETTINGS")
    t = cv4_popup.current()
    if isinstance(t, CyGTabCtrl): fill(t)

def graphic_clicked(arg): set_graphic(arg[1][arg[1].find('_') + 1:], arg[0])
def no_sound_clicked(arg):
    i = int(arg[1][arg[1].find('_') + 1:])
    put(VOLUMES[i][0] + '_OFF', bool(arg[0]))
    send_volumes()
    t = cv4_popup.current()                # its slider goes grey
    if isinstance(t, CyGTabCtrl):
        for q in t.parts:
            if q.kind == 'V' and q.id == i: q.on = int(not arg[0])
def other_clicked(arg):
    put(arg[1], bool(arg[0]))
    cv4_popup.U.sound("SETTINGS")          # the engine reads the file again

# The engine's own settings on the Other tab: key, text, choices (text, value).
# The texts and the usual values are the main menu's (cv4_engine/data/main_menu.xml);
# those below serve when that file is not found.
USUAL = {'MOUSE_SCROLLING': '0', 'QUICK_MOVES_SPEED': '3'}
MENU = [None]
def menu_settings():
    if MENU[0] is not None: return MENU[0]
    out = [['MOUSE_SCROLLING', u"Mouse at the Edge Scrolls in a Window", []],
           ['QUICK_MOVES_SPEED', u"Quick Moves Speed", [(u"2x as fast", '2'), (u"3x as fast", '3'), (u"5x as fast", '5'), (u"Jump there", '0')]]]
    try:
        import re, Cv4Env
        xml = None
        for d in ('/data/', '/../data/', '/../cv4_engine/data/'):
            try: xml = open(Cv4Env.host_dir + d + 'main_menu.xml').read(); break
            except IOError: pass
        if xml:
            for o in out:
                m = re.search('<(?:Check|Choice)[^>]*key="%s"[^>]*>' % o[0], xml)
                if not m: continue
                a = dict(re.findall('([a-z]+)="([^"]*)"', m.group(0)))
                if a.get('label'): o[1] = unicode(a['label'], 'utf-8', 'replace')
                if a.get('default'): USUAL[o[0]] = a['default']
                if a.get('values'):
                    o[2] = [(unicode(v.split('=')[0], 'utf-8', 'replace'), v.split('=')[1]) for v in a['values'].split('|') if '=' in v]
    except: log("main menu's texts not read: %s" % str(sys.exc_info()[1]))
    MENU[0] = out
    return out

class CyGTabCtrl(cv4_popup.CyPopup):
    """Check boxes and buttons from top to bottom, in the pop-up window."""
    def __init__(self, name="", *a):
        cv4_popup.CyPopup.__init__(self)
        self.by = {}; self.ok = False
    def __getattr__(self, n):
        if n.startswith('__') or not (n.startswith('attach') or n.startswith('set') or n == 'enable'
                                      or n == 'changeDropdownContents'):
            raise AttributeError(n)
        return lambda *a: None
    def _part(self, kind, name, t, module, func, on):
        p = cv4_popup.Part(kind, t, len(self.parts), on=int(bool(on)))
        p.just = 1
        if kind == 'b': p.just = 5             # as wide as its text, side by side with the next one
        p.call = (module, func, name); p.tip = u""
        self.parts.append(p); self.by[name] = p
        return p
    def attachCheckBox(self, parent, name, t, module, func, arg, on):
        p = self._part('c', name, t, module, func, on)
        p.box = str(parent)                    # the script's column
        try:
            if _info(int(name[name.find('_') + 1:])).getType()[13:] in IDLE: p.just = cv4_popup.GREY
        except ValueError: pass
    def attachButton(self, parent, name, t, module, func, arg):
        if 'b' not in [p.kind for p in self.parts]: self.addSeparator()
        self._part('b', name, t, module, func, 1)
    def setToolTip(self, name, t):
        p = self.by.get(name)
        if p: p.tip = cv4_popup.text(t); p.wt = HELP
    def setValue(self, name, v):
        p = self.by.get(name)
        if p and p.kind == 'c': p.on = int(bool(v))
    def getText(self, name): return ""
    def destroy(self):
        if self in cv4_popup.QUEUE: cv4_popup.QUEUE.remove(self)
    def answer(self, item):
        # A slider's answer: 1000 * (1 + value) + its number.
        value = item // 1000 - 1
        if item >= 1000: item = item % 1000
        if not 0 <= item < len(self.parts): return False
        p = self.parts[item]
        # What was typed: the alarm's hour and minute.
        for q in self.parts:
            if q.kind == 'e' and hasattr(q, 'key'):
                try: v = int(q.t)
                except ValueError: continue
                v = max(0, min(q.most, v))
                if OTHER.get(q.key, '0') != str(v): put(q.key, v)
        if p.kind == 'T':                      # another tab
            if p.id != TAB[0]: TAB[0] = p.id; fill(self)
            return False
        if p.kind == 'r':                      # one of a setting's choices
            for q in self.parts:
                if q.kind == 'r' and getattr(q, 'key', None) == p.key: q.on = int(q is p)
            put(p.key, int(p.value))
            cv4_popup.U.sound("SETTINGS")
            log("%s = %s" % (p.key, p.value))
            return False
        if p.kind in 'vV':
            if value >= 0: set_volume(p.id, value); p.w = LEVEL[p.id]
            return False
        if p.kind not in 'bc' or p.just == cv4_popup.GREY: return False
        module, func, name = p.call
        fn = getattr(__import__(module), func)
        if p.kind == 'c':
            p.on = 1 - p.on
            fn((bool(p.on), name))
        else:
            # The engine takes a window with a pressed button for closed: if it
            # stays, it has to come back under a new number.
            fn(name)
            self.serial = cv4_popup.next_serial()
        return self not in cv4_popup.QUEUE

def _text(key, otherwise=u""):
    t = _C().CyTranslator().getText(key, ())
    if not t or t[:4] == "TXT_": return otherwise
    return t

def fill(t):
    """The window's parts for the tab that shows: the strip of tabs, what the tab
    holds, the two buttons. Part 'T' is a tab; 'K' sets the parts that follow, up
    to the next 'K', in columns: just = columns + 100 * rows of a column
    (no rows: as many in each)."""
    import CvScreensInterface
    s = CvScreensInterface.optionsScreen
    del t.parts[:]; t.by.clear()
    t.setHeaderString(s.szTabControlName)
    names = (s.getGameOptionsTabName(), s.getGraphicOptionsTabName(), s.getAudioOptionsTabName(), s.getOtherOptionsTabName())
    for i in range(4): t.parts.append(cv4_popup.Part('T', names[i], i, 9, on=int(i == TAB[0])))
    t.parts.append(cv4_popup.Part('Z', w=SIZE[0], h=SIZE[1]))
    if TAB[0] == 0:
        s.drawGameOptionsTab()                 # with its own two buttons
        # The script names the box of each tick box: GameVBox1 is the left column, GameVBox2 the right one.
        ticks = [i for i in range(len(t.parts)) if t.parts[i].kind == 'c']
        boxes = []
        for i in ticks:
            b = getattr(t.parts[i], 'box', "")
            if b not in boxes: boxes.append(b)
        if ticks and len(boxes) > 1:
            first = len([i for i in ticks if getattr(t.parts[i], 'box', "") == boxes[0]])
            t.parts.insert(ticks[-1] + 1, cv4_popup.Part('K', just=1))
            t.parts.insert(ticks[0], cv4_popup.Part('K', just=len(boxes) + 100 * first))
    else:
        if TAB[0] == 1:
            t.parts.append(cv4_popup.Part('K', just=2))
            for i in range(_graphic_count()):
                info = _graphic_info(i)
                p = t._part('c', "GraphicOptionCheckbox_%d" % i, info.getDescription(), "cv4_options", "graphic_clicked", graphic(i))
                t.setToolTip("GraphicOptionCheckbox_%d" % i, info.getHelp())
                if info.getType()[14:] not in GRAPHICS: p.just = cv4_popup.GREY
            t.parts.append(cv4_popup.Part('K', just=1))
        elif TAB[0] == 2:
            # As CvOptionsScreen.drawAudioOptionsTab: a column for each volume.
            t.parts.append(cv4_popup.Part('K', just=6 + 100 * 3))
            off = _text("TXT_KEY_OPTIONS_NO_SOUND", u"No Sound")
            for i in range(6):
                silent = OTHER.get(VOLUMES[i][0] + '_OFF', '0') == '1'
                t.parts.append(cv4_popup.Part('x', _text(VOLUMES[i][1], VOLUMES[i][0]), just=4))
                t.parts.append(cv4_popup.Part('V', u"", i, w=LEVEL[i], h=STOPS - 1, on=int(not silent)))
                t._part('c', "NoSound_%d" % i, off, "cv4_options", "no_sound_clicked", silent)
            t.parts.append(cv4_popup.Part('K', just=1))
        else:
            # Left the clock and the alarm, right the two that only this engine has.
            columns = cv4_popup.Part('K', just=2)
            t.parts.append(columns); first = len(t.parts)
            t.setBodyString(_text("TXT_KEY_OPTIONS_CLOCK", u"Clock").upper())
            for key, txt, usual in (('CLOCK_ON', "TXT_KEY_OPTIONS_CLOCK_ON", '0'), ('CLOCK_24', "TXT_KEY_OPTIONS_24CLOCK", '1'),
                                    ('ALARM_ON', "TXT_KEY_OPTIONS_ALARMON", '0')):
                t._part('c', key, _text(txt, key), "cv4_options", "other_clicked", OTHER.get(key, usual) == '1')
            for key, txt, most in (('ALARM_HOUR', "TXT_KEY_OPTIONS_HOURS", 23), ('ALARM_MINUTE', "TXT_KEY_OPTIONS_MINS", 59)):
                t.setBodyString(_text(txt, key))
                p = cv4_popup.Part('e', OTHER.get(key, '0'), len(t.parts), len(t.parts), w=2)
                p.key = key; p.most = most
                t.parts.append(p)
            # The two that only this engine has: named as on the main menu's Settings page.
            columns.just = 2 + 100 * (len(t.parts) - first)
            for key, label, values in menu_settings():
                if not values:
                    t._part('c', key, label, "cv4_options", "other_clicked", OTHER.get(key, USUAL.get(key, '0')) == '1')
                    continue
                t.setBodyString(label)
                now = OTHER.get(key, USUAL.get(key, values[0][1]))
                for name, v in values:
                    p = cv4_popup.Part('r', name, len(t.parts), 1, on=int(v == now))
                    p.key = key; p.value = v
                    t.parts.append(p)
            t.parts.append(cv4_popup.Part('K', just=1))
        t.attachButton("", "ResetButton", _text("TXT_KEY_OPTIONS_RESET", u"Restore Defaults"), "cv4_options", "restore", "")
        t.attachButton("", "ExitButton", _text("TXT_KEY_PEDIA_SCREEN_EXIT", u"Exit"), CALLBACKS, "handleExitButtonInput", "")
    # Escape leaves by the screen's own exit button.
    for i in range(len(t.parts)):
        p = t.parts[i]
        if p.kind == 'b' and p.call[1] == 'handleExitButtonInput': t.escape = i
    t.serial = cv4_popup.next_serial()
    cv4_popup.U.dirty()
    log("tab %d: %d parts" % (TAB[0], len(t.parts)))

def show():
    """In place of CvOptionsScreen.interfaceScreen()."""
    for q in cv4_popup.QUEUE:
        if isinstance(q, CyGTabCtrl): return
    import CvScreensInterface
    s = CvScreensInterface.optionsScreen
    s.initText()
    t = s.pTabControl = CyGTabCtrl()
    TAB[0] = 0                             # the original opens on Game
    fill(t)
    cv4_popup.QUEUE.insert(0, t)
    cv4_popup.U.dirty()

def refresh_screen():
    import CvScreensInterface
    t = CvScreensInterface.optionsScreen.pTabControl
    for i in range(_count()): t.setValue("GameOptionCheckBox_" + str(i), _me().isOption(i))

def help(serial, item):
    p = cv4_popup.current()
    if p is None or p.serial != serial or not 0 <= item < len(p.parts): return u""
    return getattr(p.parts[item], 'tip', u"")

def clock_text():
    import time
    t = time.localtime()
    if OTHER.get('CLOCK_24', '1') == '1': return u"%d:%02d" % (t[3], t[4])
    return u"%d:%02d %s" % ((t[3] + 11) % 12 + 1, t[4], ('AM', 'PM')[t[3] > 11])

ALARM = [None]
def alarm():
    """The reminder set in the main menu: once a day, at its minute."""
    if OTHER.get('ALARM_ON', '0') != '1': return
    import time
    t = time.localtime()
    try: due = (int(OTHER.get('ALARM_HOUR', '0')), int(OTHER.get('ALARM_MINUTE', '0')))
    except ValueError: return
    if (t[3], t[4]) != due or ALARM[0] == t[7]: return
    ALARM[0] = t[7]
    import cv4_hud_live
    cv4_hud_live.say(20, -1, u"It is %s: the alarm you set." % clock_text())
    cv4_hud_live.play("AS2D_IF_LEVELUP")

def install(C, folder, logger):
    """Before the mod's modules copy the names."""
    FILE[0] = os.path.join(folder, "cv4_settings.json"); LOG[0] = logger
    try:
        import Cv4Env
        if Cv4Env.options: FILE[0] = Cv4Env.options
    except: pass
    import __builtin__
    C.getClockText = __builtin__.getClockText = clock_text
    C.CyUserProfile = CyUserProfile; C.CyGTabCtrl = CyGTabCtrl
    C.CyMessageControl.sendPlayerOption = lambda self, i, on: choose(i, on)

def hook():
    """After them."""
    import CvScreensInterface
    s = CvScreensInterface.optionsScreen
    try:
        # The size the script gives its window.
        import inspect, re
        m = re.search(r'setSize\(\s*(\d+)\s*,\s*(\d+)\s*\)', inspect.getsource(s.interfaceScreen))
        if m: SIZE[:] = [int(m.group(1)), int(m.group(2))]
    except: log("window size not read: %s" % str(sys.exc_info()[1]))
    s.interfaceScreen = show
    s.refreshScreen = refresh_screen
