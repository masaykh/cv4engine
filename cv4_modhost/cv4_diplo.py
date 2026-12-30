# cv4_diplo.py - talking to another leader.
#
# The mod's own CvDiplomacy script leads the conversation through CyDiplomacy,
# as in the original. The goods on the table are the host's (Cv4Diplomacy.h);
# this draws the screen and passes the clicks on.
#
# py2.4 ONLY: no ternaries / with / except-as / set-dict comprehensions.

import re
import cv4_hud_live as L
import cv4_screens as S
import _cv4ui as U

ENUM = 9001             # our own number for the screen: the mod has none
HELP = 100001           # widget number that marks our own help texts
NAME = "Cv4Diplomacy"
W, H = 1000, 735
THEM, US = 0, 1

_C = [None]

class State(object):
    who = me = comment = data = -1
    ai = False          # they came to us
    offer = False       # what is on the table is their idea
    trade = False       # the table is shown
    every = True        # ... and all that could be put on it
    speech = u""
    mood = -1
    args = ()
    # folded: (side, kind of goods) of the groups whose items are put away; shown: list -> its rows' places in goods.
    def __init__(self): self.answers = []; self.goods = {}; self.folded = {}; self.shown = {}
T = State()

def _do(verb, a=-1, b=-1, c=-1): return U.diplo(verb, int(a), int(b), int(c))
def _num(verb, a=-1, b=-1, c=-1):
    s = _do(verb, a, b, c)
    try: return int(s)
    except ValueError: return 0
def _gc(): return L.GC[0]
def _type(s): return _gc().getInfoTypeForString(s)
def _text(key, args=()): return L._uni(_C[0].CyTranslator().getText(key, args))
def _player(i): return _gc().getPlayer(i)

# ---- texts ---------------------------------------------------------------------
# [OUR_...] is the leader who speaks to the player, [CT_...] the player.

def _about(p, what, form):
    if what == 'NAME': return p.getNameForm(form)
    if what == 'EMPIRE': return p.getCivilizationDescription(form)
    if what == 'CIV_SHORT': return p.getCivilizationShortDescription(form)
    if what == 'CIV_ADJ': return p.getCivilizationAdjective(form)
    if what == 'STATE_RELIGION': return p.getStateReligionName(form)
    if what == 'BEST_UNIT': return p.getBestAttackUnitName(form)
    if what == 'WORST_ENEMY': return p.getWorstEnemyName()
    return u""
_tags = re.compile(u'\\[(OUR|CT)_([A-Z_]+)(?::([0-9]))?\\]')
def fill(s):
    def one(m):
        form = 0
        if m.group(3): form = max(0, int(m.group(3)) - 1)
        i = T.who
        if m.group(1) == u'CT': i = T.me
        try: return L._uni(_about(_player(i), str(m.group(2)), form))
        except: L.oops('diplomacy text ' + str(m.group(0))); return u""
    return _tags.sub(one, L._uni(s))

def wrap(s, room):
    """The text with a line break wherever a line would get too long."""
    out = []
    for l in L.markup(s).split(u"\n"):
        now = u""
        for word in l.split(u" "):
            more = word
            if now: more = now + u" " + word
            if now and S.measure(more, 16)[0] > room: out.append(now); now = word
            else: now = more
        out.append(now)
    return u"\n".join(out)

# ---- what the mod's script calls -------------------------------------------------

class CyDiplomacy(object):
    def isNone(self): return False
    def clearUserComments(self): T.answers = []
    def addUserComment(self, comment, d1, d2, text, args=()):
        T.answers.append((int(comment), int(d1), int(d2), fill(_text(text, args))))
    def setAIString(self, text, args=()): T.speech = fill(_text(text, args))
    def setAIComment(self, comment): T.comment = int(comment); _do('said', comment)
    def performHeadAction(self, action): T.mood = int(action)
    def getWhoTradingWith(self): return T.who
    def getData(self): return T.data
    def atWar(self): return bool(_num('war'))
    def isSeparateTeams(self): return _player(T.who).getTeam() != _player(T.me).getTeam()
    def hasAnnualDeal(self): return bool(_num('annual'))
    def isAIOffer(self): return T.offer
    def setAIOffer(self, on): T.offer = bool(on)
    def ourOfferEmpty(self): return int(_num('count', US) == 0)
    def theirOfferEmpty(self): return int(_num('count', THEM) == 0)
    def theirVassalTribute(self): return bool(_num('tribute'))
    def showAllTrade(self, on): T.every = bool(on)
    def startTrade(self, comment, current):
        if T.trade: return
        # They may have stopped listening since they greeted us.
        if not _num('willing'): _do('stop'); close(); return
        T.trade = True; _do('start', int(bool(current)))
    def endTrade(self):
        T.trade = False; _do('stop')
    def offerDeal(self): return _num('consider')
    def implementDeal(self): _do('implement')
    def counterPropose(self):
        n = _num('counter')
        if n: T.offer = True
        return n
    def diploEvent(self, event, d1, d2): _do('event', event, d1, d2)
    def declareWar(self):
        info = _C[0].CyPopupInfo()
        info.setButtonPopupType(_C[0].ButtonPopupTypes.BUTTONPOPUP_DECLAREWARMOVE)
        info.setData1(_player(T.who).getTeam())
        info.setData2(-2147483647); info.setData3(-2147483647)     # no plot
        info.setFlags(1)                                           # and no move
        info.addPopup(T.me)
    def makePeace(self): _gc().getTeam(_player(T.me).getTeam()).makePeace(_player(T.who).getTeam())
    def closeScreen(self): close()
    def getPlayerTradeOffer(self, i): return None
    getTheirTradeOffer = getPlayerTradeOffer
    def getNumPlayerTradeOffers(self): return _num('count', US)
    def getNumTheirTradeOffers(self): return _num('count', THEM)
    def getOurCivName(self): return _player(T.me).getCivilizationDescription(0)
    def getTheirCivName(self): return _player(T.who).getCivilizationDescription(0)
    def getOurName(self): return _player(T.me).getName()
    def getTheirName(self): return _player(T.who).getName()
    getOpponentName = getTheirName
    def getOurScore(self): return _gc().getGame().getPlayerScore(T.me)
    def getTheirScore(self): return _gc().getGame().getPlayerScore(T.who)

def _script(name, *args):
    import CvDiplomacyInterface as D
    try: getattr(D, name)(*args)
    except: L.oops('diplomacy ' + name)

# ---- the conversation --------------------------------------------------------------

def open():
    """The host has a leader for us."""
    try:
        f = _do('info').split(u"\x03")
        n = [int(x) for x in f[0].split()]
        T.__init__()
        T.who, T.me, T.comment, ai, T.data = n[:5]; T.ai = bool(ai)
        T.offer = T.trade = False; T.every = True; T.speech = u""; T.mood = -1
        T.args = tuple([_arg(x) for x in f[1:]])
        if T.comment >= 0 and T.comment == _type("AI_DIPLOCOMMENT_JOIN_WAR"):
            us = _gc().getTeam(_player(T.me).getTeam()); them = _gc().getTeam(_player(T.who).getTeam())
            if not us.canDeclareWar(T.data) or us.isAtWar(_player(T.who).getTeam()) or not them.isAtWar(T.data):
                close(); return
        if n[5] or n[6]:
            if not _num('load'): L.log("diplomacy: the offer no longer holds"); close(); return
            T.trade = True; T.every = False; T.offer = True
        s = _screen(); m = s.m
        m.over = 6; m.escape = escape     # over the map, which stays as it is (the original)
        high = min(H, L.RES[1] - 8)
        s.setDimensions((L.RES[0] - W) / 2, (L.RES[1] - high) / 2, W, high)
        s.showScreen()
        import CvScreensInterface as SI
        (getattr(SI, 'HandleInputMap', None) or SI.screenMap)[ENUM] = HANDLER
        music(True)
        greet(True)
        L.log("diplomacy with %d: comment %d, %d answers" % (T.who, T.comment, len(T.answers)))
    except: L.oops('diplomacy'); close()

def _arg(x):
    if x[:1] == u'i': return int(x[1:])
    return x[1:]

def greet(first):
    E = _C[0].DiploEventTypes; event = E.DIPLOEVENT_CONTACT
    if T.ai: event = E.DIPLOEVENT_AI_CONTACT
    args = T.args
    if T.comment < 0:
        args = ()
        if _num('willing'): T.comment = _num('greeting')
        else:
            T.comment = _type("AI_DIPLOCOMMENT_REFUSE_TO_TALK"); event = E.DIPLOEVENT_FAILED_CONTACT
    _script('beginDiplomacy', (T.comment, len(args)) + args)
    if first and U.diplo('on', 0, 0, 0) == u"1": _do('event', event, -1, -1)
    draw()

def greet_again():
    """A deal between us was cancelled."""
    if T.who < 0: return
    _do('stop'); T.trade = False; T.every = True; T.comment = -1
    greet(False)

def close():
    s = _screen()
    _do('close')
    music(False)
    T.who = -1
    if s.isActive(): s.hideScreen()
    U.dirty()

def escape():
    """The Escape key stands for the answer that ends the talk, if there is one."""
    for name in ("USER_DIPLOCOMMENT_EXIT", "USER_DIPLOCOMMENT_NO_RENEGOTIATE"):
        for a in T.answers:
            if a[0] == _type(name): answer(a); return
    if len(T.answers) == 1: answer(T.answers[0]); return
    if not T.answers: close(); return
    # The engine has taken the screen away: a new number brings it back.
    m = _screen().m; S._serial[0] += 1; m.serial = S._serial[0]; m.rev += 1

def answer(a):
    _script('handleUserResponse', (a[0], a[1], a[2]))
    draw()

def music(on):
    n = -1
    if on:
        try:
            p = _player(T.who); era = p.getCurrentEra(); i = _gc().getLeaderHeadInfo(p.getLeaderType())
            if _num('war'): n = i.getDiploWarMusicScriptIds(era)
            else: n = i.getDiploPeaceMusicScriptIds(era)
        except: L.oops('diplomacy music')
    U.diplo('music', n, 0, 0)

# ---- the table ---------------------------------------------------------------------

def changed():
    """Something was put on the table or taken off: the answers change with it."""
    T.offer = False
    _script('refresh', (T.comment,))
    draw()

def add(side, i, amount=-1):
    r = _do('add', side, i, amount)
    if r == u"ok": changed()
    elif r == u"peace": note(_text("TXT_KEY_PEACE_ERROR"))
    elif r[:4] == u"gold":
        f = r.split(); ask_gold(side, i, int(f[1]), int(f[2]))

def note(text):
    p = _C[0].CyPopup(-1, 0, True)
    p.talk = 1; p.setBodyString(text); p.launch(True)

def ask_gold(side, i, most, turn):
    if most <= 0: return
    key = "TXT_KEY_TRADE_GOLD_"
    if turn: key = "TXT_KEY_TRADE_GPT_"
    key += ("FROM_THEM", "TO_OFFER")[side]
    p = _C[0].CyPopup(-1, 0, True)
    p.talk = 1; p.setHeaderString(_text("TXT_KEY_TRADE_TITLE_GOLD"))
    p.setBodyString(u"%s (1 - %d)" % (_text(key), most))
    p.createSpinBox(0, "", most, 1, most, 0)
    p.addButton(_text("TXT_KEY_MAIN_MENU_OK")); p.addButton(_text("TXT_KEY_SCREEN_CANCEL"))
    who = T.who
    def done(r, part):
        n = r.spin.get(0, 0)
        if part is not None and part.id == 0 and n > 0 and T.who == who: add(side, i, n)
    p.finish = done
    p.launch(False)

def on_table(side, row):
    try: g = T.goods[(side, 1)][row]
    except: return
    if g['deal'] >= 0:
        r = _do('cancelable', g['deal'])
        if r != u"1":
            note(_text("TXT_KEY_POPUP_CANNOT_CANCEL_DEAL") + u"\n" + r[1:].strip()); return
        info = _C[0].CyPopupInfo()
        info.setButtonPopupType(_C[0].ButtonPopupTypes.BUTTONPOPUP_DEAL_CANCELED)
        info.setData1(g['deal']); info.setOption1(True)
        info.addPopup(T.me)
    elif _do('remove', side, g['at']) == u"ok": changed()

def load_goods():
    T.goods = {(0, 0): [], (0, 1): [], (1, 0): [], (1, 1): []}
    # As in the original, both lists of what there is begin with this line, also when empty.
    for side in (0, 1):
        T.goods[(side, 0)].append({'head': 1, 'no': 0, 'deal': -1, 'icon': "", 'text': _text("TXT_KEY_TRADEABLE_ITEMS")})
    s = _do('goods')
    if not s: return
    last = None
    for r in s.split(u"\x02"):
        f = r.split(u"\x03")
        # What could be offered stands in groups: technologies, war on, ...
        group = (f[0], f[1], f[3])
        under = 0
        if f[1] == u"0":
            head = heading(int(f[3]))
            if head:
                under = 1
                if group != last:
                    T.goods[(int(f[0]), 0)].append({'head': 1, 'kind': int(f[3]), 'no': 0, 'deal': -1, 'icon': "", 'text': head})
        last = group
        T.goods[(int(f[0]), int(f[1]))].append({'at': int(f[2]), 'type': int(f[3]), 'data': int(f[4]),
            'no': int(f[5]), 'deal': int(f[6]), 'icon': str(f[7]), 'text': f[8], 'under': under})

_heads = {}
def heading(kind):
    if not _heads:
        K = _C[0].TradeableItems
        for n, key in (('TECHNOLOGIES', "CONCEPT_TECHNOLOGY"), ('RESOURCES', "TRADE_RESOURCES"), ('CITIES', "TRADE_CITIES"),
                       ('PEACE', "TRADE_MAKE_PEACE_WITH"), ('WAR', "TRADE_DECLARE_WAR_ON"), ('EMBARGO', "TRADE_STOP_TRADING_WITH"),
                       ('CIVIC', "TRADE_ADOPT"), ('RELIGION', "TRADE_CONVERT")):
            _heads[int(getattr(K, 'TRADE_' + n))] = "TXT_KEY_" + key
    if kind in _heads: return _text(_heads[kind])
    return u""

def help(b, c):
    """b: side * 1000 + row, c: list; or b = -1 for the leader."""
    try:
        if T.who < 0: return u""
        w = _C[0].WidgetTypes
        if b == -2: return U.help(int(w.WIDGET_PEDIA_JUMP_TO_CIVIC), c, -1)
        if b < 0: return U.help(int(w.WIDGET_LEADERHEAD), T.who, T.me)
        g = T.goods[(b / 1000, c)][T.shown[(b / 1000, c)][b % 1000]]
        if 'head' in g: return u""
        return U.help(int(w.WIDGET_TRADE_ITEM), g['type'], g['data'], int(b / 1000 == THEM))
    except: L.oops('diplomacy help'); return u""

# ---- the screen --------------------------------------------------------------------

def _screen(): return S.Screen(NAME, ENUM)

# What there is to trade is a tree, as in the original: "Tradeable Items", below
# it the single goods and the groups, and below a group its goods. A group has the
# theme's box to put its goods away and to bring them back (Civ4Theme_Tree.thm:
# ClosedBox is cell 0,0 of the sheet, OpenBox cell 0,1). Three columns make the
# steps: the box, a first step's text, a second step's picture and text.
BOX = "Resource/Civ4/tree_icons.tga|2|2|0|%d"
STEP = (16, 24)

def _list(s, name, side, which, x, y, w, h):
    s.addListBoxGFC(name, "", x, y, w, h, 4)
    t = s._table(name); t['line'] = 26; t['pick'] = 1
    tree = which == 0
    if tree:
        s._col(name, 0)[1] = STEP[0]; s._col(name, 1)[1] = STEP[1]; s._col(name, 2)[1] = w - 6 - STEP[0] - STEP[1]
    else: s._col(name, 0)[1] = w - 6
    row = 0; shown = T.shown[(side, which)] = []
    goods = T.goods[(side, which)]
    if which == 0 and not T.every: goods = goods[:1]      # a demand: nothing else may be put on the table
    for i in range(len(goods)):
        g = goods[i]
        text = g['text']
        if g['no']: text = u"<color=225,90,80,255>%s</color>" % text
        if 'head' in g:
            if 'kind' not in g: s.setTableText(name, 0, row, text)       # the root
            else:
                s.setTableText(name, 0, row, u"", BOX % int((side, g['kind']) not in T.folded))
                s.setTableText(name, 1, row, text)
        elif not tree: s.setTableText(name, 0, row, text, g['icon'], HELP, side * 1000 + row, which, 1)
        elif not g.get('under'): s.setTableText(name, 1, row, text, g['icon'], HELP, side * 1000 + row, which, 1)
        elif (side, g['type']) in T.folded: continue
        else: s.setTableText(name, 2, row, text, g['icon'], HELP, side * 1000 + row, which, 1)
        shown.append(i); row += 1

# Measured on a picture of the original's screen, 477 x 735 (retail_reference/
# diplomacy_talk.png). The side columns while trading follow the theme's names
# (two headers and two panels a side); no picture of those has been seen yet.
MID, HEAD, FOOT, SIDE = 477, 43, 230, 256

def _panel(s, name, x, y, w, h, style):
    s.addPanel(name, u"", "", True, False, x, y, w, h, _C[0].PanelStyles.PANEL_STYLE_MAIN)
    s.setStyle(name, "Panel_Dip_%s_Style" % style)

def _civics(s, them, right):
    gc = _gc(); n = gc.getNumCivicOptionInfos(); x = right - 25 * n - 4; y = 10
    # A mod with many kinds of civics: beside the name they would cover it.
    if n > 8: x = right - (MID + 25 * n - 6) / 2; y = HEAD + 8
    for i in range(n):
        civic = them.getCivics(i); s.addPanel("Slot%d" % i, u"", "", True, False, x, y, 19, 19, _C[0].PanelStyles.PANEL_STYLE_IN)
        if civic >= 0: s.addDDSGFC("Civic%d" % i, gc.getCivicInfo(civic).getButton(), x, y, 19, 19, HELP, -2, civic)
        x += 25

def draw():
    s = _screen()
    if T.who < 0 or not s.isActive(): return
    s.m.clear()
    load_goods()
    them = _player(T.who); name = L._uni(them.getName())
    x = (W - MID) / 2; high = s.m.dim[3]; foot = high - FOOT
    s.addLeaderheadGFC("Leader", them.getLeaderType(), 0, x + 62, HEAD + 4, 353, foot - HEAD - 8, HELP, -1, 0)
    _panel(s, "Head", x, 0, MID, HEAD + 3, "CenterTop")
    _panel(s, "Frame", x, HEAD, MID, foot - HEAD, "CenterMiddle")
    _panel(s, "Foot", x, foot, MID, FOOT, "Bottom")
    s.setLabel("Title", "", u"<font=+b>%s</font>" % _do('header'), 1, x + 6, 14, 0, 1)
    _civics(s, them, x + MID)
    s.addPanel("Speech", u"", "", True, False, x + 6, foot + 8, MID - 12, 82, _C[0].PanelStyles.PANEL_STYLE_IN)
    s.setStyle("Speech", "Panel_Tan15_Style")
    s.addMultilineText("Words", T.speech, x + 14, foot + 16, MID - 28, 70, -1, -1, -1, 1)
    room = FOOT - 101; line = min(31, max(24, (room - 4) / max(1, len(T.answers))))
    s.addListBoxGFC("Answers", "", x + 9, foot + 98, MID - 12, room, 4)
    t = s._table("Answers"); t['line'] = line; t['pick'] = 1; t['hot'] = "text"
    row = 0
    for a in T.answers:
        s.setTableText("Answers", 0, row, wrap(a[3], MID - 50), "", -1, -1, -1, 4)
        row += 1
    if T.trade: sides(s, name, x, high)
    s.m.rev += 1
    U.dirty()

def sides(s, name, x, high):
    for side, left, has, offers in (
            (THEM, x - SIDE - 2, _text("TXT_KEY_TRADE_PLAYER_HAS", (name,)), _text("TXT_KEY_TRADE_PLAYER_OFFERS", (name,))),
            (US, x + MID + 2, _text("TXT_KEY_TRADE_YOU_HAVE"), _text("TXT_KEY_TRADE_YOU_OFFER"))):
        k = "LR"[side]; low = high - FOOT
        _panel(s, "Top%s" % k, left, 32, SIDE, low - 32, "Top")
        _panel(s, "TopHead%s" % k, left, 0, SIDE, 34, "SidesHeaderTop")
        s.setLabel("TopTitle%s" % k, "", has.upper(), 4, left + SIDE / 2, 7, 0, 2)
        _list(s, "Have%d" % side, side, 0, left + 8, 38, SIDE - 16, low - 46)
        _panel(s, "Low%s" % k, left, low + 32, SIDE, FOOT - 32, "Top")
        _panel(s, "LowHead%s" % k, left, low, SIDE, 34, "SidesHeaderBottom")
        s.setLabel("LowTitle%s" % k, "", offers.upper(), 4, left + SIDE / 2, low + 7, 0, 2)
        _list(s, "Offer%d" % side, side, 1, left + 8, low + 38, SIDE - 16, FOOT - 78)
    given = T.goods[(0, 1)] + T.goods[(1, 1)]
    if T.every and given and not [1 for g in given if g['deal'] >= 0]:
        s.setButtonGFC("Clear", _text("TXT_KEY_TRADE_CLEAR_TABLE"), "", x + MID + SIDE / 2 - 68, high - 34, 140, 24)

class Handler(object):
    def handleInput(self, i):
        name = i.getFunctionName(); n = i.getID(); row = i.getData()
        if T.who < 0: return 1
        if name == "Answers":
            if 0 <= row < len(T.answers): answer(T.answers[row])
        elif name == "Have":
            try: g = T.goods[(n, 0)][T.shown[(n, 0)][row]]
            except: return 1
            if 'head' not in g: add(n, g['at'])
            elif 'kind' in g:                   # a group: its goods are put away, or come back
                if (n, g['kind']) in T.folded: del T.folded[(n, g['kind'])]
                else: T.folded[(n, g['kind'])] = 1
        elif name == "Offer": on_table(n, row)
        elif name == "Clear": _do('clear'); changed()
        draw()              # nothing stays marked
        return 1
    def update(self, dt): return 0
HANDLER = Handler()

def install(C):
    """Before the mod's modules copy the name, and in those that already did."""
    import sys
    _C[0] = C
    C.CyDiplomacy = CyDiplomacy
    for m in sys.modules.values():
        if m is not None and m is not sys.modules[__name__] and hasattr(m, 'CyDiplomacy'):
            try: m.CyDiplomacy = CyDiplomacy
            except: pass
