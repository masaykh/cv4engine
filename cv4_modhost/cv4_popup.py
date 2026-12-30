# cv4_popup.py - CyPopup and CyPopupInfo, which in retail are EXE classes.
#
# CyPopupInfo describes one of the DLL's own windows; it goes to the DLL's queue.
# CyPopup is built piece by piece in Python (Popup.PyPopup wraps it); it lives
# here, and its answer goes to the mod's event script. Python 2.4.
import _cv4ui as U

FIRST = 1000000            # serials of ours; the host counts its own from 1
# Until this time (time.time()) nothing new is shown: pop-ups, the rules' own
# windows and screens that come up are passed over. Set after a map script has
# filled a map with everything there is (ui_bootstrap, cv4AfterStart).
QUIET = [0.0]
def quiet():
    import time
    return time.time() < QUIET[0]

class Queue(list):
    """Tells the host how many are waiting: no leader calls before they are read."""
    def _tell(self): U.diplo('wait', len(self), 0, 0)
    def append(self, p):
        if quiet(): return
        self._own(p); list.append(self, p); self._tell()
    def insert(self, i, p): self._own(p); list.insert(self, i, p); self._tell()
    def _own(self, p):
        """Hot seat: a window belongs to whoever sat here when it came up."""
        import CvPythonExtensions as C
        try: p.seat = C.CyGame().getActivePlayer()
        except: p.seat = -1
    def sit(self, me):
        """Another player sits down: the others' windows wait for their turn.
        Read or not, an old "it is your turn" is not needed any more."""
        every = [p for p in ASIDE + list(self) if not getattr(p, 'notice', 0)]
        ASIDE[:] = [p for p in every if p.seat not in (me, -1)]
        self[:] = [p for p in every if p.seat in (me, -1)]
        self._tell()
    def remove(self, p): list.remove(self, p); self._tell()
ASIDE = []                 # those of the players whose turn it isn't
QUEUE = Queue()            # launched CyPopups; the first one is on screen
_last = [FIRST]
_log = [None]

def num(v):
    try: return int(v)
    except: return -1

def text(v):
    if v is None: return u""
    if isinstance(v, unicode): return v
    return unicode(str(v), 'latin-1')

class CyPopupInfo(object):
    def __init__(self, *a):
        self.kind = 0; self.d = [-1, -1, -1]; self.flags = 0; self.o = [0, 0]
        self.t = u""; self.focus = ""; self.clicked = ""; self.module = ""; self.buttons = []
    def isNone(self): return False
    def setButtonPopupType(self, v): self.kind = num(v)
    def setData1(self, v): self.d[0] = num(v)
    def setData2(self, v): self.d[1] = num(v)
    def setData3(self, v): self.d[2] = num(v)
    def setFlags(self, v): self.flags = num(v)
    def setOption1(self, v): self.o[0] = int(bool(v))
    def setOption2(self, v): self.o[1] = int(bool(v))
    def setText(self, v): self.t = text(v)
    def setOnFocusPythonCallback(self, v): self.focus = str(v)
    def setOnClickedPythonCallback(self, v): self.clicked = str(v)
    def setPythonModule(self, v): self.module = str(v)
    def addPythonButton(self, t, art): self.buttons.append((text(t), str(art or "")))
    def getData1(self): return self.d[0]
    def getData2(self): return self.d[1]
    def getData3(self): return self.d[2]
    def getFlags(self): return self.flags
    def getOption1(self): return bool(self.o[0])
    def getOption2(self): return bool(self.o[1])
    def getText(self): return self.t
    def getButtonPopupType(self): return self.kind
    def getNumPythonButtons(self): return len(self.buttons)
    def _add(self, player, now):
        f = [self.t, text(self.focus), text(self.clicked), text(self.module)]
        for t, art in self.buttons: f.append(t); f.append(text(art))
        U.add_popup(num(player), now, self.kind, self.d[0], self.d[1], self.d[2],
                    self.flags, self.o[0], self.o[1], u"\x03".join(f).encode('utf-8'))
    def addPopup(self, player): self._add(player, 0)
    def addPopupImmediate(self, player): self._add(player, 1)

class Return(object):
    """CyPopupReturn"""
    def __init__(self): self.button = 0; self.radio = {}; self.check = {}; self.edit = {}; self.spin = {}
    def getButtonClicked(self, g=0): return self.button
    def getSelectedRadioButton(self, g=0): return self.radio.get(g, -1)
    def getSelectedPullDownValue(self, g=0): return self.radio.get(g, -1)
    def getSelectedListBoxValue(self, g=0): return self.radio.get(g, -1)
    def getCheckboxBitfield(self, g=0): return self.check.get(g, 0)
    def getEditBoxString(self, g=0): return self.edit.get(g, u"")
    def getSpinnerWidgetValue(self, g=0): return self.spin.get(g, 0)
    getCurrentSpinBoxValue = getSpinnerWidgetValue

GREY = 99          # Part.just of a choice that can't be made

def next_serial():
    _last[0] += 1
    return _last[0]

class Part:
    wt = -1
    def __init__(self, kind, t=u"", id=-1, group=0, icon="", on=1, just=1, w=-1, h=-1):
        self.kind = kind; self.t = text(t); self.id = id; self.group = group
        self.icon = icon; self.on = on; self.just = just; self.w = w; self.h = h

class CyPopup(object):
    talk = 0               # 1: asked by the talk with a leader itself
    def __init__(self, popupID=-1, context=0, dynamic=True):
        self.id = num(popupID); self.context = num(context)
        self.data = None; self.parts = []; self.ok = True; self.serial = 0; self.nb = 0
        self.escape = -1
    def isNone(self): return False
    def setUserData(self, d): self.data = d
    def setPosition(self, *a): pass
    def setSize(self, *a): pass
    def setStyle(self, *a): pass
    def setTimer(self, *a): pass
    def addSeparator(self, *a): self.parts.append(Part('s'))
    def setHeaderString(self, t, just=4): self.parts.insert(0, Part('t', t, just=4))
    def setBodyString(self, t, just=1): self.parts.append(Part('x', t, just=num(just)))
    def setPythonBodyString(self, t, name="", help="", just=1): self.setBodyString(t, just)
    def setPythonBodyStringXY(self, t, name="", help="", x=-1, y=-1, just=1): self.setBodyString(t, just)
    # one of several, or several of several
    def _find(self, kind, id, group):
        for p in self.parts:
            if p.kind == kind and p.id == id and p.group == group: return p
        return None
    def createRadioButtons(self, n, group=0):
        for i in range(n): self.parts.append(Part('r', u"", i, group, on=int(i == 0)))
    createPythonRadioButtons = createRadioButtons
    def setRadioButtonText(self, i, t, group=0):
        p = self._find('r', i, group)
        if p: p.t = text(t)
    def setPythonRadioButtonText(self, i, t, help="", group=0): self.setRadioButtonText(i, t, group)
    def createCheckBoxes(self, n, group=0):
        for i in range(n): self.parts.append(Part('c', u"", i, group, on=0))
    createPythonCheckBoxes = createCheckBoxes
    def setCheckBoxText(self, i, t, group=0):
        p = self._find('c', i, group)
        if p: p.t = text(t)
    def setPythonCheckBoxText(self, i, t, help="", group=0): self.setCheckBoxText(i, t, group)
    # Pull-downs and list boxes are shown as a list of choices.
    def createPullDown(self, *a): pass
    createPythonPullDown = createPullDownXY = createPythonPullDownXY = createPullDown
    createListBox = createListBoxXY = createPythonListBox = createPythonListBoxXY = createPullDown
    def addPullDownString(self, t, id, group=0):
        first = 1
        for p in self.parts:
            if p.kind == 'r' and p.group == group: first = 0
        self.parts.append(Part('r', t, num(id), group, on=first))
    addListBoxString = addPullDownString
    def setSelectedPulldownID(self, id, group=0):
        for p in self.parts:
            if p.kind == 'r' and p.group == group: p.on = int(p.id == id)
    setSelectedListBoxString = setSelectedPulldownID
    # typing
    def createEditBox(self, t, group=0): self.parts.append(Part('e', t, num(group), num(group)))
    def createEditBoxXY(self, t, x, y, group=0): self.createEditBox(t, group)
    def createPythonEditBox(self, t, help="", group=0): self.createEditBox(t, group)
    def createPythonEditBoxXY(self, t, help="", group=0, x=-1, y=-1): self.createEditBox(t, group)
    def setEditBoxMaxCharCount(self, n, preferred=32, group=0):
        p = self._find('e', num(group), num(group))
        if p: p.w = num(n)
    def createSpinBox(self, index, help="", default=0, step=1, top=0, bottom=0):
        p = Part('e', str(default), num(index), num(index)); p.spin = (num(bottom), num(top), num(default))
        self.parts.append(p)
    # buttons
    def addButton(self, t):
        self.parts.append(Part('b', t, self.nb)); self.nb += 1
    def addButtonXY(self, t, x, y): self.addButton(t)
    def addPythonButton(self, func, t, help="", art="", d1=-1, d2=-1, on=True):
        art = str(art or "")
        if art.lower().endswith('.kfm'): art = ""
        self.parts.append(Part('b', t, self.nb, icon=art, on=int(bool(on)))); self.nb += 1
    def addPythonButtonXY(self, func, t, help="", art="", d1=-1, d2=-1, on=True, x=-1, y=-1):
        self.addPythonButton(func, t, help, art, d1, d2, on)
    def addDDS(self, art, x, y, w, h): self.parts.append(Part('i', u"", icon=str(art), w=num(w), h=num(h)))
    def addPythonDDS(self, art, help, x, y, w, h): self.addDDS(art, x, y, w, h)
    # tables: one line of text per row
    def createTable(self, rows, cols, group=0):
        self.table = [[u""] * num(cols) for i in range(num(rows))]
    def addTableCellText(self, r, c, t, group=0):
        try: self.table[r][c] = text(t)
        except: pass
    def addTableCellImage(self, *a): pass
    addTableCellDDS = setTableCellSize = setTableYSize = addTableCellImage
    def completeTableAndAttach(self, group=0):
        for r in self.table: self.setBodyString(u"   ".join([c for c in r if c]))

    def launch(self, ok=True, state=0):
        self.ok = bool(ok) or not self.nb
        self.serial = next_serial()
        QUEUE.append(self)
        U.dirty()
        return True

    def answer(self, item):
        """A click. True when that closes the window."""
        p = None
        if item >= 0:
            if item >= len(self.parts): return False
            p = self.parts[item]
            if p.kind == 'c': p.on = 1 - p.on; return False
            if p.kind == 'r':
                for q in self.parts:
                    if q.kind == 'r' and q.group == p.group: q.on = int(q is p)
                return False
            if p.kind != 'b' or not p.on: return False
        elif not self.ok: return False
        r = Return()
        if p: r.button = p.id
        for q in self.parts:
            if q.kind == 'c' and q.on: r.check[q.group] = r.check.get(q.group, 0) | (1 << q.id)
            elif q.kind == 'r' and q.on: r.radio[q.group] = q.id
            elif q.kind == 'e':
                r.edit[q.group] = q.t
                if hasattr(q, 'spin'):
                    lo, hi, v = q.spin
                    try: v = max(lo, min(hi, int(q.t)))
                    except: pass
                    r.spin[q.group] = v
        # Closed first: the script may open the next one.
        QUEUE.remove(self)
        self.finish(r, p)
        return True

    def finish(self, r, p):
        if self.id >= 0 and self.context != 0:
            import CvPythonExtensions as C, CvEventInterface
            CvEventInterface.applyEvent((self.id, C.CyGame().getActivePlayer(), self.data, r))

def current():
    if not QUEUE: return None
    import cv4_diplo
    if cv4_diplo.T.who < 0: return QUEUE[0]
    # While a leader talks, what the mod's scripts announce waits.
    for p in QUEUE:
        if type(p) is not CyPopup or p.talk: return p
    return None

def click(serial, item):
    p = current()
    if p is not None and p.serial == serial: p.answer(item)

def edit(serial, item, t):
    p = current()
    if p is None or p.serial != serial or not 0 <= item < len(p.parts): return
    q = p.parts[item]
    if q.kind == 'e':
        if q.w > 0: t = t[:q.w]
        q.t = t

def install(C):
    """Before the mod's modules copy the names, and in those that already did."""
    import sys
    C.CyPopup = CyPopup; C.CyPopupInfo = CyPopupInfo
    for m in sys.modules.values():
        if m is None or m is sys.modules[__name__]: continue
        for n, v in (('CyPopup', CyPopup), ('CyPopupInfo', CyPopupInfo)):
            if hasattr(m, n):
                try: setattr(m, n, v)
                except: pass
