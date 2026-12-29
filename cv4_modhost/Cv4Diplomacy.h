#pragma once
/* Talking to a leader: what the retail EXE keeps while its diplomacy screen is
 * open. The DLL queues requests to talk with the player; the live loop opens
 * them one at a time. cv4_diplo.py leads the conversation with the mod's own
 * script and draws the screen; the goods on the table and every call into the
 * DLL are here.
 *
 * Side 0 is the other leader, side 1 the player. */
#include "Cv4DllProc.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "LinkedList.h"
#include "CvStructs.h"
#include "CvString.h"

namespace cv4diplo {

typedef CLinkList<TradeData> Goods;
typedef CLLNode<TradeData>   Good;

/* The start of an FVariable: an argument of a comment. */
struct Var { virtual ~Var() {} union { int i; const char* s; const wchar_t* w; double d; }; int type; };

struct Dll
{
    void* game;
    void* maxGoldTurnFn; void* maxGoldFn;
    void* (__cdecl    *player)(int);
    void* (__cdecl    *team)(int);
    void* (__cdecl    *textMgr)();
    int   (__thiscall *activePlayer)(const void*);
    int   (__thiscall *teamOf)(const void*);
    bool  (__thiscall *alive)(const void*);
    bool  (__thiscall *atWar)(const void*, int);
    void* (__thiscall *pop)(void*);
    void  (__thiscall *add)(void*, void*);
    void  (__thiscall *event)(void*, int, int, int, int);
    void  (__thiscall *table)(const void*, int, Goods&);
    void  (__thiscall *update)(const void*, int, Goods&, const Goods&, const Goods&);
    bool  (__thiscall *label)(const void*, int, bool, bool, const TradeData&, CvWString&, CvString&);
    int   (__thiscall *denial)(const void*, int, TradeData);
    bool  (__thiscall *canTrade)(const void*, int, TradeData, bool);
    int   (__thiscall *greeting)(const void*, int);
    int   (__thiscall *maxGold)(const void*, int);
    int   (__thiscall *maxGoldTurn)(const void*, int);
    void  (__thiscall *implement)(void*, int, int, Goods*, Goods*, bool);
    void* (__thiscall *firstDeal)(void*, int*, bool);
    void* (__thiscall *nextDeal)(void*, int*, bool);
    void* (__thiscall *deal)(void*, int);
    void  (__thiscall *comment)(const void*, int);
    void  (__thiscall *header)(void*, CvWString&, int, int, bool);
    int   (__thiscall *dealId)(const void*);
    int   (__thiscall *dealFirst)(const void*);
    int   (__thiscall *dealSecond)(const void*);
    Good* (__thiscall *head1)(const void*);
    Good* (__thiscall *next1)(const void*, Good*);
    Good* (__thiscall *head2)(const void*);
    Good* (__thiscall *next2)(const void*, Good*);
    bool  (__thiscall *cancelable)(void*, int, CvWString*);
    void  (__thiscall *kill)(void*, bool);
    bool  (__cdecl *annual)(int);           /* may be missing, as firstDeal, nextDeal and args */
    int   (__thiscall *dealsEnd)(void*);
    bool  (__cdecl *dual)(int, bool);
    bool  (__cdecl *endsWar)(int);
    bool  (__cdecl *gold)(int);
    bool  (__cdecl *hasData)(int);
    bool  (__cdecl *tribute)(const Goods*);
    int   (__cdecl *peaceItem)();
    int   (__cdecl *goldTurnItem)();
    int   (__thiscall *who)(const void*);
    int   (__thiscall *said)(const void*);
    int   (__thiscall *data)(const void*);
    bool  (__thiscall *aiContact)(const void*);
    const Goods& (__thiscall *ours)(const void*);
    const Goods& (__thiscall *theirs)(const void*);
    const std::vector<Var>& (__thiscall *args)(const void*);
    bool ok;
};
inline Dll& dll() { static Dll d; return d; }

struct Side { int player; Goods have, offer; std::vector<int> deals; };
struct State
{
    void* params; int who, me;
    bool trade, end, again;          /* again: greet anew, a deal was cancelled */
    Side side[2];
    std::string song;
    State() : params(0), who(-1), me(-1), trade(false), end(false), again(false) {}
};
inline State& st() { static State s; return s; }
inline bool active() { return st().params != 0; }
/* Pop-ups of the mod's scripts not read yet (cv4_popup.py): leaders wait. */
inline int& unread() { static int n = 0; return n; }

inline bool bind(HMODULE h, void* game)
{
    Dll& d = dll();
    d.game = game; d.ok = game != 0;
#define CV4_BIND(f, n) \
    do { *(void**)&d.f = (void*)cv4::proc(h, n); \
         if (!d.f) { d.ok = false; fprintf(stderr, "[diplo] DLL export missing: %s\n", n); } } while (0)
#define CV4_BIND_IF(f, n) (*(void**)&d.f = (void*)cv4::proc(h, n))
    CV4_BIND(player,       "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    CV4_BIND(team,         "?getTeamNonInl@CvTeamAI@@SAAAV1@W4TeamTypes@@@Z");
    CV4_BIND(textMgr,      "?GetInstance@CvGameTextMgr@@SAAAV1@XZ");
    CV4_BIND(activePlayer, "?getActivePlayer@CvGame@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(teamOf,       "?getTeam@CvPlayer@@QBE?AW4TeamTypes@@XZ");
    CV4_BIND(alive,        "?isAlive@CvPlayer@@QBE_NXZ");
    CV4_BIND(atWar,        "?isAtWar@CvTeam@@QBE_NW4TeamTypes@@@Z");
    CV4_BIND(pop,          "?popFrontDiplomacy@CvPlayer@@QAEPAVCvDiploParameters@@XZ");
    CV4_BIND(add,          "?addDiplomacy@CvPlayer@@QAEXPAVCvDiploParameters@@@Z");
    CV4_BIND(event,        "?handleDiploEvent@CvPlayer@@QAEXW4DiploEventTypes@@W4PlayerTypes@@HH@Z");
    CV4_BIND(table,        "?buildTradeTable@CvPlayer@@QBEXW4PlayerTypes@@AAV?$CLinkList@UTradeData@@@@@Z");
    CV4_BIND(update,       "?updateTradeList@CvPlayer@@QBEXW4PlayerTypes@@AAV?$CLinkList@UTradeData@@@@ABV3@2@Z");
    CV4_BIND(label,        "?getItemTradeString@CvPlayer@@QBE_NW4PlayerTypes@@_N1ABUTradeData@@AAVCvWString@@AAVCvString@@@Z");
    CV4_BIND(denial,       "?getTradeDenial@CvPlayer@@QBE?AW4DenialTypes@@W4PlayerTypes@@UTradeData@@@Z");
    CV4_BIND(canTrade,     "?canTradeItem@CvPlayer@@QBE_NW4PlayerTypes@@UTradeData@@_N@Z");
    CV4_BIND(greeting,     "?AI_getGreeting@CvPlayerAI@@QBE?AW4DiploCommentTypes@@W4PlayerTypes@@@Z");
    CV4_BIND(maxGold,      "?AI_maxGoldTrade@CvPlayerAI@@UBEHW4PlayerTypes@@@Z");
    CV4_BIND(maxGoldTurn,  "?AI_maxGoldPerTurnTrade@CvPlayerAI@@UBEHW4PlayerTypes@@@Z");
    CV4_BIND(implement,    "?implementDeal@CvGame@@QAEXW4PlayerTypes@@0PAV?$CLinkList@UTradeData@@@@1_N@Z");
    CV4_BIND_IF(firstDeal,    "?firstDeal@CvGame@@QAEPAVCvDeal@@PAH_N@Z");
    CV4_BIND_IF(nextDeal,     "?nextDeal@CvGame@@QAEPAVCvDeal@@PAH_N@Z");
    CV4_BIND(deal,         "?getDeal@CvGame@@QAEPAVCvDeal@@H@Z");
    CV4_BIND(comment,      "?handleDiplomacySetAIComment@CvGame@@QBEXW4DiploCommentTypes@@@Z");
    CV4_BIND(header,       "?getTradeScreenHeader@CvGameTextMgr@@QAEXAAVCvWString@@W4PlayerTypes@@1_N@Z");
    CV4_BIND(dealId,       "?getID@CvDeal@@QBEHXZ");
    CV4_BIND(dealFirst,    "?getFirstPlayer@CvDeal@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(dealSecond,   "?getSecondPlayer@CvDeal@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(head1,        "?headFirstTradesNode@CvDeal@@QBEPAV?$CLLNode@UTradeData@@@@XZ");
    CV4_BIND(next1,        "?nextFirstTradesNode@CvDeal@@QBEPAV?$CLLNode@UTradeData@@@@PAV2@@Z");
    CV4_BIND(head2,        "?headSecondTradesNode@CvDeal@@QBEPAV?$CLLNode@UTradeData@@@@XZ");
    CV4_BIND(next2,        "?nextSecondTradesNode@CvDeal@@QBEPAV?$CLLNode@UTradeData@@@@PAV2@@Z");
    CV4_BIND(cancelable,   "?isCancelable@CvDeal@@QAE_NW4PlayerTypes@@PAVCvWString@@@Z");
    CV4_BIND(kill,         "?kill@CvDeal@@QAEX_N@Z");
    CV4_BIND_IF(annual,       "?isAnnual@CvDeal@@SA_NW4TradeableItems@@@Z");
    CV4_BIND(dual,         "?isDual@CvDeal@@SA_NW4TradeableItems@@_N@Z");
    CV4_BIND(endsWar,      "?isEndWar@CvDeal@@SA_NW4TradeableItems@@@Z");
    CV4_BIND(gold,         "?isGold@CvDeal@@SA_NW4TradeableItems@@@Z");
    CV4_BIND(hasData,      "?hasData@CvDeal@@SA_NW4TradeableItems@@@Z");
    CV4_BIND(tribute,      "?isVassalTributeDeal@CvDeal@@SA_NPBV?$CLinkList@UTradeData@@@@@Z");
    CV4_BIND(peaceItem,    "?getPeaceItem@CvDeal@@SA?AW4TradeableItems@@XZ");
    CV4_BIND(goldTurnItem, "?getGoldPerTurnItem@CvDeal@@SA?AW4TradeableItems@@XZ");
    CV4_BIND(who,          "?getWhoTalkingTo@CvDiploParameters@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(said,         "?getDiploComment@CvDiploParameters@@QBE?AW4DiploCommentTypes@@XZ");
    CV4_BIND(data,         "?getData@CvDiploParameters@@QBEHXZ");
    CV4_BIND(aiContact,    "?getAIContact@CvDiploParameters@@QBE_NXZ");
    CV4_BIND(ours,         "?getOurOfferList@CvDiploParameters@@QBEABV?$CLinkList@UTradeData@@@@XZ");
    CV4_BIND(theirs,       "?getTheirOfferList@CvDiploParameters@@QBEABV?$CLinkList@UTradeData@@@@XZ");
    CV4_BIND_IF(args,         "?getDiploCommentArgs@CvDiploParameters@@QBEABV?$vector@VFVariable@@V?$allocator@VFVariable@@@std@@@std@@XZ");
    if (!d.firstDeal || !d.nextDeal) {
        d.firstDeal = d.nextDeal = 0;
        CV4_BIND(dealsEnd, "?getIndexAfterLastDeal@CvGame@@QAEHXZ");
    }
#undef CV4_BIND
#undef CV4_BIND_IF
    d.maxGoldTurnFn = *(void**)&d.maxGoldTurn; d.maxGoldFn = *(void**)&d.maxGold;
    return d.ok;
}

/* The deals of the game one after another. Caveman2Cosmos does not export the
 * two functions for it, but gives a deal by its place as well as by its number. */
inline void* nextDeal(int& it, bool first)
{
    Dll& d = dll();
    if (d.firstDeal) return first ? d.firstDeal(d.game, &it, false) : d.nextDeal(d.game, &it, false);
    if (first) it = 0;
    for (const int end = d.dealsEnd(d.game); it < end;)
        if (void* k = d.deal(d.game, it++)) return k;
    return 0;
}
/* Something that goes on for as long as the deal does. Where the DLL does not
 * tell: a deal that is kept is kept for such things, or it is a peace treaty. */
inline bool annual(int type) { Dll& d = dll(); return d.annual ? d.annual(type) : type != d.peaceItem(); }
/* What fills the gaps in a comment. If the DLL has no function for it, it is
 * found behind the second list of the request: the public class says how far. */
struct AfterLists { bool a, b, c; int data; bool e, f, g; CvWString chat; std::vector<Var> args; };
inline const std::vector<Var>& commentArgs(const void* params)
{
    Dll& d = dll();
    if (d.args) return d.args(params);
    return ((const AfterLists*)(&d.theirs(params) + 1))->args;
}

/* One call from the script: arguments in, text out. */
struct Call { std::string verb; int a, b, c; std::wstring out; };

inline void say(Call& c, int n) { wchar_t b[16]; _snwprintf(b, 16, L"%d", n); c.out = b; }

/* Any of these may meet a fault in the DLL; it must not end the game. The
 * objects live in fn, so that this function has none to destroy. */
template <class T> inline bool guarded(const char* what, void (*fn)(T&), T& arg)
{
    __try { fn(arg); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[diplo] %s RAISED 0x%08lx\n", what, GetExceptionCode());
        return false;
    }
}

/* Three functions of the AI are virtual and not exported. Their places in the
 * table are known from two exported neighbours, 'at' being the first of them. */
enum { WILLING = -41, CONSIDER = -35, COUNTER = -34 };
inline void* aiFn(void* player, int which)
{
    void** table = *(void***)player;
    static int at = -1;
    if (at < 0)
        for (int i = 41; i < 1200; ++i)
            if (table[i] == dll().maxGoldTurnFn && table[i + 1] == dll().maxGoldFn) { at = i; break; }
    if (at < 0) { fprintf(stderr, "[diplo] the AI's functions are not where they should be\n"); return 0; }
    return table[at + which];
}
/* CV4_DIPLO_TEST=1: every leader listens, and a script may make one call on us. */
inline bool testing() { static const bool on = getenv("CV4_DIPLO_TEST") != 0; return on; }
inline bool willing()
{
    if (testing()) return true;
    void* p = dll().player(st().who);
    bool (__thiscall *f)(const void*, int);
    *(void**)&f = aiFn(p, WILLING);
    return f && f(p, st().me);
}

inline bool atWar()
{
    Dll& d = dll();
    return d.atWar(d.team(d.teamOf(d.player(st().who))), d.teamOf(d.player(st().me)));
}
inline bool same(const TradeData& a, const TradeData& b)
{
    const int t = (int)a.m_eItemType;
    return a.m_eItemType == b.m_eItemType && (dll().gold(t) || !dll().hasData(t) || a.m_iData == b.m_iData);
}
inline Good* find(Goods& l, const TradeData& t)
{
    for (Good* n = l.head(); n; n = l.next(n)) if (same(n->m_data, t)) return n;
    return 0;
}
inline Good* nth(Goods& l, int i)
{
    Good* n = l.head();
    while (n && i-- > 0) n = l.next(n);
    return n;
}
inline void put(int side, const TradeData& t)
{
    Side& s = st().side[side];
    if (Good* n = find(s.have, t)) n->m_data.m_bOffering = true;
    if (!find(s.offer, t)) { s.offer.insertAtEnd(t); s.deals.push_back(-1); }
}
inline void take(int side, const TradeData& t)
{
    Side& s = st().side[side];
    if (Good* n = find(s.have, t)) n->m_data.m_bOffering = false;
    int i = 0;
    for (Good* n = s.offer.head(); n; n = s.offer.next(n), ++i)
        if (same(n->m_data, t)) {
            s.offer.deleteNode(n);
            if (i < (int)s.deals.size()) s.deals.erase(s.deals.begin() + i);
            return;
        }
}
inline bool denied(int side, const TradeData& t)
{
    State& s = st();
    return dll().denial(dll().player(s.side[side].player), s.side[1 - side].player, t) != NO_DENIAL;
}
/* What can be had depends on what is on the table already. */
inline void refreshGoods()
{
    State& s = st();
    for (int i = 0; i < 2; ++i)
        dll().update(dll().player(s.side[i].player), s.side[1 - i].player, s.side[i].have, s.side[i].offer, s.side[1 - i].offer);
}
/* In a war nothing changes hands without peace: put it on the table too. */
inline bool peaceIncluded()
{
    State& s = st();
    if (!atWar()) return true;
    for (int i = 0; i < 2; ++i)
        for (Good* n = s.side[i].offer.head(); n; n = s.side[i].offer.next(n))
            if (dll().endsWar((int)n->m_data.m_eItemType)) return true;
    TradeData t;
    t.m_eItemType = (TradeableItems)dll().peaceItem(); t.m_iData = 0; t.m_bOffering = t.m_bHidden = false;
    for (int i = 0; i < 2; ++i) {
        Good* n = find(s.side[i].have, t);
        if (!n || n->m_data.m_bHidden || denied(i, t)) return false;
    }
    put(0, t); put(1, t);
    return true;
}
inline bool gives(int side)
{
    Goods& l = st().side[side].offer;
    for (Good* n = l.head(); n; n = l.next(n)) if ((int)n->m_data.m_eItemType != dll().peaceItem()) return true;
    return false;
}
inline void clearTable()
{
    State& s = st();
    for (int i = 0; i < 2; ++i) {
        for (Good* n = s.side[i].have.head(); n; n = s.side[i].have.next(n)) n->m_data.m_bOffering = false;
        s.side[i].offer.clear(); s.side[i].deals.clear();
    }
}
inline bool betweenUs(const void* deal)
{
    const int a = dll().dealFirst(deal), b = dll().dealSecond(deal);
    return (a == st().who && b == st().me) || (a == st().me && b == st().who);
}
inline void startTrade(bool current)
{
    Dll& d = dll(); State& s = st();
    for (int i = 0; i < 2; ++i) {
        s.side[i].have.clear(); s.side[i].offer.clear(); s.side[i].deals.clear();
        d.table(d.player(s.side[i].player), s.side[1 - i].player, s.side[i].have);
    }
    s.trade = true;
    int it = 0;
    if (current) for (void* k = nextDeal(it, true); k; k = nextDeal(it, false)) {
        if (!betweenUs(k)) continue;
        const int first = d.dealFirst(k) == s.who ? 0 : 1;
        for (Good* n = d.head1(k); n; n = d.next1(k, n)) { s.side[first].offer.insertAtEnd(n->m_data); s.side[first].deals.push_back(d.dealId(k)); }
        for (Good* n = d.head2(k); n; n = d.next2(k, n)) { s.side[1 - first].offer.insertAtEnd(n->m_data); s.side[1 - first].deals.push_back(d.dealId(k)); }
    }
    refreshGoods();
}
/* The offer that came with the request. False if it no longer holds. */
inline bool loadOffer()
{
    Dll& d = dll(); State& s = st();
    startTrade(false);
    for (int i = 1; i >= 0; --i) {
        const Goods& l = i ? d.ours(s.params) : d.theirs(s.params);
        for (Good* n = l.head(); n; n = l.next(n)) {
            if (!d.canTrade(d.player(s.side[i].player), s.side[1 - i].player, n->m_data, false)) return false;
            put(i, n->m_data);
        }
    }
    if (!peaceIncluded()) return false;
    refreshGoods();
    return true;
}
/* A click on something in a leader's list: "ok", "no", "peace", or "gold max perTurn"
 * when an amount is wanted first. */
inline void addGood(Call& c)
{
    Dll& d = dll(); State& s = st();
    c.out = L"no";
    Good* n = c.a == 0 || c.a == 1 ? nth(s.side[c.a].have, c.b) : 0;
    if (!n || n->m_data.m_bHidden) return;
    TradeData t = n->m_data;
    const int type = (int)t.m_eItemType;
    if (d.gold(type) && c.c <= 0) {
        const bool turn = type == d.goldTurnItem();
        const void* p = d.player(s.side[c.a].player);
        wchar_t b[48];
        _snwprintf(b, 48, L"gold %d %d", (turn ? d.maxGoldTurn : d.maxGold)(p, s.side[1 - c.a].player), turn ? 1 : 0);
        c.out = b;
        return;
    }
    if (denied(c.a, t)) return;
    if (d.dual(type, false) && denied(1 - c.a, t)) return;
    if (atWar()) {
        const bool goods = type != d.peaceItem();
        if ((gives(0) || (c.a == 0 && goods)) && (gives(1) || (c.a == 1 && goods))) { c.out = L"peace"; return; }
        if (!d.endsWar(type) && !peaceIncluded()) return;
    }
    if (d.gold(type)) t.m_iData = c.c;
    if (d.dual(type, false)) {
        Good* o = find(s.side[1 - c.a].have, t);
        if (!o) return;
        put(1 - c.a, o->m_data);
    }
    put(c.a, t);
    refreshGoods();
    c.out = L"ok";
}
inline void removeGood(Call& c)
{
    State& s = st();
    c.out = L"no";
    Good* n = c.a == 0 || c.a == 1 ? nth(s.side[c.a].offer, c.b) : 0;
    if (!n) return;
    const TradeData t = n->m_data;
    if (dll().dual((int)t.m_eItemType, false)) take(1 - c.a, t);
    take(c.a, t);
    refreshGoods();
    c.out = L"ok";
}
/* "side \3 list \3 index \3 type \3 data \3 denied \3 deal \3 icon \3 text", split by \2.
 * list 0: could be offered, 1: on the table. */
inline void listGoods(Call& c)
{
    Dll& d = dll(); State& s = st();
    if (!s.trade) return;
    for (int i = 0; i < 2; ++i) for (int offer = 0; offer < 2; ++offer) {
        Goods& l = offer ? s.side[i].offer : s.side[i].have;
        int at = 0;
        for (Good* n = l.head(); n; n = l.next(n), ++at) {
            const TradeData& t = n->m_data;
            if (!offer && (t.m_bHidden || t.m_bOffering)) continue;
            CvWString text; CvString icon;
            /* For what is on the table the DLL wants the two the other way round. */
            const int from = s.side[offer ? 1 - i : i].player, to = s.side[offer ? i : 1 - i].player;
            const int deal = offer && at < (int)s.side[i].deals.size() ? s.side[i].deals[at] : -1;
            if (!d.label(d.player(from), to, offer != 0, deal >= 0, t, text, icon)) continue;
            wchar_t b[96];
            _snwprintf(b, 96, L"%ls%d\x3%d\x3%d\x3%d\x3%d\x3%d\x3%d\x3", c.out.empty() ? L"" : L"\x2", i, offer, at,
                       (int)t.m_eItemType, t.m_iData, !offer && denied(i, t) ? 1 : 0, deal);
            c.out += b;
            const char* p = icon.c_str();
            for (; p && *p; ++p) c.out += (wchar_t)(unsigned char)*p;
            c.out += L'\x3';
            c.out += text.c_str();
        }
    }
}
inline void counter(Call& c)
{
    State& s = st();
    void* p = dll().player(s.who);
    bool (__thiscall *f)(const void*, int, const Goods*, const Goods*, const Goods*, const Goods*, Goods*, Goods*);
    *(void**)&f = aiFn(p, COUNTER);
    Goods add[2];
    say(c, 0);
    if (!f || !f(p, s.me, &s.side[1].offer, &s.side[0].offer, &s.side[1].have, &s.side[0].have, &add[1], &add[0])) return;
    for (int i = 0; i < 2; ++i) for (Good* n = add[i].head(); n; n = add[i].next(n)) {
        put(i, n->m_data);
        /* The AI forgets that some things take both sides. */
        if (dll().dual((int)n->m_data.m_eItemType, false)) put(1 - i, n->m_data);
    }
    refreshGoods();
    say(c, 1);
}
inline void implement()
{
    State& s = st();
    dll().implement(dll().game, s.me, s.who, &s.side[1].offer, &s.side[0].offer, false);
}
inline void consider(Call& c)
{
    State& s = st();
    void* p = dll().player(s.who);
    bool (__thiscall *f)(const void*, int, const Goods*, const Goods*, int);
    *(void**)&f = aiFn(p, CONSIDER);
    const bool yes = f && f(p, s.me, &s.side[1].offer, &s.side[0].offer, 1);
    if (yes) implement();
    say(c, yes ? 1 : 0);
}
/* "who me comment ai data ours theirs", then \3 and an argument of the comment each. */
inline void info(Call& c)
{
    Dll& d = dll(); State& s = st();
    wchar_t b[128];
    _snwprintf(b, 128, L"%d %d %d %d %d %d %d", s.who, s.me, d.said(s.params), d.aiContact(s.params) ? 1 : 0, d.data(s.params),
               d.ours(s.params).getLength(), d.theirs(s.params).getLength());
    c.out = b;
    const std::vector<Var>& v = commentArgs(s.params);
    for (size_t i = 0; i < v.size(); ++i) {
        c.out += L'\x3';
        if (v[i].type == 10) { c.out += L's'; if (v[i].w) c.out += v[i].w; }
        else if (v[i].type == 9) { c.out += L's'; for (const char* p = v[i].s; p && *p; ++p) c.out += (wchar_t)(unsigned char)*p; }
        else { _snwprintf(b, 128, L"i%d", v[i].i); c.out += b; }
    }
}
struct Deletable { virtual ~Deletable() {} };
inline void close()
{
    State& s = st();
    void* p = s.params;
    s.params = 0; s.trade = s.end = s.again = false;
    clearTable();
    s.side[0].have.clear(); s.side[1].have.clear();
    delete (Deletable*)p;                   /* its destructor is the DLL's */
}

/* Tests only. "test_item side type data" puts something into the request,
 * "test_call who comment data" sends it. */
inline void test(Call& c)
{
    static Goods lists[2];
    if (c.verb == "test_item") {
        TradeData t;
        t.m_eItemType = (TradeableItems)c.b; t.m_iData = c.c; t.m_bOffering = t.m_bHidden = false;
        if (c.a == 0 || c.a == 1) lists[c.a].insertAtEnd(t);
        return;
    }
    HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
    void (__thiscall *make)(void*, int); void (__thiscall *said)(void*, int, CvWString, int, int);
    void (__thiscall *ai)(void*, bool); void (__thiscall *data)(void*, int);
    void (__thiscall *ours)(void*, const Goods&); void (__thiscall *theirs)(void*, const Goods&);
    *(void**)&make   = (void*)cv4::proc(h, "??0CvDiploParameters@@QAE@W4PlayerTypes@@@Z");
    *(void**)&said   = (void*)cv4::proc(h, "?setDiploComment@CvDiploParameters@@QAEXW4DiploCommentTypes@@VCvWString@@HH@Z");
    *(void**)&ai     = (void*)cv4::proc(h, "?setAIContact@CvDiploParameters@@QAEX_N@Z");
    *(void**)&data   = (void*)cv4::proc(h, "?setData@CvDiploParameters@@QAEXH@Z");
    *(void**)&ours   = (void*)cv4::proc(h, "?setOurOfferList@CvDiploParameters@@QAEXABV?$CLinkList@UTradeData@@@@@Z");
    *(void**)&theirs = (void*)cv4::proc(h, "?setTheirOfferList@CvDiploParameters@@QAEXABV?$CLinkList@UTradeData@@@@@Z");
    if (!make || !said || !ai || !data || !ours || !theirs) { c.out = L"missing"; return; }
    void* p = operator new(512);
    memset(p, 0, 512);
    make(p, c.a); said(p, c.b, CvWString(L"SOMEBODY"), 2147483647, 2147483647);
    ai(p, true); data(p, c.c); ours(p, lists[1]); theirs(p, lists[0]);
    lists[0].clear(); lists[1].clear();
    dll().add(dll().player(dll().activePlayer(dll().game)), p);
    c.out = L"sent";
}

inline void run(Call& c)
{
    Dll& d = dll(); State& s = st();
    const std::string& v = c.verb;
    if (d.ok && testing() && v.compare(0, 5, "test_") == 0) { test(c); return; }
    if (v == "wait") { unread() = c.a; return; }
    if (v == "on") { say(c, active()); return; }
    if (!d.ok || !active()) return;
    if (v == "info") info(c);
    else if (v == "willing")   say(c, willing());
    else if (v == "greeting")  say(c, d.greeting(d.player(s.who), s.me));
    else if (v == "event")     d.event(d.player(s.who), c.a, s.me, c.b, c.c);
    else if (v == "said")      d.comment(d.game, c.a);
    else if (v == "load")      say(c, loadOffer());
    else if (v == "start")     startTrade(c.a != 0);
    else if (v == "stop")      { clearTable(); s.trade = false; }
    else if (v == "clear")     { clearTable(); refreshGoods(); }
    else if (v == "goods")     listGoods(c);
    else if (v == "add")       addGood(c);
    else if (v == "remove")    removeGood(c);
    else if (v == "consider")  consider(c);
    else if (v == "implement") implement();
    else if (v == "counter")   counter(c);
    else if (v == "count")     say(c, c.a == 0 || c.a == 1 ? s.side[c.a].offer.getLength() : 0);
    else if (v == "war")       say(c, atWar());
    else if (v == "tribute")   say(c, s.side[1].offer.getLength() == 0 && d.tribute(&s.side[0].offer));
    else if (v == "annual") {
        int it = 0; bool yes = false;
        for (void* k = nextDeal(it, true); k && !yes; k = nextDeal(it, false)) if (betweenUs(k)) {
            for (Good* n = d.head1(k); n; n = d.next1(k, n)) yes = yes || annual((int)n->m_data.m_eItemType);
            for (Good* n = d.head2(k); n; n = d.next2(k, n)) yes = yes || annual((int)n->m_data.m_eItemType);
        }
        say(c, yes);
    }
    else if (v == "cancelable") {
        void* k = d.deal(d.game, c.a);
        CvWString why;
        say(c, k && d.cancelable(k, s.me, &why));
        if (c.out == L"0") c.out += why.c_str();        /* "0" and the reason */
    }
    else if (v == "header") { CvWString t; d.header(d.textMgr(), t, s.who, s.me, true); c.out = t.c_str(); }
    else if (v == "close") close();
    else fprintf(stderr, "[diplo] unknown request %s\n", v.c_str());
}

/* The next request to talk, taken from the player's list. True: open it. */
inline void openNext(Call& c)
{
    Dll& d = dll(); State& s = st();
    say(c, 0);
    const int me = d.activePlayer(d.game);
    if (me < 0) return;
    void* p = d.pop(d.player(me));
    if (!p) return;
    const int who = d.who(p);
    if (who < 0 || who == me || !d.alive(d.player(who))) { delete (Deletable*)p; return; }
    s.params = p; s.who = who; s.me = me;
    s.side[0].player = who; s.side[1].player = me;
    s.trade = s.end = s.again = false;
    fprintf(stderr, "[diplo] talking to player %d, comment %d\n", who, d.said(p));
    say(c, 1);
}
inline bool next()
{
    if (!dll().ok || active() || unread() > 0) return false;
    Call c;
    return guarded("opening", openNext, c) && c.out == L"1";
}

/* ── what the DLL asks of the EXE ── */
struct Request { int a, b, c, d; void *p, *q; };
inline void queueFn(Request& r)
{
    void* p = dll().player(r.a);
    if (dll().alive(p)) dll().add(p, r.p); else delete (Deletable*)r.p;
}
inline void queue(void* params, int player)
{
    if (!params) return;
    if (!dll().ok || player != dll().activePlayer(dll().game)) { delete (Deletable*)params; return; }
    Request r = { player, 0, 0, 0, params, 0 };
    guarded("queueing", queueFn, r);
}
inline void eventFn(Request& r) { dll().event(dll().player(r.a), r.b, dll().activePlayer(dll().game), r.c, r.d); }
inline void sendEvent(int who, int event, int a, int b)
{
    Request r = { who, event, a, b, 0, 0 };
    if (dll().ok && who >= 0) guarded("an event", eventFn, r);
}
inline void implementFn(Request& r) { dll().implement(dll().game, dll().activePlayer(dll().game), r.a, (Goods*)r.p, (Goods*)r.q, false); }
inline void sendImplement(int who, Goods* ours, Goods* theirs)
{
    Request r = { who, 0, 0, 0, ours, theirs };
    if (dll().ok && who >= 0) guarded("a deal", implementFn, r);
}
inline void killFn(Request& r) { if (void* k = dll().deal(dll().game, r.a)) dll().kill(k, true); }
inline void sendKill(int id, bool talking)
{
    Request r = { id, 0, 0, 0, 0, 0 };
    if (!dll().ok) return;
    guarded("cancelling a deal", killFn, r);
    if (talking && active()) st().again = true;
}

} /* namespace cv4diplo */
