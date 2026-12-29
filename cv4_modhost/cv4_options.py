# cv4_options.py - the options screen's Game tab, and the player's options file.
#
# The original's own CvOptionsScreen.drawGameOptionsTab() runs here: it decides
# which options there are, their texts and what a click calls. The EXE classes it
# needs (CyGTabCtrl, CyUserProfile) are below. The six volumes of its Audio tab
# are added to the same window. Its other tabs set up retail's renderer.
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
NO_MOVIES = [0]        # the one graphics option that means something here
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
def read():
    CHOSEN.clear(); OTHER.clear()
    try: f = open(FILE[0])
    except IOError: return
    names = {}
    for i in range(_count()): names[_info(i).getType()] = i
    for l in f.readlines():
        p = l.split()
        if len(p) >= 2: OTHER[p[0]] = l.split(None, 1)[1].strip()
        if len(p) == 2 and p[0] in names: CHOSEN[names[p[0]]] = int(p[1] == '1')
        if len(p) == 2 and p[0] == 'GRAPHICOPTION_NO_MOVIES': NO_MOVIES[0] = int(p[1] == '1')
        for i in range(6):
            if len(p) == 2 and p[0] == VOLUMES[i][0] and p[1].isdigit(): LEVEL[i] = min(STOPS - 1, int(p[1]))
    f.close()

def write():
    try:
        ks = CHOSEN.keys(); ks.sort()
        mine = [(_info(i).getType(), CHOSEN[i]) for i in ks]
        mine.append(('GRAPHICOPTION_NO_MOVIES', NO_MOVIES[0]))
        for i in range(6): mine.append((VOLUMES[i][0], LEVEL[i]))
        old = []
        try: old = open(FILE[0]).read().splitlines()
        except IOError: pass
        left = dict(mine); out = []
        for l in old:
            k = (l.split() + [''])[0]
            if left.has_key(k): l = "%s %d" % (k, left.pop(k))
            out.append(l)
        out += ["%s %d" % (k, v) for k, v in mine if left.has_key(k)]
        f = open(FILE[0], 'w')
        f.write("\n".join(out) + "\n")
        f.close()
    except: log("not saved: %s" % str(sys.exc_info()[1]))

def send_volumes():
    v = list(LEVEL)
    for i in range(6):
        if OTHER.get(VOLUMES[i][0] + '_OFF', '0') == '1': v[i] = 0
    cv4_popup.U.sound("VOL %d %d %d %d %d %d" % tuple(v))

def set_volume(i, v):
    LEVEL[i] = max(0, min(STOPS - 1, int(v)))
    send_volumes(); write()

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
        if int(i) == int(_C().GraphicOptionTypes.GRAPHICOPTION_NO_MOVIES): return bool(NO_MOVIES[0])
        return False
    def isClockOn(self): return OTHER.get('CLOCK_ON', '0') == '1'
    def is24Hours(self): return OTHER.get('CLOCK_24', '1') == '1'
    def getProfileName(self): return ""
    def getResolution(self): return 0
    def getResolutionString(self, i):
        import CvPythonExtensions as C
        s = C.CyGInterfaceScreen("MainInterface", 0)
        return "%d x %d" % (s.getXResolution(), s.getYResolution())
    def getMusicPath(self): return ""
    def resetOptions(self, group):
        if int(group) != int(_C().TabGroupTypes.TABGROUP_GAME): return
        for i in range(_count()): choose(i, _info(i).getDefault())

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
        if kind == 'b': p.just = 4
        p.call = (module, func, name); p.tip = u""
        self.parts.append(p); self.by[name] = p
        return p
    def attachCheckBox(self, parent, name, t, module, func, arg, on):
        p = self._part('c', name, t, module, func, on)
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
        if p.kind == 'v':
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

def no_movies_clicked(arg):
    NO_MOVIES[0] = int(bool(arg[0]))
    write()
    log("no movies = %d" % NO_MOVIES[0])

def show():
    """In place of CvOptionsScreen.interfaceScreen()."""
    for q in cv4_popup.QUEUE:
        if isinstance(q, CyGTabCtrl): return
    import CvScreensInterface
    s = CvScreensInterface.optionsScreen
    s.initText()
    t = s.pTabControl = CyGTabCtrl()
    t.setHeaderString(s.getGameOptionsTabName())
    s.drawGameOptionsTab()
    at = 0
    while at < len(t.parts) and t.parts[at].kind != 'b': at += 1
    if at and t.parts[at - 1].kind == 's': at -= 1
    name = _C().CyTranslator().getText("TXT_KEY_GRAPHIC_OPTION_NO_MOVIES", ())
    if not name or name[:4] == "TXT_": name = u"No Movies"
    t.attachCheckBox("", "NoMovies", name, "cv4_options", "no_movies_clicked", "", NO_MOVIES[0])
    movies = t.parts.pop()
    new = [movies, cv4_popup.Part('s')]
    for i in range(6):
        new.append(cv4_popup.Part('v', _C().CyTranslator().getText(VOLUMES[i][1], ()), i, w=LEVEL[i], h=STOPS - 1))
    t.parts[at:at] = new
    # Escape leaves by the screen's own exit button.
    for i in range(len(t.parts)):
        p = t.parts[i]
        if p.kind == 'b' and p.call[1] == 'handleExitButtonInput': t.escape = i
    t.serial = cv4_popup.next_serial()
    cv4_popup.QUEUE.insert(0, t)
    cv4_popup.U.dirty()
    log("window with %d parts" % len(t.parts))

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
    FILE[0] = os.path.join(folder, "cv4_options.txt"); LOG[0] = logger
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
    s.interfaceScreen = show
    s.refreshScreen = refresh_screen
