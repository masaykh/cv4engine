/* Cv4LiveInterface.h — the parts of the retail EXE's CvInterface that the mod
 * DLL reads back: which units are selected, the interface mode, and the
 * end-turn state.
 *
 * The generated IPC stub answers "nothing" to all of these, so the DLL never
 * offered a command and never carried one out. The selection lives here, in
 * the host, because the DLL asks for it synchronously and wants real pointers.
 * It is kept as player/unit ids: a CvUnit* goes stale when the unit dies.
 *
 * Commands take the same path as in retail: the DLL builds a CvMessageData and
 * hands it to gDLL->sendMessageData(). In single player that is a loopback;
 * Cv4UtilityFacade queues it and pumpMessages() executes it between ticks.
 */
#ifndef CV4_LIVE_INTERFACE_H
#define CV4_LIVE_INTERFACE_H

#include "Cv4DllProc.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "cv4_iface_defaults.h"
#include "cv4_pyshim.h"
#include "Cv4SaveRequests.h"
#include "Cv4Replays.h"
#include "Cv4Sounds.h"
#include "Cv4Diplomacy.h"
#include "Cv4PythonFacade.h"
#include "CvPopupReturn.h"
#include "CvPopupInfo.h"
#include "cv4_gamesetup.h"
#include "FAStarNode.h"

extern "C" bool cv4_util_find_map_script(const char* name, char* out, unsigned outsz);

namespace cv4live {

/* The DLL's own functions, resolved from its export table. */
struct Dll
{
    void* game;
    void* (__cdecl    *player)(int);                                   /* CvPlayerAI& by id */
    CvUnit* (__thiscall *unit)(const void*, int);
    int   (__thiscall *unitId)(const CvUnit*);
    int   (__thiscall *unitOwner)(const CvUnit*);
    CvPlot* (__thiscall *unitPlot)(const CvUnit*);
    CvSelectionGroup* (__thiscall *unitGroup)(const CvUnit*);
    int   (__thiscall *groupSize)(const CvSelectionGroup*);
    bool  (__thiscall *groupMode)(CvSelectionGroup*, int);
    int   (__thiscall *activePlayer)(const void*);
    CvPopupInfo* (__thiscall *playerPopup)(void*);
    bool  (__thiscall *canHandle)(const void*, int, CvPlot*, bool, bool);
    void  (__thiscall *plotUnits)(const void*, const CvPlot*, std::vector<CvUnit*>&);
    void  (__thiscall *selectUnit)(const void*, CvUnit*, bool, bool, bool);
    void  (__thiscall *selectGroup)(const void*, CvUnit*, bool, bool, bool);
    void* (__cdecl    *widgets)();                                     /* CvDLLWidgetData& */
    bool  (__thiscall *widgetExec)(void*, CvWidgetDataStruct&);
    void  (__thiscall *widgetHelp)(void*, void* /*CvWStringBuffer&*/, CvWidgetDataStruct&);
    bool  (__thiscall *readyUnit)(const void*, bool);
    bool  (__thiscall *turnActive)(const void*);
    bool  (__thiscall *human)(void*);              /* CvPlayer::isHuman: false for the user's own side while the game plays itself */
    void* (__cdecl    *popups)();                                      /* CvDLLButtonPopup& */
    bool  (__thiscall *popupLaunch)(void*, CvPopup*, CvPopupInfo*);
    void  (__thiscall *popupFocus)(void*, CvPopup*, CvPopupInfo*);
    void  (__thiscall *popupAnswer)(void*, CvPopup*, PopupReturn*, CvPopupInfo*);
    int   (__thiscall *popupKind)(const CvPopupInfo*);
    void* (__cdecl    *textMgr)();                                     /* CvGameTextMgr& */
    void  (__thiscall *plotHelp)(void*, CvPlot*, CvCity*, CvPlot*, bool, void* /*CvWStringBuffer&*/);
    CvPlot* (__thiscall *mapPlot)(const void*, int, int);
    void* (__thiscall *getMap)(void*);
    void* globals;
    CvCity* (__thiscall *city)(const void*, int);
    void* (__thiscall *infoNew)(void*, int, int, int, int, int, bool, bool);
    void  (__thiscall *infoText)(void*, const wchar_t*);
    void  (__thiscall *infoFocus)(void*, const char*);
    void  (__thiscall *infoClicked)(void*, const char*);
    void  (__thiscall *infoModule)(void*, const char*);
    void  (__thiscall *infoButton)(void*, const wchar_t*, const char*);
    /* OrderData getOrderData(int): the struct comes back through a hidden pointer. */
    void* (__thiscall *cityOrder)(const CvCity*, OrderData* out, int);
    int   (__thiscall *cityOrders)(const CvCity*);
    int   (__thiscall *cityId)(const CvCity*);
    int   (__thiscall *cityOwner)(const CvCity*);
    void  (__thiscall *cityPlot)(const void*, CvCity*, CvPlot*, bool, bool, bool);
    void  (__thiscall *cityPlotRight)(const void*, CvCity*, CvPlot*, bool, bool, bool);
    bool ok;
};
inline Dll& dll() { static Dll d; return d; }

/* `game` is the CvGame instance. False (and a log line) if an export is missing. */
inline bool bind(HMODULE h, void* game)
{
    Dll& d = dll();
    d.game = game;
    d.ok = game != 0;
#define CV4_BIND(field, name) \
    do { *(void**)&d.field = (void*)cv4::proc(h, name); \
         if (!d.field) { d.ok = false; fprintf(stderr, "[ui] DLL export missing: %s\n", name); } } while (0)
    CV4_BIND(player,      "?getPlayerNonInl@CvPlayerAI@@SAAAV1@W4PlayerTypes@@@Z");
    CV4_BIND(unit,        "?getUnit@CvPlayer@@QBEPAVCvUnit@@H@Z");
    CV4_BIND(unitId,      "?getID@CvUnit@@QBEHXZ");
    CV4_BIND(unitOwner,   "?getOwner@CvUnit@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(unitPlot,    "?plot@CvUnit@@QBEPAVCvPlot@@XZ");
    CV4_BIND(unitGroup,   "?getGroup@CvUnit@@QBEPAVCvSelectionGroup@@XZ");
    CV4_BIND(groupSize,   "?getNumUnits@CvSelectionGroup@@QBEHXZ");
    CV4_BIND(groupMode,   "?canDoInterfaceMode@CvSelectionGroup@@QAE_NW4InterfaceModeTypes@@@Z");
    CV4_BIND(playerPopup, "?popFrontPopup@CvPlayer@@QAEPAVCvPopupInfo@@XZ");
    CV4_BIND(activePlayer,"?getActivePlayer@CvGame@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(canHandle,   "?canHandleAction@CvGame@@QBE_NHPAVCvPlot@@_N1@Z");
    CV4_BIND(plotUnits,   "?getPlotUnits@CvGame@@QBEXPBVCvPlot@@AAV?$vector@PAVCvUnit@@V?$allocator@PAVCvUnit@@@std@@@std@@@Z");
    CV4_BIND(selectUnit,  "?selectUnit@CvGame@@QBEXPAVCvUnit@@_N11@Z");
    CV4_BIND(selectGroup, "?selectGroup@CvGame@@QBEXPAVCvUnit@@_N11@Z");
    CV4_BIND(widgets,     "?getInstance@CvDLLWidgetData@@SAAAV1@XZ");
    CV4_BIND(widgetExec,  "?executeAction@CvDLLWidgetData@@QAE_NAAUCvWidgetDataStruct@@@Z");
    CV4_BIND(widgetHelp,  "?parseHelp@CvDLLWidgetData@@QAEXAAVCvWStringBuffer@@AAUCvWidgetDataStruct@@@Z");
    CV4_BIND(readyUnit,   "?hasReadyUnit@CvPlayer@@QBE_N_N@Z");
    CV4_BIND(turnActive,  "?isTurnActive@CvPlayer@@QBE_NXZ");
    *(void**)&d.human = (void*)cv4::proc(h, "?isHuman@CvPlayer@@QBE_NXZ");
    CV4_BIND(popups,      "?getInstance@CvDLLButtonPopup@@SAAAV1@XZ");
    CV4_BIND(popupLaunch, "?launchButtonPopup@CvDLLButtonPopup@@QAE_NPAVCvPopup@@AAVCvPopupInfo@@@Z");
    CV4_BIND(popupFocus,  "?OnFocus@CvDLLButtonPopup@@UAEXPAVCvPopup@@AAVCvPopupInfo@@@Z");
    CV4_BIND(popupAnswer, "?OnOkClicked@CvDLLButtonPopup@@UAEXPAVCvPopup@@PAVPopupReturn@@AAVCvPopupInfo@@@Z");
    CV4_BIND(popupKind,   "?getButtonPopupType@CvPopupInfo@@QBE?AW4ButtonPopupTypes@@XZ");
    CV4_BIND(textMgr,     "?GetInstance@CvGameTextMgr@@SAAAV1@XZ");
    CV4_BIND(plotHelp,    "?getPlotHelp@CvGameTextMgr@@QAEXPAVCvPlot@@PAVCvCity@@0_NAAVCvWStringBuffer@@@Z");
    CV4_BIND(mapPlot,     "?plot@CvMap@@QBEPAVCvPlot@@HH@Z");
    CV4_BIND(getMap,      "?getMap@CvGlobals@@QAEAAVCvMap@@XZ");
    CV4_BIND(city,        "?getCity@CvPlayer@@QBEPAVCvCity@@H@Z");
    CV4_BIND(cityOrder,   "?getOrderData@CvCity@@QBE?AUOrderData@@H@Z");
    CV4_BIND(cityOrders,  "?getNumOrdersQueued@CvCity@@QBEHXZ");
    CV4_BIND(infoNew,     "??0CvPopupInfo@@QAE@W4ButtonPopupTypes@@HHHH_N1@Z");
    CV4_BIND(infoText,    "?setText@CvPopupInfo@@QAEXPBG@Z");
    CV4_BIND(infoFocus,   "?setOnFocusPythonCallback@CvPopupInfo@@QAEXPBD@Z");
    CV4_BIND(infoClicked, "?setOnClickedPythonCallback@CvPopupInfo@@QAEXPBD@Z");
    CV4_BIND(infoModule,  "?setPythonModule@CvPopupInfo@@QAEXPBD@Z");
    CV4_BIND(infoButton,  "?addPythonButton@CvPopupInfo@@QAEXPBGPBD@Z");
    CV4_BIND(cityId,      "?getID@CvCity@@QBEHXZ");
    CV4_BIND(cityOwner,   "?getOwner@CvCity@@QBE?AW4PlayerTypes@@XZ");
    CV4_BIND(cityPlot,    "?handleCityScreenPlotPicked@CvGame@@QBEXPAVCvCity@@PAVCvPlot@@_N22@Z");
    CV4_BIND(cityPlotRight,"?handleCityScreenPlotRightPicked@CvGame@@QBEXPAVCvCity@@PAVCvPlot@@_N22@Z");
    typedef void* (__cdecl *GlobalsFn)();
    GlobalsFn g = (GlobalsFn)cv4::proc(h, "?getInstance@CvGlobals@@SAAAV1@XZ");
    d.globals = g ? g() : 0;
    if (!d.globals) { d.ok = false; fprintf(stderr, "[ui] CvGlobals::getInstance missing\n"); }
#undef CV4_BIND
    return d.ok;
}

inline CvUnit* unitAt(int owner, int id)
{
    Dll& d = dll();
    if (!d.ok || owner < 0 || id < 0) return 0;
    void* p = d.player(owner);
    return p ? d.unit(p, id) : 0;
}

} /* namespace cv4live */

/* A pop-up window as the DLL describes it through the popup*() calls. The DLL
 * only ever passes the CvPopup pointer around; this is what it points to. */
struct Cv4Popup
{
    struct Item {
        char kind;               /* t title, x text, b button, s separator, i picture, e edit, c check box, r radio button */
        int id, widget, d1, d2, just;
        bool on;
        std::wstring text; std::string icon;
    };
    CvPopupInfo* info; int serial, escape;   /* escape: the item the Escape key stands for */
    bool ok, launched, cancelled;
    int state, type;             /* PopupStates and PopupEventTypes of the DLL: where the original puts it */
    std::vector<Item> items;

    explicit Cv4Popup(CvPopupInfo* i) : info(i), serial(0), escape(-1), ok(false), launched(false), cancelled(false), state(0), type(0) {}
    Item& add(char kind)
    {
        Item it; it.kind = kind; it.id = it.widget = it.d1 = it.d2 = -1; it.just = 1; it.on = true;
        items.push_back(it);
        return items.back();
    }
    static Cv4Popup& of(CvPopup* p) { return *(Cv4Popup*)p; }
};

namespace cv4live {
/* The DLL allocated it and its destructor is virtual: this runs in the DLL. */
struct Deletable { virtual ~Deletable() {} };
inline void freeInfo(CvPopupInfo* i) { delete (Deletable*)i; }

/* SEH wrappers: no C++ objects with destructors may live in these. */
inline bool launchRaw(Cv4Popup* p)
{
    __try {
        Dll& d = dll();
        if (!d.popupLaunch(d.popups(), (CvPopup*)p, p->info)) return false;
        d.popupFocus(d.popups(), (CvPopup*)p, p->info);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[popup] building one RAISED 0x%08lx\n", GetExceptionCode());
        return false;
    }
}
inline void focusRaw(Cv4Popup* p)
{
    __try { dll().popupFocus(dll().popups(), (CvPopup*)p, p->info); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[popup] checking one RAISED 0x%08lx\n", GetExceptionCode());
    }
}
inline void answerRaw(Cv4Popup* p, PopupReturn* r)
{
    __try { dll().popupAnswer(dll().popups(), (CvPopup*)p, r, p->info); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[popup] the answer RAISED 0x%08lx\n", GetExceptionCode());
    }
}
} /* namespace cv4live */

class Cv4LiveInterface : public Cv4InterfaceDefault
{
public:
    explicit Cv4LiveInterface(cv4_ipc_conn* c)
        : m_mode(INTERFACEMODE_SELECTION), m_dirty(true),
          m_endTurnMsg(false), m_hasMoved(false), m_forcePopup(false),
          m_endTurnCounter(0), m_cycleCounter(0), m_popup(0), m_popupSerial(0),
          m_cityScreen(false), m_tab(0), m_lookCity(-1), m_looks(0), m_battleLook(0), m_combatFocus(false), m_lookX(0), m_lookY(0) {}

    /* ── for the host ── */
    struct Id { int owner, unit; };

    /* Units that still exist, in selection order. */
    std::vector<CvUnit*> units() const
    {
        std::vector<CvUnit*> out;
        for (size_t i = 0; i < m_sel.size(); ++i)
            if (CvUnit* u = cv4live::unitAt(m_sel[i].owner, m_sel[i].unit)) out.push_back(u);
        return out;
    }
    CvUnit* head() const
    {
        for (size_t i = 0; i < m_sel.size(); ++i)
            if (CvUnit* u = cv4live::unitAt(m_sel[i].owner, m_sel[i].unit)) return u;
        return 0;
    }
    bool takeDirty() { bool d = m_dirty; m_dirty = false; return d; }
    /* Between ticks: forget dead units and list nodes the DLL may have held. */
    void sweep()
    {
        for (size_t i = m_sel.size(); i-- > 0; )
            if (!cv4live::unitAt(m_sel[i].owner, m_sel[i].unit)) {
                m_sel.erase(m_sel.begin() + i); changed();
            }
        for (size_t i = m_cities.size(); i-- > 0; )
            if (!cityAt(m_cities[i])) { m_cities.erase(m_cities.begin() + i); changed(); }
        if (m_cities.empty()) m_cityScreen = false;
        for (size_t i = 0; i < m_oldNodes.size(); ++i) delete m_oldNodes[i];
        m_oldNodes.clear();
    }

    /* True while other players take their turns. */
    bool isUnitSelected(int owner, int id) const
    {
        for (size_t i = 0; i < m_sel.size(); ++i)
            if (m_sel[i].owner == owner && m_sel[i].unit == id) return true;
        return false;
    }
    /* The computer plays the person's side too (automatic play): nobody waits for input. */
    bool autoPlaying() const
    {
        cv4live::Dll& d = cv4live::dll();
        void* p = d.ok && d.human && d.game ? d.player(d.activePlayer(d.game)) : 0;
        return p && !d.human(p);   /* CvGame::getAIAutoPlay is not exported */
    }
    bool othersMoving() const
    {
        cv4live::Dll& d = cv4live::dll();
        void* p = d.ok ? d.player(d.activePlayer(d.game)) : 0;
        return p && !d.turnActive(p);
    }

    /* ── questions and commands the DLL routes through us ── */
    /* Asked tens of thousands of times a turn: never worth a trip to the engine.
     * The engine draws its own minimap. */
    virtual bool isCitySelected(CvCity* p) { return !m_cities.empty() && cityIndex(p) >= 0; }
    virtual bool isCitySelection()         { return !m_cities.empty(); }
    virtual bool isCityScreenUp()          { return m_cityScreen; }
    virtual CvCity* getHeadSelectedCity()
    {
        for (size_t i = 0; i < m_cities.size(); ++i) if (CvCity* c = cityAt(m_cities[i])) return c;
        return 0;
    }
    /* Opens the city screen. */
    virtual void selectCity(CvCity* p, bool)
    {
        if (!p) return;
        clearSelectionList();
        clearSelectedCities();
        addSelectedCity(p, false);
        m_cityScreen = true;
    }
    virtual void addSelectedCity(CvCity* p, bool bToggle)
    {
        if (!p) return;
        const int i = cityIndex(p);
        if (i >= 0) { if (bToggle) { m_cities.erase(m_cities.begin() + i); changed(); } return; }
        clearSelectionList();
        cv4live::Dll& d = cv4live::dll();
        Id id = { d.cityOwner(p), d.cityId(p) };
        m_cities.push_back(id);
        changed();
    }
    virtual void clearSelectedCities()
    {
        if (!m_cities.empty()) { m_cities.clear(); changed(); }
        m_cityScreen = false;
    }
    virtual void selectLookAtCity(bool) {}
    virtual CLLNode<IDInfo>* headSelectedCitiesNode()
    {
        if (m_cityNodes.empty())
            for (size_t i = 0; i < m_cities.size(); ++i)
                m_cityNodes.push_back(new CLLNode<IDInfo>(IDInfo((PlayerTypes)m_cities[i].owner, m_cities[i].unit)));
        return m_cityNodes.empty() ? 0 : m_cityNodes[0];
    }
    virtual CLLNode<IDInfo>* nextSelectedCitiesNode(CLLNode<IDInfo>* pNode)
    {
        for (size_t i = 0; i + 1 < m_cityNodes.size(); ++i)
            if (m_cityNodes[i] == pNode) return m_cityNodes[i + 1];
        return 0;
    }
    virtual void setCityTabSelectionRow(CityTabTypes e) { m_tab = (int)e; m_dirty = true; }
    int cityTab() const { return m_tab; }
    /* A pop-up is about this city: the engine turns the camera to it. */
    virtual void lookAtCityOffset(int iCity)
    {
        m_lookCity = iCity; ++m_looks; m_dirty = true;
    }
    /* The camera of a battle. The DLL asks for it just before it adds the battle's
     * mission; the engine turns to it when it shows the battle. */
    virtual bool isFocusedWidget()        { return false; }
    virtual bool isCombatFocus()          { return m_combatFocus; }
    virtual void setCombatFocus(bool b)   { m_combatFocus = b; }
    virtual void releaseLockedCamera()    {}
    virtual void lookAt(NiPoint3, CameraLookAtTypes type, NiPoint3)
    {
        if (type == CAMERALOOKAT_BATTLE) m_battleLook = 1;
        else if (type == CAMERALOOKAT_BATTLE_ZOOM_IN) m_battleLook = 2;
    }
    int takeBattleLook() { const int l = m_battleLook; m_battleLook = 0; return l; }
    void setFilmOpen(bool b) { m_filmOpen = b; m_dirty = true; }
    /* The DLL has chosen a unit for the player: the camera goes there. */
    virtual void lookAtSelectionPlot(bool)
    {
        typedef int (__thiscall *At)(const void*);
        static At px = (At)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getX@CvPlot@@QBEHXZ");
        static At py = (At)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getY@CvPlot@@QBEHXZ");
        CvPlot* p = getSelectionPlot();
        if (!p || !px || !py) return;
        m_lookX = px(p); m_lookY = py(p);
        m_lookCity = -2; ++m_looks; m_dirty = true;
    }
    /* Between ticks: the DLL counts up to when the next waiting unit is due (a turn
     * began, a unit has its orders), the EXE counts down and asks for it. */
    void cycleUnits()
    {
        cv4live::Dll& d = cv4live::dll();
        if (d.ok) {                       /* another player took over: hot seat, or a script (Rhye's) */
            static int last = -1;
            const int now = (int)d.activePlayer(d.game);
            if (last >= 0 && now >= 0 && now != last) { clearSelectionList(); m_cycleCounter = 1; }
            last = now;
        }
        if (m_advanced || Cv4UtilityFacade::editing() || m_cycleCounter <= 0 || !d.ok || !canTalk() || isCityScreenUp()) return;
        if (--m_cycleCounter > 0) return;
        typedef void (__thiscall *Update)(void*);
        static Update update = (Update)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?updateSelectionList@CvGame@@QAEXXZ");
        if (update) update(d.game);
    }
    /* The original asks the DLL with every step whether the user has nothing left to
     * order. The DLL then lets Enter end the turn, sends units with orders for several
     * turns on their way, or ends the turn itself, as the user's options say. */
    void testEndTurn()
    {
        typedef void (__thiscall *Test)(void*);
        typedef bool (__thiscall *Human)(void*);
        typedef bool (__thiscall *HumanAny)(void*, bool);
        static Test test; static Human human; static HumanAny humanAny; static bool looked = false;
        if (!looked) {
            HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
            test = (Test)cv4::proc(h, "?updateTestEndTurn@CvGame@@QAEXXZ");
            human = (Human)cv4::proc(h, "?isHuman@CvPlayer@@QBE_NXZ");
            humanAny = human ? 0 : (HumanAny)cv4::proc(h, "?isHumanPlayer@CvPlayer@@QBE_N_N@Z");
            looked = true;
        }
        cv4live::Dll& d = cv4live::dll();
        if (!test || !d.ok || m_advanced || Cv4UtilityFacade::editing() || !canTalk()) return;
        const int me = (int)d.activePlayer(d.game);
        void* p = me >= 0 ? d.player(me) : 0;
        if (!p || !d.turnActive(p)) return;
        if (human ? !human(p) : humanAny ? !humanAny(p, false) : false) return;     /* the computer plays for the user */
        test(d.game);
    }
    int m_lookX, m_lookY;
    int looks() const { return m_looks; }
    int lookCity() const { return m_lookCity; }
    static CvCity* cityAt(const Id& id)
    {
        cv4live::Dll& d = cv4live::dll();
        void* p = d.ok && id.owner >= 0 ? d.player(id.owner) : 0;
        return p && id.unit >= 0 ? d.city(p, id.unit) : 0;
    }
    int cityIndex(const CvCity* p) const
    {
        if (!p) return -1;
        cv4live::Dll& d = cv4live::dll();
        const int o = d.cityOwner(p), n = d.cityId(p);
        for (size_t i = 0; i < m_cities.size(); ++i)
            if (m_cities[i].owner == o && m_cities[i].unit == n) return (int)i;
        return -1;
    }
    const std::vector<Id>& cities() const { return m_cities; }
    virtual void setMinimapColor(MinimapModeTypes, int, int, ColorTypes, float) {}
    virtual bool canHandleAction(int iAction, CvPlot* pPlot, bool bTestVisible)
    {
        cv4live::Dll& d = cv4live::dll();
        return d.ok && d.canHandle(d.game, iAction, pPlot, bTestVisible, false);
    }
    virtual bool canDoInterfaceMode(InterfaceModeTypes eMode, CvSelectionGroup* pGroup)
    {
        cv4live::Dll& d = cv4live::dll();
        return d.ok && pGroup && eMode != NO_INTERFACEMODE && d.groupMode(pGroup, (int)eMode);
    }

    virtual CvPlot* getSelectionPlot()
    {
        CvUnit* u = head();
        return u ? cv4live::dll().unitPlot(u) : 0;
    }
    virtual CvUnit* getInterfacePlotUnit(const CvPlot* pPlot, int iIndex)
    {
        std::vector<CvUnit*> v;
        plotUnits(pPlot, v);
        return iIndex >= 0 && iIndex < (int)v.size() ? v[iIndex] : 0;
    }
    virtual CvUnit* getSelectionUnit(int iIndex)
    {
        std::vector<CvUnit*> v = units();
        return iIndex >= 0 && iIndex < (int)v.size() ? v[iIndex] : 0;
    }
    virtual CvUnit* getHeadSelectedUnit() { return head(); }
    virtual int     getLengthSelectionList() { return (int)units().size(); }

    /* The DLL holds the rules (whole group or one unit, enraged, blind) and
     * calls back into insertIntoSelectionList(). */
    virtual void selectUnit(CvUnit* pUnit, bool bClear, bool bToggle, bool bSound)
    {
        cv4live::Dll& d = cv4live::dll();
        if (d.ok && pUnit) d.selectUnit(d.game, pUnit, bClear, bToggle, bSound);
    }
    virtual void selectGroup(CvUnit* pUnit, bool bShift, bool bCtrl, bool bAlt)
    {
        cv4live::Dll& d = cv4live::dll();
        if (d.ok && pUnit) d.selectGroup(d.game, pUnit, bShift, bCtrl, bAlt);
    }
    virtual void selectAll(CvPlot* pPlot)
    {
        cv4live::Dll& d = cv4live::dll();
        std::vector<CvUnit*> v;
        plotUnits(pPlot, v);
        clearSelectionList();
        for (size_t i = 0; i < v.size(); ++i)
            if (d.unitOwner(v[i]) == d.activePlayer(d.game))
                insertIntoSelectionList(v[i], false, false, false, false, true);
    }

    void voice(CvUnit* u)
    {
        typedef int (__thiscall *At)(const void*);
        static At px = (At)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getX@CvPlot@@QBEHXZ");
        static At py = (At)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getY@CvPlot@@QBEHXZ");
        CvPlot* p = cv4live::dll().unitPlot(u);
        float w = 0, h = 0;
        if (!p || !px || !py || !Cv4EngineLocal::self()) return;
        Cv4EngineLocal::self()->GetLandscapeGameDimensions(w, h);
        cv4sound::chosen(u, 180.0f * px(p) + 90.0f - w / 2, 180.0f * py(p) + 90.0f - h / 2);
    }
    /* Now and then: what the land and the open city sound like. */
    void listen(bool land)
    {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok) return;
        const void* c = 0;
        if (isCityScreenUp() && !cities().empty())
            if (void* p = d.player(cities()[0].owner)) c = d.city(p, cities()[0].unit);
        cv4sound::city(c);
        float w = 0, h = 0;
        if (!land || !Cv4EngineLocal::self()) return;
        Cv4EngineLocal::self()->GetLandscapeGameDimensions(w, h);
        void* (__thiscall *at)(const void*, int, int) = (void* (__thiscall*)(const void*, int, int))d.mapPlot;
        void* map = d.getMap(d.globals);
        cv4sound::land(map, at, (int)(w / 180), (int)(h / 180));
        cv4sound::places(d.game, map, at, (int)(w / 180), (int)(h / 180));
        static int turn = 0;                                /* the ground changes slowly */
        if (turn++ % 4 == 0) cv4sound::steps(d.globals, map, at, (int)(w / 180), (int)(h / 180));
    }

    virtual bool removeFromSelectionList(CvUnit* pUnit)
    {
        const int i = indexOf(pUnit);
        if (i < 0) return false;
        m_sel.erase(m_sel.begin() + i);
        changed();
        return true;
    }
    virtual void clearSelectionList()
    {
        if (!m_sel.empty()) { m_sel.clear(); changed(); }
        m_mode = INTERFACEMODE_SELECTION;
    }
    virtual void insertIntoSelectionList(CvUnit* pUnit, bool bClear, bool bToggle,
                                         bool /*bGroup*/, bool bSound, bool /*bMinimalChange*/)
    {
        if (!pUnit) return;
        if (bClear) clearSelectionList();
        clearSelectedCities();
        const int i = indexOf(pUnit);
        if (i >= 0) { if (bToggle) removeFromSelectionList(pUnit); return; }
        cv4live::Dll& d = cv4live::dll();
        /* One selection never spans two plots or two owners. */
        CvUnit* h = head();
        if (h && (d.unitPlot(h) != d.unitPlot(pUnit) || d.unitOwner(h) != d.unitOwner(pUnit)))
            m_sel.clear();
        Id id = { d.unitOwner(pUnit), d.unitId(pUnit) };
        m_sel.push_back(id);
        if (bSound && m_sel.size() == 1 && id.owner == d.activePlayer(d.game)) voice(pUnit);
        changed();
        m_mode = INTERFACEMODE_SELECTION;
    }
    /* Slot of the first unit in the list of the plot's units: cv4_hud_live.py lays the list out. */
    virtual int getPlotListOffset() { return m_plotOffset; }
    void setPlotListOffset(int n)   { m_plotOffset = n; }
    virtual void makeSelectionListDirty()  { m_dirty = true; m_marksDirty = true; }
    virtual void selectionListPreChange()  {}
    virtual void selectionListPostChange() { m_dirty = true; m_marksDirty = true; }
    /* The marked plots are to be asked for again (the original does so when this flag is up). */
    bool takeMarksDirty() { bool d = m_marksDirty; m_marksDirty = false; return d; }

    /* True when exactly one whole group is selected. */
    virtual bool mirrorsSelectionGroup()
    {
        cv4live::Dll& d = cv4live::dll();
        std::vector<CvUnit*> v = units();
        if (v.empty()) return false;
        CvSelectionGroup* g = d.unitGroup(v[0]);
        for (size_t i = 1; i < v.size(); ++i) if (d.unitGroup(v[i]) != g) return false;
        return g && d.groupSize(g) == (int)v.size();
    }
    /* Retail keeps a CvSelectionGroup of its own here. The head unit's group
     * stands in for it: same plot and owner. When only part of a group is
     * selected the list of possible commands can then be slightly too long;
     * the DLL still splits the group before it acts. */
    /* All selected units as one group, as the original's program keeps it: a group of
     * its own that belongs to no player, filled through the DLL's addUnit. With it the
     * DLL offers what any of the selected units can do (a worker picked after a warrior).
     * Without the DLL's functions for it: the first unit's own group, as before. */
    virtual CvSelectionGroup* getSelectionList()
    {
        CvUnit* u = head();
        if (!u) return 0;
        typedef void* (__thiscall *CtorFn)(void*);
        typedef void  (__thiscall *InitFn)(void*, int, int);
        typedef void  (__thiscall *ClearFn)(void*);
        typedef bool  (__thiscall *AddFn)(void*, CvUnit*, bool);
        static bool looked = false; static ClearFn clear; static AddFn add;
        if (!looked) {
            looked = true;
            HMODULE m = GetModuleHandleA("CvGameCoreDLL.dll");
            CtorFn ctor = (CtorFn)cv4::proc(m, "??0CvSelectionGroupAI@@QAE@XZ");
            InitFn init = (InitFn)cv4::proc(m, "?init@CvSelectionGroup@@QAEXHW4PlayerTypes@@@Z");
            clear = (ClearFn)cv4::proc(m, "?clearUnits@CvSelectionGroup@@QAEXXZ");
            add   = (AddFn)cv4::proc(m, "?addUnit@CvSelectionGroup@@QAE_NPAVCvUnit@@_N@Z");
            if (ctor && init && clear && add) {
                void* p = calloc(1, 4096);          /* far more than the class needs */
                if (p) { ctor(p); init(p, 0, -1 /* NO_PLAYER */); m_list = (CvSelectionGroup*)p; }
            }
        }
        if (!m_list) return cv4live::dll().unitGroup(u);
        /* Also when a unit of it has died since: the list must not name the dead. */
        std::vector<CvUnit*> v = units();
        if (m_listStale || v.size() != m_listCount) {
            m_listStale = false; m_listCount = v.size();
            clear(m_list);
            for (size_t i = 0; i < v.size(); ++i) add(m_list, v[i], true);
        }
        return m_list;
    }

    virtual CLLNode<IDInfo>* headSelectionListNode()
    {
        if (m_nodes.empty()) {
            std::vector<CvUnit*> v = units();
            for (size_t i = 0; i < v.size(); ++i) {
                IDInfo id((PlayerTypes)cv4live::dll().unitOwner(v[i]), cv4live::dll().unitId(v[i]));
                m_nodes.push_back(new CLLNode<IDInfo>(id));
            }
        }
        return m_nodes.empty() ? 0 : m_nodes[0];
    }
    virtual CLLNode<IDInfo>* nextSelectionListNode(CLLNode<IDInfo>* pNode)
    {
        for (size_t i = 0; i + 1 < m_nodes.size(); ++i)
            if (m_nodes[i] == pNode) return m_nodes[i + 1];
        return 0;
    }

    /* Codes 9000 + n for the free-standing text icons. The engine maps them, and
     * the codes assignFontIds gave the info classes, to cells of GameFont.tga. */
    enum { SYMBOL_BASE = 9000 };
    virtual int getSymbolID(int iSymbol)
    {
        const std::vector<int>& own = Cv4UtilityFacade::symbolIds();
        return iSymbol >= 0 && iSymbol < (int)own.size() && own[iSymbol] ? own[iSymbol] : SYMBOL_BASE + iSymbol;
    }

    virtual void exitingToMainMenu(const char*) { cv4saves::restart().want = true; }

    /* ── pop-up windows ── */
    virtual void addPopup(CvPopupInfo* pInfo, PlayerTypes ePlayer, bool bImmediate, bool bFront)
    {
        if (!pInfo) return;
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok || (ePlayer != NO_PLAYER && (int)ePlayer != d.activePlayer(d.game))) { cv4live::freeInfo(pInfo); return; }
        followSeat();
        if (bImmediate || bFront) m_queue.push_front(pInfo); else m_queue.push_back(pInfo);
    }
    virtual void showDetails(bool bPasswordOnly) { addOwn(BUTTONPOPUP_DETAILS, bPasswordOnly); }
    virtual void showAdminDetails()              { addOwn(BUTTONPOPUP_ADMIN, false); }
    void addOwn(int kind, bool option)
    {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok) return;
        void* p = malloc(sizeof(CvPopupInfo));   /* from the DLL's heap, see py_add_popup */
        d.infoNew(p, kind, -1, -1, -1, 0, option, false);
        addPopup((CvPopupInfo*)p, NO_PLAYER, true, false);
    }
    virtual unsigned char* getMinimapBaseTexture() const { return (unsigned char*)&cv4replays::pixels()[0]; }
    virtual void clearQueuedPopups()
    {
        while (!m_queue.empty()) { cv4live::freeInfo(m_queue.front()); m_queue.pop_front(); }
    }
    virtual void getDisplayedButtonPopups(CvPopupQueue& infos)
    {
        infos.clear();
        if (m_popup) infos.push_back(m_popup->info);
    }
    virtual bool isPopupUp()             { return m_popup != 0; }
    virtual bool isPopupQueued()         { return !m_queue.empty(); }
    virtual bool isDiploOrPopupWaiting() { return m_popup != 0 || !m_queue.empty() || cv4diplo::active(); }
    virtual void setDiploQueue(CvDiploParameters* p, PlayerTypes ePlayer) { cv4diplo::queue(p, (int)ePlayer); }
    virtual void setDiplomacyLocked(bool) {}
    virtual bool isDiplomacyLocked()     { return false; }
    /* Nobody is kept waiting by a question: a leader may speak. */
    bool canTalk() const { return !m_popup && m_queue.empty() && !othersMoving(); }
    virtual void bringToTop(CvPopup*)    {}

    /* Hot seat: a question belongs to whoever sat here when it came up. It
     * waits for that player's next turn instead of being put to the next one. */
    void followSeat()
    {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok) return;
        const int me = d.activePlayer(d.game);
        if (me < 0 || me >= 64 || me == m_seat) return;
        if (m_seat >= 0) {
            if (m_popup) {
                m_queue.push_front(m_popup->info);
                delete m_popup; m_popup = 0; m_dirty = true;
            }
            m_aside[m_seat].splice(m_aside[m_seat].end(), m_queue);
            m_queue.splice(m_queue.end(), m_aside[me]);
        }
        m_seat = me;
    }
    /* Between ticks: put up the next one that still has something to ask. */
    void showNextPopup()
    {
        followSeat();
        /* Random events and more wait in a list of the player's own, which the
         * EXE empties in retail. */
        cv4live::Dll& d = cv4live::dll();
        /* Research can be chosen elsewhere (tech tree, top icons): the DLL then
         * no longer wants an answer. */
        if (d.ok && m_popup && d.popupKind(m_popup->info) == BUTTONPOPUP_CHOOSETECH) {
            cv4live::focusRaw(m_popup);
            if (m_popup->cancelled) {
                Cv4Popup* p = m_popup; m_popup = 0; m_dirty = true;
                cv4live::freeInfo(p->info);
                delete p;
            }
        }
        if (d.ok && !m_popup && !othersMoving()) {
            const int me = d.activePlayer(d.game);
            if (me >= 0) while (CvPopupInfo* i = d.playerPopup(d.player(me))) m_queue.push_back(i);
        }
        while (!m_popup && !m_queue.empty() && !othersMoving()) {
            Cv4Popup* p = new Cv4Popup(m_queue.front());
            m_queue.pop_front();
            const int kind = cv4live::dll().popupKind(p->info);
            /* While a leader talks, only what the talk itself asks. */
            if (cv4diplo::active() && kind != BUTTONPOPUP_DECLAREWARMOVE && kind != BUTTONPOPUP_DEAL_CANCELED) {
                m_queue.push_front(p->info); delete p; break;
            }
            /* One thing at a time: a film first. */
            if (m_filmOpen) { m_queue.push_front(p->info); delete p; break; }
            const bool before = cv4AnsweringPopup();
            if (kind == BUTTONPOPUP_PYTHON_SCREEN) cv4AnsweringPopup() = true;
            const bool launched = cv4live::launchRaw(p);
            cv4AnsweringPopup() = before;
            /* Full screens written in Python (films, the Dawn of Man) only borrow
             * the queue: launching one has called its script. */
            if (kind == BUTTONPOPUP_PYTHON_SCREEN) {
                fprintf(stderr, "[popup] a screen of the script\n");
                cv4live::freeInfo(p->info); delete p;
                continue;
            }
            if (launched && p->launched && !p->cancelled) {
                bool hasButton = false;
                for (size_t i = 0; i < p->items.size(); ++i) if (p->items[i].kind == 'b') hasButton = true;
                if (!hasButton) p->ok = true;          /* there must be a way out */
                if (kind == BUTTONPOPUP_MAIN_MENU)     /* only what works here */
                    for (size_t i = 0; i < p->items.size(); ++i) {
                        Cv4Popup::Item& it = p->items[i];
                        if (it.kind != 'b') continue;
                        if (it.id == 10) p->escape = (int)i;
                    }
                p->serial = ++m_popupSerial;
                m_popup = p; m_dirty = true;
                fprintf(stderr, "[popup] #%d kind %d, %u parts\n", p->serial, kind, (unsigned)p->items.size());
            } else {
                fprintf(stderr, "[popup] kind %d not shown (%s)\n", kind,
                        p->cancelled ? "no longer needed" : "nothing to show");
                cv4live::freeInfo(p->info); delete p;
            }
        }
    }
    const Cv4Popup* popup() const { return m_popup; }
    /* item: index into items, or -1 for the OK button. Returns the widget to
     * carry out in *w, as a click on the same button in the interface would. */
    void answerPopup(int serial, int item);

    virtual void popupSetHeaderString(CvPopup* p, CvWString s, uint f)
    { Cv4Popup::Item& i = Cv4Popup::of(p).add('t'); i.text = s.c_str(); i.just = (int)f; }
    virtual void popupSetBodyString(CvPopup* p, CvWString s, uint f, char*, CvWString)
    { Cv4Popup::Item& i = Cv4Popup::of(p).add('x'); i.text = s.c_str(); i.just = (int)f; }
    virtual void popupLaunch(CvPopup* p, bool bOk, PopupStates s, int)
    { Cv4Popup::of(p).ok = bOk; Cv4Popup::of(p).launched = true; Cv4Popup::of(p).state = (int)s; }
    virtual void popupSetPopupType(CvPopup* p, PopupEventTypes t, LPCTSTR) { Cv4Popup::of(p).type = (int)t; }
    virtual void popupSetStyle(CvPopup*, const char*) {}
    virtual void popupAddDDS(CvPopup* p, const char* icon, int w, int h, CvWString)
    { Cv4Popup::Item& i = Cv4Popup::of(p).add('i'); i.icon = icon ? icon : ""; i.d1 = w; i.d2 = h; }
    virtual void popupAddSeparator(CvPopup* p, int) { Cv4Popup::of(p).add('s'); }
    virtual void popupAddGenericButton(CvPopup* p, CvWString s, const char* icon, int id, WidgetTypes w,
                                       int d1, int d2, bool on, PopupControlLayout, unsigned int just)
    {
        Cv4Popup::Item& i = Cv4Popup::of(p).add('b');
        i.text = s.c_str(); i.icon = icon ? icon : ""; i.id = id; i.widget = (int)w;
        i.d1 = d1; i.d2 = d2; i.on = on; i.just = (int)just;
    }
    virtual void popupCreateEditBox(CvPopup* p, CvWString s, WidgetTypes, CvWString, int group,
                                    PopupControlLayout, unsigned int, unsigned int most)
    { Cv4Popup::Item& i = Cv4Popup::of(p).add('e'); i.text = s.c_str(); i.id = group; i.d1 = most < 1000 ? (int)most : -1; }
    virtual void popupEnableEditBox(CvPopup*, int, bool) {}
    virtual void popupCreateRadioButtons(CvPopup* p, int n, int group, WidgetTypes, PopupControlLayout)
    { for (int k = 0; k < n; ++k) { Cv4Popup::Item& i = Cv4Popup::of(p).add('r'); i.id = k; i.d1 = group; i.on = k == 0; } }
    virtual void popupSetRadioButtonText(CvPopup* p, int b, CvWString s, int group, CvWString)
    { if (Cv4Popup::Item* i = choice(p, 'r', b, group)) i->text = s.c_str(); }
    void editPopup(int serial, int item, const wchar_t* text)
    {
        if (m_popup && m_popup->serial == serial && item >= 0 && item < (int)m_popup->items.size() &&
            m_popup->items[item].kind == 'e') m_popup->items[item].text = text;
    }

    /* ── messages for the player, shown over the map ── */
    struct Message { int seconds, color; std::wstring text; };
    virtual void addMessage(PlayerTypes ePlayer, bool, int iLength, CvWString szString, LPCTSTR sound, InterfaceMessageTypes,
                            LPCSTR, ColorTypes eFlashColor, int, int, bool, bool)
    {
        say((int)ePlayer, iLength, (int)eFlashColor, szString.c_str());
        if (cv4live::dll().ok && (int)ePlayer == cv4live::dll().activePlayer(cv4live::dll().game)) cv4sound::play(sound);
    }
    virtual void playGeneralSound(LPCTSTR sound, NiPoint3 at) { cv4sound::play(sound, at); }
    virtual void playGeneralSound(int id, int, NiPoint3 at)
    { cv4sound::play(cv4sound::name(id, at.x == -1.0f && at.y == -1.0f ? AUDIOTAG_2DSCRIPT : AUDIOTAG_3DSCRIPT), at); }
    virtual void addQuestMessage(PlayerTypes ePlayer, CvWString szString, int)
    { say((int)ePlayer, 10, -1, szString.c_str()); }
    /* How a fight went: for the event log only, not shown over the map (seconds -1). */
    virtual void addCombatMessage(PlayerTypes ePlayer, CvWString szString) { say((int)ePlayer, -1, -1, szString.c_str()); }
    /* The event log (CONTROL_TURN_LOG): cv4_hud_live.py keeps and shows it. */
    virtual void toggleTurnLog()            { m_turnLog = true; m_dirty = true; }
    virtual void showTurnLog(ChatTargetTypes) { m_turnLog = true; m_dirty = true; }
    bool takeTurnLog() { const bool b = m_turnLog; m_turnLog = false; return b; }
    void say(int player, int seconds, int color, const wchar_t* text)
    {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok || player != d.activePlayer(d.game) || !text || !text[0]) return;
        Message m; m.seconds = seconds; m.color = color; m.text = text;
        m_messages.push_back(m);
        if (m_messages.size() > 40) m_messages.erase(m_messages.begin());
        m_dirty = true;
    }
    std::vector<Message>& messages() { return m_messages; }
    virtual void popupCreateCheckBoxes(CvPopup* p, int n, int group, WidgetTypes, PopupControlLayout)
    { for (int k = 0; k < n; ++k) { Cv4Popup::Item& i = Cv4Popup::of(p).add('c'); i.id = k; i.d1 = group; i.on = false; } }
    virtual void popupSetCheckBoxText(CvPopup* p, int box, CvWString s, int group, CvWString)
    { if (Cv4Popup::Item* i = choice(p, 'c', box, group)) i->text = s.c_str(); }
    virtual void popupSetCheckBoxState(CvPopup* p, int box, bool on, int group)
    { if (Cv4Popup::Item* i = choice(p, 'c', box, group)) i->on = on; }
    virtual void popupSetAsCancelled(CvPopup* p) { Cv4Popup::of(p).cancelled = true; }
    virtual bool popupIsDying(CvPopup* p)        { return Cv4Popup::of(p).cancelled; }

    /* ── plain state; local so the DLL's per-tick calls cost no round trip ── */
    virtual void setInterfaceMode(InterfaceModeTypes eMode) { m_mode = eMode; m_dirty = true; }
    virtual InterfaceModeTypes getInterfaceMode() { return m_mode; }
    virtual bool isDirty(InterfaceDirtyBits)            { return false; }
    virtual void setDirty(InterfaceDirtyBits e, bool b)
    {
        if (!b) return;
        m_dirty = true;
        if (e >= 0 && e < 64) m_bits |= 1ull << e;
        if (e == ColoredPlots_DIRTY_BIT) m_marksDirty = true;
    }
    /* What the open advisor has to draw again. */
    unsigned __int64 takeBits() { unsigned __int64 b = m_bits; m_bits = 0; return b; }
    virtual void makeInterfaceDirty()                   { m_dirty = true; }
    /* The advanced start: CvGame::update() turns it on, the "exit" action off. The
     * DLL then asks for production and research, which it won't in the editor. */
    virtual bool isInAdvancedStart() const              { return m_advanced; }
    virtual void setInAdvancedStart(bool b)
    { m_advanced = b; if (!b) Cv4UtilityFacade::editing() = false; m_dirty = true; }
    virtual void setWorldBuilder(bool b)                { Cv4UtilityFacade::editing() = b; m_dirty = true; }
    virtual void setBusy(bool)                          {}
    void lookAtPlot(int x, int y) { m_lookX = x; m_lookY = y; m_lookCity = -2; ++m_looks; m_dirty = true; }
    virtual bool isEndTurnMessage()                     { return m_endTurnMsg; }
    virtual void setEndTurnMessage(bool b)              { m_endTurnMsg = b; m_dirty = true; }
    virtual bool isHasMovedUnit()                       { return m_hasMoved; }
    virtual void setHasMovedUnit(bool b)                { m_hasMoved = b; }
    virtual bool isForcePopup()                         { return m_forcePopup; }
    virtual void setForcePopup(bool b)                  { m_forcePopup = b; }
    virtual int  getEndTurnCounter()                    { return m_endTurnCounter; }
    virtual void setEndTurnCounter(int i)               { m_endTurnCounter = i; }
    virtual void changeEndTurnCounter(int i)            { m_endTurnCounter += i; }
    virtual int  getCycleSelectionCounter()             { return m_cycleCounter; }
    virtual void setCycleSelectionCounter(int i)        { m_cycleCounter = i; }
    virtual void changeCycleSelectionCounter(int i)     { m_cycleCounter += i; }

    void plotUnits(const CvPlot* pPlot, std::vector<CvUnit*>& out)
    {
        cv4live::Dll& d = cv4live::dll();
        if (d.ok && pPlot) d.plotUnits(d.game, pPlot, out);
    }

private:
    int indexOf(CvUnit* u) const
    {
        cv4live::Dll& d = cv4live::dll();
        if (!d.ok || !u) return -1;
        const int o = d.unitOwner(u), id = d.unitId(u);
        for (size_t i = 0; i < m_sel.size(); ++i)
            if (m_sel[i].owner == o && m_sel[i].unit == id) return (int)i;
        return -1;
    }
    void changed()
    {
        m_oldNodes.insert(m_oldNodes.end(), m_nodes.begin(), m_nodes.end());
        m_nodes.clear();
        m_oldNodes.insert(m_oldNodes.end(), m_cityNodes.begin(), m_cityNodes.end());
        m_cityNodes.clear();
        m_listStale = true;
        m_dirty = true;
    }

    static Cv4Popup::Item* choice(CvPopup* p, char kind, int box, int group)
    {
        std::vector<Cv4Popup::Item>& v = Cv4Popup::of(p).items;
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i].kind == kind && v[i].id == box && v[i].d1 == group) return &v[i];
        return 0;
    }

    std::vector<Id> m_sel;
    std::vector<Message> m_messages;
    bool m_turnLog = false;
    int  m_plotOffset = 0;
    CvSelectionGroup* m_list = 0;       /* see getSelectionList() */
    bool m_listStale = true;
    size_t m_listCount = 0;
    std::vector<CLLNode<IDInfo>*> m_nodes, m_oldNodes;
    InterfaceModeTypes m_mode;
    unsigned __int64 m_bits = 0;
    bool m_marksDirty = true;
    bool m_dirty, m_endTurnMsg, m_hasMoved, m_forcePopup;
    int  m_endTurnCounter, m_cycleCounter;
    std::list<CvPopupInfo*> m_queue;
    std::list<CvPopupInfo*> m_aside[64];   /* hot seat: what the others were asked */
    int m_seat = -1;
    Cv4Popup* m_popup;
    int m_popupSerial;
    bool m_filmOpen = false, m_advanced = false;
    std::vector<Id> m_cities;
    std::vector<CLLNode<IDInfo>*> m_cityNodes;
    bool m_cityScreen;
    int m_tab, m_lookCity, m_looks, m_battleLook;
    bool m_combatFocus;
};

/* ── `_cv4ui`: what cv4_hud_live.py needs from the DLL ───────────────────── */
namespace cv4live {

inline Cv4LiveInterface*& iface() { static Cv4LiveInterface* p = 0; return p; }
inline std::string& hudText()     { static std::string s; return s; }

inline PyObject* retStr(const std::string& s)
{
    return cv4py::api()->StringFromString(s.c_str());
}
inline std::string idList(const std::vector<CvUnit*>& v)
{
    std::string out; char b[48];
    for (size_t i = 0; i < v.size(); ++i) {
        _snprintf(b, sizeof b, "%s%d:%d", i ? "," : "", dll().unitOwner(v[i]), dll().unitId(v[i]));
        out += b;
    }
    return out;
}

/* SEH wrappers: no C++ objects with destructors may live in these. */
inline int execRaw(CvWidgetDataStruct* w)
{
    __try { return dll().widgetExec(dll().widgets(), *w) ? 1 : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[ui] widget %d (%d, %d) RAISED 0x%08lx\n",
                (int)w->m_eWidgetType, w->m_iData1, w->m_iData2, GetExceptionCode());
        return -1;
    }
}
struct RawBuffer { wchar_t* p; int len, cap; };      /* CvWStringBuffer's members */
inline bool helpRaw(RawBuffer* b, CvWidgetDataStruct* w)
{
    __try { dll().widgetHelp(dll().widgets(), b, *w); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[ui] help for widget %d (%d, %d) RAISED 0x%08lx\n",
                (int)w->m_eWidgetType, w->m_iData1, w->m_iData2, GetExceptionCode());
        return false;
    }
}
inline bool plotHelpRaw(RawBuffer* b, int x, int y)
{
    __try {
        Dll& d = dll();
        CvPlot* p = d.mapPlot(d.getMap(d.globals), x, y);
        if (!p) return false;
        /* Retail shows combat odds while Alt or the right button is held. With a
         * unit selected we always do; the DLL falls back to the plain text. */
        d.plotHelp(d.textMgr(), p, 0, 0, iface()->head() != 0, b);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[ui] help for plot %d,%d RAISED 0x%08lx\n", x, y, GetExceptionCode());
        return false;
    }
}
} /* namespace cv4live */

inline void Cv4LiveInterface::answerPopup(int serial, int item)
{
    Cv4Popup* p = m_popup;
    if (!p || p->serial != serial || item >= (int)p->items.size()) return;
    if (item < 0 ? !p->ok : p->items[item].kind != 'b' && p->items[item].kind != 'c' && p->items[item].kind != 'r') return;
    if (item >= 0 && p->items[item].kind == 'b' && !p->items[item].on) return;
    m_dirty = true;
    if (item >= 0 && p->items[item].kind == 'c') { p->items[item].on = !p->items[item].on; return; }

    if (item >= 0 && p->items[item].kind == 'r') {
        for (size_t i = 0; i < p->items.size(); ++i)
            if (p->items[i].kind == 'r' && p->items[i].d1 == p->items[item].d1) p->items[i].on = (int)i == item;
        return;
    }

    PopupReturn r;
    /* Check boxes answer by group (Game Details asks for group 2): one bit field for each,
     * also for a group with nothing ticked, which the DLL reads all the same. */
    std::map<int, int> bits;
    bits[0] = 0;
    for (size_t i = 0; i < p->items.size(); ++i) {
        const Cv4Popup::Item& it = p->items[i];
        if (it.kind == 'e') r.setEditBoxString(CvWString(it.text.c_str()), it.id < 0 ? 0 : it.id);
        if (it.kind == 'c' && it.d1 >= 0 && it.d1 < 64) { int& b = bits[it.d1]; if (it.on && it.id >= 0 && it.id < 31) b |= 1 << it.id; }
        if (it.kind == 'r' && it.on) r.setSelectedRadioButton(it.id, it.d1);
    }
    for (std::map<int, int>::const_iterator b = bits.begin(); b != bits.end(); ++b) r.setCheckboxBitfield(b->second, b->first);
    r.setButtonClicked(item < 0 ? 0 : p->items[item].id);
    /* It is closed before the DLL acts, which may ask the next question. */
    m_popup = 0;
    cv4AnsweringPopup() = true;
    if (item >= 0 && p->items[item].widget >= 0 && p->items[item].widget != WIDGET_GENERAL) {
        CvWidgetDataStruct w;
        w.m_eWidgetType = (WidgetTypes)p->items[item].widget;
        w.m_iData1 = p->items[item].d1; w.m_iData2 = p->items[item].d2; w.m_bOption = p->items[item].on;
        cv4live::execRaw(&w);
    }
    cv4live::answerRaw(p, &r);
    cv4AnsweringPopup() = false;
    cv4live::freeInfo(p->info);
    delete p;
}

namespace cv4live {
inline CvWidgetDataStruct widgetArgs(PyObject* args)
{
    long t, a, b;
    cv4shim::argLong(args, 0, &t, -1);
    cv4shim::argLong(args, 1, &a, -1);
    cv4shim::argLong(args, 2, &b, -1);
    CvWidgetDataStruct w;
    long opt;
    cv4shim::argLong(args, 3, &opt, 0);
    w.m_eWidgetType = (WidgetTypes)t; w.m_iData1 = (int)a; w.m_iData2 = (int)b; w.m_bOption = opt != 0;
    return w;
}

inline PyObject* __cdecl py_selection(PyObject*, PyObject*)
{
    return retStr(iface() && dll().ok ? idList(iface()->units()) : std::string());
}
inline PyObject* __cdecl py_plot_units(PyObject*, PyObject*)
{
    std::vector<CvUnit*> v;
    if (iface() && dll().ok) iface()->plotUnits(iface()->getSelectionPlot(), v);
    return retStr(idList(v));
}
inline PyObject* __cdecl py_mirrors(PyObject*, PyObject*)
{
    return cv4shim::retLong(iface() && dll().ok && iface()->mirrorsSelectionGroup());
}
inline PyObject* __cdecl py_mode(PyObject*, PyObject* args)
{
    long m;
    if (!iface()) return cv4shim::retLong(0);
    if (cv4shim::argLong(args, 0, &m, 0)) iface()->setInterfaceMode((InterfaceModeTypes)m);
    return cv4shim::retLong((long)iface()->getInterfaceMode());
}
/* Does the active player still have a unit waiting for orders? */
inline PyObject* __cdecl py_ready(PyObject*, PyObject*)
{
    Dll& d = dll();
    const int p = d.ok ? d.activePlayer(d.game) : -1;
    return cv4shim::retLong(p >= 0 && d.readyUnit(d.player(p), false));
}
/* select(owner, unit): the unit and, by the DLL's rules, its group. */
inline PyObject* __cdecl py_select(PyObject*, PyObject* args)
{
    long o, u;
    cv4shim::argLong(args, 0, &o, -1);
    cv4shim::argLong(args, 1, &u, -1);
    if (iface() && dll().ok) {
        if (CvUnit* p = unitAt((int)o, (int)u)) iface()->selectUnit(p, true, false, true);
        else iface()->clearSelectionList();
    }
    return cv4shim::retNone();
}
/* "owner:id,..." of the selected cities, prefixed "+" while the screen is up. */
inline PyObject* __cdecl py_cities(PyObject*, PyObject*)
{
    std::string s;
    if (iface() && dll().ok) {
        if (iface()->isCityScreenUp()) s = "+";
        for (size_t i = 0; i < iface()->cities().size(); ++i) {
            char b[48];
            _snprintf(b, sizeof b, "%s%d:%d", i ? "," : "", iface()->cities()[i].owner, iface()->cities()[i].unit);
            s += b;
        }
    }
    return retStr(s);
}
inline PyObject* __cdecl py_select_city(PyObject*, PyObject* args)
{
    long o, i, add;
    cv4shim::argLong(args, 0, &o, -1);
    cv4shim::argLong(args, 1, &i, -1);
    cv4shim::argLong(args, 2, &add, 0);
    if (iface() && dll().ok) {
        Cv4LiveInterface::Id id = { (int)o, (int)i };
        CvCity* c = o >= 0 ? Cv4LiveInterface::cityAt(id) : 0;
        if (!c) iface()->clearSelectedCities();
        else if (add) iface()->addSelectedCity(c, true);
        else iface()->selectCity(c, false);
    }
    return cv4shim::retNone();
}
inline void cityPlotRaw(CvCity* c, int x, int y, bool right)
{
    __try {
        Dll& d = dll();
        CvPlot* p = d.mapPlot(d.getMap(d.globals), x, y);
        if (p) (right ? d.cityPlotRight : d.cityPlot)(d.game, c, p, false, false, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "[ui] city plot %d,%d RAISED 0x%08lx\n", x, y, GetExceptionCode());
    }
}
inline PyObject* __cdecl py_city_plot(PyObject*, PyObject* args)
{
    long x, y, right;
    cv4shim::argLong(args, 0, &x, -1);
    cv4shim::argLong(args, 1, &y, -1);
    cv4shim::argLong(args, 2, &right, 0);
    if (iface() && dll().ok && iface()->isCityScreenUp())
        if (CvCity* c = iface()->getHeadSelectedCity()) cityPlotRaw(c, (int)x, (int)y, right != 0);
    return cv4shim::retNone();
}
/* keys([mask]): the modifier keys held; 1 shift, 2 ctrl, 4 alt. */
inline PyObject* __cdecl py_keys(PyObject*, PyObject* args)
{
    long m;
    cv4shim::argLong(args, 0, &m, -1);
    if (m >= 0) Cv4UtilityFacade::keys() = (int)m;
    return cv4shim::retLong(Cv4UtilityFacade::keys());
}
/* order(i) -> "type data1 data2 repeat" of the head city, "" past the end.
 * CyCity.getOrderFromQueue must not be used: Python then frees a piece of the
 * city's own queue (manage_new_object on an interior pointer). */
inline PyObject* __cdecl py_order(PyObject*, PyObject* args)
{
    long i;
    cv4shim::argLong(args, 0, &i, -1);
    std::string s;
    if (iface() && dll().ok)
        if (CvCity* c = iface()->getHeadSelectedCity())
            if (i >= 0 && i < dll().cityOrders(c)) {
                OrderData o;
                dll().cityOrder(c, &o, (int)i);
                char b[64];
                _snprintf(b, sizeof b, "%d %d %d %d", (int)o.eOrderType, o.iData1, o.iData2, o.bSave ? 1 : 0);
                s = b;
            }
    return retStr(s);
}
inline PyObject* __cdecl py_city_tab(PyObject*, PyObject*)
{
    return cv4shim::retLong(iface() ? iface()->cityTab() : 0);
}
/* "count city": how often the DLL asked to look at a city of the player, and which. */
inline PyObject* __cdecl py_look(PyObject*, PyObject*)
{
    char b[80];
    _snprintf(b, sizeof b, "%d %d %d %d", iface() ? iface()->looks() : 0, iface() ? iface()->lookCity() : -1,
              iface() ? iface()->m_lookX : 0, iface() ? iface()->m_lookY : 0);
    return retStr(b);
}
inline PyObject* __cdecl py_advanced(PyObject*, PyObject*)
{ return cv4shim::retLong(iface() && iface()->isInAdvancedStart() && Cv4UtilityFacade::editing() ? 1 : 0); }
/* editing(): the WorldBuilder is open. edit_mode(on): opens or leaves it. */
inline PyObject* __cdecl py_editing(PyObject*, PyObject*)
{ return cv4shim::retLong(iface() && !iface()->isInAdvancedStart() && Cv4UtilityFacade::editing() ? 1 : 0); }
inline PyObject* __cdecl py_edit_mode(PyObject*, PyObject* args)
{
    long on; cv4shim::argLong(args, 0, &on, 0);
    if (iface() && !iface()->isInAdvancedStart()) iface()->setWorldBuilder(on != 0);
    return cv4shim::retNone();
}
/* regenerate(): the map script makes a new map for the same players. */
inline long regenerateMap()
{
    typedef void (__thiscall *Fn)(void*);
    Fn f = (Fn)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?regenerateMap@CvGame@@QAEXXZ");
    if (!f || !dll().game) return 0;
    __try { f(dll().game); return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(stderr, "[wb] new map RAISED 0x%08lx\n", GetExceptionCode()); }
    return 0;
}
inline PyObject* __cdecl py_regenerate(PyObject*, PyObject*) { return cv4shim::retLong(regenerateMap()); }
inline bool& edited() { static bool b = false; return b; }     /* the map may look different now */
inline PyObject* __cdecl py_look_plot(PyObject*, PyObject* args)
{
    long x, y; cv4shim::argLong(args, 0, &x, -1); cv4shim::argLong(args, 1, &y, -1);
    if (iface() && x >= 0 && y >= 0) iface()->lookAtPlot((int)x, (int)y);
    return cv4shim::retNone();
}
/* shop(tab): what the advanced start offers there, as "list 3 type 3 picture 3 help"
 * split by the character 2. The list numbers are those of CvWorldBuilderScreen. */
struct Ware { int id; std::wstring help; std::string button; };      /* the DLL's CvWBData */
inline PyObject* __cdecl py_shop(PyObject*, PyObject* args)
{
    typedef std::vector<Ware> V;
    typedef void (__thiscall *F1)(void*, V&);
    typedef void (__thiscall *F2)(void*, V&, V&);
    typedef void (__thiscall *F3)(void*, V&, V&, V&);
#define CV4_WARES "V?$vector@UCvWBData@@V?$allocator@UCvWBData@@@std@@@std@@"
    static const char* const names[5] = {
        "?getCityDataForAS@CvGameTextMgr@@QAEXAA" CV4_WARES "00@Z",
        "?getUnitDataForAS@CvGameTextMgr@@QAEXAA" CV4_WARES "@Z",
        "?getImprovementDataForAS@CvGameTextMgr@@QAEXAA" CV4_WARES "0@Z",
        "?getVisibilityDataForAS@CvGameTextMgr@@QAEXAA" CV4_WARES "@Z",
        "?getTechDataForAS@CvGameTextMgr@@QAEXAA" CV4_WARES "@Z" };
#undef CV4_WARES
    long tab; cv4shim::argLong(args, 0, &tab, -1);
    std::wstring s;
    if (tab >= 0 && tab < 5 && dll().ok) {
        FARPROC f = cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), names[tab]);
        if (!f) fprintf(stderr, "[ui] DLL export missing: %s\n", names[tab]);
        else {
            V v[3];                                     /* by list number */
            void* t = dll().textMgr();
            if (tab == 0) ((F3)f)(t, v[0], v[2], v[1]);         /* cities, buildings, automate */
            else if (tab == 2) ((F2)f)(t, v[1], v[0]);          /* improvements, routes */
            else ((F1)f)(t, v[0]);
            for (int l = 0; l < 3; ++l) for (size_t i = 0; i < v[l].size(); ++i) {
                wchar_t b[40]; _snwprintf(b, 40, L"%d\x3%d\x3", l, v[l][i].id);
                s += b; s.append(v[l][i].button.begin(), v[l][i].button.end());
                s += L'\x3'; s += v[l][i].help; s += L'\x2';
            }
        }
    }
    return cv4py::api()->UnicodeFromWideChar(s.c_str(), (int)s.size());
}
/* film_open(flag): pop-ups wait until the film's screen is gone. */
inline PyObject* __cdecl py_film_open(PyObject*, PyObject* args)
{
    long on; cv4shim::argLong(args, 0, &on, 0);
    if (iface()) iface()->setFilmOpen(on != 0);
    return cv4shim::retNone();
}
/* look_city(id): turn the camera to one of the player's cities. */
inline PyObject* __cdecl py_look_city(PyObject*, PyObject* args)
{
    long id; cv4shim::argLong(args, 0, &id, -1);
    if (iface() && id >= 0) iface()->lookAtCityOffset((int)id);
    return cv4shim::retNone();
}
inline PyObject* __cdecl py_can(PyObject*, PyObject* args)
{
    long a, vis;
    cv4shim::argLong(args, 0, &a, -1);
    cv4shim::argLong(args, 1, &vis, 0);
    return cv4shim::retLong(iface() && a >= 0 && iface()->canHandleAction((int)a, 0, vis != 0));
}
/* can_list(ids, testVisible): of the actions named in ids ("3 17 42") those that can be done
 * now, in the same form. One call instead of one for each of a mod's thousands of actions at
 * every redraw of the interface (profile of 2027-01-01). The script names the actions: the
 * rules fault when asked about one that is not meant to be shown. */
inline std::string argStr(PyObject* args, int i);
inline PyObject* __cdecl py_can_list(PyObject*, PyObject* args)
{
    const std::string ids = argStr(args, 0);
    long vis; cv4shim::argLong(args, 1, &vis, 0);
    std::string out;
    char b[16];
    if (iface())
        for (const char* p = ids.c_str(); *p; ) {
            char* e = 0; const long a = strtol(p, &e, 10);
            if (e == p) break;
            p = e;
            if (a >= 0 && iface()->canHandleAction((int)a, 0, vis != 0)) { _snprintf(b, sizeof b, "%ld ", a); out += b; }
        }
    return retStr(out);
}
/* hotkey(key, x, y): a key of the keyboard. The mod's event script may take it; if not,
 * the order or control it stands for: of those possible now the most important one.
 * Returns that action to carry out, -1 for none. */
inline PyObject* __cdecl py_hotkey(PyObject*, PyObject* args)
{
    long key, x, y;
    cv4shim::argLong(args, 0, &key, 0);
    cv4shim::argLong(args, 1, &x, 0);
    cv4shim::argLong(args, 2, &y, 0);
    typedef void* (__cdecl    *GetFn)();
    typedef bool  (__thiscall *KeyFn)(void*, int, int, int, int);
    typedef int   (__thiscall *CountFn)(void*);
    typedef void* (__thiscall *InfoFn)(void*, int);
    typedef int   (__thiscall *IntFn)(void*);
    typedef bool  (__thiscall *BoolFn)(void*);
    static HMODULE h = 0;
    static GetFn reporter; static KeyFn event; static CountFn count; static InfoFn info;
    static IntFn val[2], prio[2]; static BoolFn alt[2], shift[2], ctrl[2];
    if (!h) {
        h = GetModuleHandleA("CvGameCoreDLL.dll");
        reporter = (GetFn)cv4::proc(h, "?getInstance@CvEventReporter@@SAAAV1@XZ");
        event    = (KeyFn)cv4::proc(h, "?kbdEvent@CvEventReporter@@QAE_NHHHH@Z");
        count    = (CountFn)cv4::proc(h, "?getNumActionInfos@CvGlobals@@QAEHXZ");
        info     = (InfoFn)cv4::proc(h, "?getActionInfo@CvGlobals@@QAEAAVCvActionInfo@@H@Z");
        val[0]   = (IntFn)cv4::proc(h, "?getHotKeyVal@CvActionInfo@@QBEHXZ");
        val[1]   = (IntFn)cv4::proc(h, "?getHotKeyValAlt@CvActionInfo@@QBEHXZ");
        prio[0]  = (IntFn)cv4::proc(h, "?getHotKeyPriority@CvActionInfo@@QBEHXZ");
        prio[1]  = (IntFn)cv4::proc(h, "?getHotKeyPriorityAlt@CvActionInfo@@QBEHXZ");
        alt[0]   = (BoolFn)cv4::proc(h, "?isAltDown@CvActionInfo@@QBE_NXZ");
        alt[1]   = (BoolFn)cv4::proc(h, "?isAltDownAlt@CvActionInfo@@QBE_NXZ");
        shift[0] = (BoolFn)cv4::proc(h, "?isShiftDown@CvActionInfo@@QBE_NXZ");
        shift[1] = (BoolFn)cv4::proc(h, "?isShiftDownAlt@CvActionInfo@@QBE_NXZ");
        ctrl[0]  = (BoolFn)cv4::proc(h, "?isCtrlDown@CvActionInfo@@QBE_NXZ");
        ctrl[1]  = (BoolFn)cv4::proc(h, "?isCtrlDownAlt@CvActionInfo@@QBE_NXZ");
    }
    if (!dll().ok || !dll().globals || !iface() || key <= 0) return cv4shim::retLong(-1);
    if (reporter && event) {
        const bool taken = event(reporter(), 6, (int)key, (int)x, (int)y);   /* 6 down, 7 up */
        event(reporter(), 7, (int)key, (int)x, (int)y);
        if (taken) return cv4shim::retLong(-1);
    }
    if (!count || !info) return cv4shim::retLong(-1);
    const int held = Cv4UtilityFacade::keys();
    int best = -1, bestPrio = 0;
    /* Shift with an order's key gives the order after the ones before it. */
    for (int pass = 0; pass < ((held & 1) ? 2 : 1) && best < 0; ++pass)
        for (int i = 0, n = count(dll().globals); i < n; ++i) {
            void* a = info(dll().globals, i);
            for (int k = 0; a && k < 2; ++k) {
                if (!val[k] || !prio[k] || !alt[k] || !shift[k] || !ctrl[k] || val[k](a) != (int)key) continue;
                if (alt[k](a) != ((held & 4) != 0) || ctrl[k](a) != ((held & 2) != 0)) continue;
                if (shift[k](a) != (pass == 0 && (held & 1) != 0)) continue;
                const int p = prio[k](a);
                if ((best < 0 || p > bestPrio) && iface()->canHandleAction(i, 0, false)) { best = i; bestPrio = p; }
            }
        }
    return cv4shim::retLong(best);
}
inline PyObject* __cdecl py_execute(PyObject*, PyObject* args)
{
    CvWidgetDataStruct w = widgetArgs(args);
    /* The DLL may open one of the mod's screens for this (Foreign's tabs). */
    const bool was = cv4AnsweringPopup();
    cv4AnsweringPopup() = true;
    const int rc = dll().ok ? execRaw(&w) : -1;
    cv4AnsweringPopup() = was;
    return cv4shim::retLong(rc);
}
inline PyObject* __cdecl py_help(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    CvWidgetDataStruct w = widgetArgs(args);
    RawBuffer b = { 0, 0, 0 };
    if (dll().ok) helpRaw(&b, &w);
    PyObject* r = a->UnicodeFromWideChar(b.p ? b.p : L"", b.p ? b.len : 0);
    free(b.p);               /* allocated through our own newMemArray() */
    return r;
}
inline PyObject* __cdecl py_plot_help(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    long x, y;
    cv4shim::argLong(args, 0, &x, -1);
    cv4shim::argLong(args, 1, &y, -1);
    RawBuffer b = { 0, 0, 0 };
    if (dll().ok && iface()) plotHelpRaw(&b, (int)x, (int)y);
    PyObject* r = a->UnicodeFromWideChar(b.p ? b.p : L"", b.p ? b.len : 0);
    free(b.p);
    return r;
}
/* path(fromX, fromY, toX, toY, mode) -> "x y turns x y turns ...": the route of the selected
 * units from the first step to the goal, '' when there is none or the interface mode
 * (0: none) is not one that goes to a plot (<bGotoPlot>). Worked out as the DLL
 * does it for its own move texts (CvGame::getPlotUnits... in CvGameInterface.cpp: the
 * interface pathfinder, MOVE_DECLARE_WAR); the pathfinder itself is ours, so the nodes
 * are read through FAStarNode.h. The head unit's group stands for the selection. */
/* marks() -> lines "MARK <style> <layer> <rrggbbaa> x y x y ...": the plots the rules want marked for the
 * selection. Asked of the rules again only when they said the marks changed. */
inline PyObject* __cdecl py_marks(PyObject*, PyObject*)
{
    typedef void (__thiscall *Update)(void*);
    static Update update = (Update)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?updateColoredPlots@CvGame@@QAEXXZ");
    if (dll().ok && dll().game && update && iface() && iface()->takeMarksDirty()) update(dll().game);
    const std::vector<Cv4EngineLocal::Mark>& m = Cv4EngineLocal::marks();
    std::string s; std::vector<char> done(m.size(), 0);
    for (size_t i = 0; i < m.size(); ++i) {
        if (done[i]) continue;
        char b[64];
        _snprintf(b, sizeof b, "PLOTS\t%d\t%d\t%08x", m[i].style, m[i].layer, m[i].rgba); s += b;
        for (size_t j = i; j < m.size(); ++j)
            if (!done[j] && m[j].style == m[i].style && m[j].layer == m[i].layer && m[j].rgba == m[i].rgba) {
                done[j] = 1; _snprintf(b, sizeof b, "\t%d\t%d", m[j].x, m[j].y); s += b;
            }
        s += "\n";
    }
    return cv4py::api()->StringFromString(s.c_str());
}

inline PyObject* __cdecl py_path(PyObject*, PyObject* args)
{
    long fx, fy, tx, ty, mode;
    cv4shim::argLong(args, 4, &mode, 0);
    cv4shim::argLong(args, 0, &fx, -1);
    cv4shim::argLong(args, 1, &fy, -1);
    cv4shim::argLong(args, 2, &tx, -1);
    cv4shim::argLong(args, 3, &ty, -1);
    typedef FAStar* (__thiscall *FinderFn)(void*);
    static FinderFn finder = (FinderFn)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getInterfacePathFinder@CvGlobals@@QAEAAVFAStar@@XZ");
    typedef void* (__thiscall *ModeInfoFn)(void*, int);
    typedef bool  (__thiscall *GotoFn)(const void*);
    static ModeInfoFn modeInfo = (ModeInfoFn)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getInterfaceModeInfo@CvGlobals@@QAEAAVCvInterfaceModeInfo@@W4InterfaceModeTypes@@@Z");
    static GotoFn isGoto = (GotoFn)cv4::proc(GetModuleHandleA("CvGameCoreDLL.dll"), "?getGotoPlot@CvInterfaceModeInfo@@QBE_NXZ");
    CvDLLFAStarIFaceBase* f = cv4_create_fastar_iface();
    CvUnit* u = iface() ? iface()->head() : 0;
    std::string s;
    if (dll().ok && mode > 0 && !(modeInfo && isGoto && isGoto(modeInfo(dll().globals, (int)mode)))) u = 0;
    if (dll().ok && u && finder && f && fx >= 0 && fy >= 0 && tx >= 0 && ty >= 0 && (fx != tx || fy != ty)) {
        FAStar* p = finder(dll().globals);
        f->SetData(p, dll().unitGroup(u));
        if (p && f->GeneratePath(p, (int)fx, (int)fy, (int)tx, (int)ty, false, MOVE_DECLARE_WAR, false)) {
            std::vector<const FAStarNode*> v;
            for (const FAStarNode* n = f->GetLastNode(p); n && n->m_pParent && v.size() < 4096; n = n->m_pParent) v.push_back(n);
            for (size_t i = v.size(); i-- > 0; ) {
                char b[48];
                sprintf(b, "%s%d %d %d", s.empty() ? "" : " ", v[i]->m_iX, v[i]->m_iY, v[i]->m_iData2);
                s += b;
            }
        }
    }
    return cv4py::api()->StringFromString(s.c_str());
}
/* The open pop-up: "serial 3 ok" 2 then per part "kind 3 widget 3 data1 3 data2
 * 3 on 3 just 3 icon 3 text" 2 ..., with the characters 2 and 3 as separators. */
inline PyObject* __cdecl py_popup(PyObject*, PyObject*)
{
    std::wstring s;
    if (const Cv4Popup* p = iface() ? iface()->popup() : 0) {
        wchar_t b[160];
        _snwprintf(b, 160, L"%d\x3%d\x3%d\x3%d\x3%d", p->serial, p->ok ? 1 : 0, p->escape, p->state, p->type);
        s = b;
        for (size_t i = 0; i < p->items.size(); ++i) {
            const Cv4Popup::Item& it = p->items[i];
            _snwprintf(b, 160, L"\x2%c\x3%d\x3%d\x3%d\x3%d\x3%d\x3", (wchar_t)it.kind, it.widget,
                       it.d1, it.d2, it.on ? 1 : 0, it.just);
            s += b;
            for (size_t k = 0; k < it.icon.size(); ++k) s += (wchar_t)(unsigned char)it.icon[k];
            s += L'\x3';
            s += it.text;
        }
    }
    return cv4py::api()->UnicodeFromWideChar(s.c_str(), (int)s.size());
}
inline std::string argStr(PyObject* args, int i)
{
    std::string s;
    cv4py::Api* a = cv4py::api();
    if (i < cv4shim::argCount(args))
        if (PyObject* o = a->SequenceGetItem(args, i)) {
            const char* c = a->StringAsString(o);
            if (c) s = c; else a->ErrClear();
            a->DecRef(o);
        }
    return s;
}
inline std::wstring wide(const std::string& s)
{
    std::wstring w;
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), 0, 0);
    if (n > 0) { w.resize(n); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); }
    return w;
}
/* popup_edit(serial, item, utf8) */
inline PyObject* __cdecl py_popup_edit(PyObject*, PyObject* args)
{
    long serial, item;
    cv4shim::argLong(args, 0, &serial, -1);
    cv4shim::argLong(args, 1, &item, -1);
    if (iface()) iface()->editPopup((int)serial, (int)item, wide(argStr(args, 2)).c_str());
    return cv4shim::retNone();
}
/* add_popup(player, now, kind, d1, d2, d3, flags, opt1, opt2, text): CyPopupInfo.addPopup.
 * text: UTF-8 fields split by \x03: text, onFocus, onClicked, module, then text and picture of each button. */
inline PyObject* __cdecl py_add_popup(PyObject*, PyObject* args)
{
    long v[9];
    for (int i = 0; i < 9; ++i) cv4shim::argLong(args, i, &v[i], -1);
    std::vector<std::string> f(1);
    const std::string s = argStr(args, 9);
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == '\x03') f.push_back(std::string()); else f.back() += s[i];
    f.resize(f.size() < 4 ? 4 : f.size());
    Dll& d = dll();
    if (iface() && d.ok) {
        /* From the DLL's own heap (our newMem): freeInfo() deletes it there. */
        void* p = malloc(sizeof(CvPopupInfo));
        d.infoNew(p, (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], v[7] > 0, v[8] > 0);
        d.infoText(p, wide(f[0]).c_str());
        if (!f[1].empty()) d.infoFocus(p, f[1].c_str());
        if (!f[2].empty()) d.infoClicked(p, f[2].c_str());
        if (!f[3].empty()) d.infoModule(p, f[3].c_str());
        for (size_t i = 4; i + 1 < f.size(); i += 2) d.infoButton(p, wide(f[i]).c_str(), f[i + 1].c_str());
        iface()->addPopup((CvPopupInfo*)p, (PlayerTypes)v[0], v[1] > 0, false);
    }
    return cv4shim::retNone();
}
/* Saving and loading, for cv4_saves.py. Paths are in the ANSI code page. */
inline PyObject* retText(const std::wstring& s) { return cv4py::api()->UnicodeFromWideChar(s.c_str(), (int)s.size()); }
inline PyObject* __cdecl py_save(PyObject*, PyObject* args) { cv4saves::savePath() = argStr(args, 0); return cv4shim::retNone(); }
inline PyObject* __cdecl py_restart(PyObject*, PyObject* args)
{ cv4saves::restart().load = argStr(args, 0); cv4saves::restart().action = argStr(args, 1); cv4saves::restart().want = true; return cv4shim::retNone(); }
inline PyObject* __cdecl py_setting(PyObject*, PyObject* args)
{ long n; cv4shim::argLong(args, 1, &n, 0); return cv4shim::retLong(cv4saves::setting(argStr(args, 0).c_str(), (int)n)); }
inline PyObject* __cdecl py_cheats(PyObject*, PyObject*) { return cv4shim::retLong(Cv4UtilityFacade::cheats() > 0 ? 1 : 0); }
inline PyObject* __cdecl py_save_dir(PyObject*, PyObject*) { return cv4py::api()->StringFromString(cv4saves::folder().c_str()); }
inline PyObject* __cdecl py_map_script(PyObject*, PyObject* args)
{
    const std::string s = argStr(args, 0);
    if (cv4setup::current().script.empty() && cv4_util_find_map_script(s.c_str(), 0, 0)) cv4setup::current().script = s;
    cv4shim::seedRandom((unsigned)GetTickCount());       /* a new game has done this by now */
    return cv4shim::retNone();
}
inline PyObject* __cdecl py_mod_name(PyObject*, PyObject*) { return cv4py::api()->StringFromString(cv4saves::modName().c_str()); }
/* Replays, for cv4_end.py. */
inline PyObject* __cdecl py_replay_dir(PyObject*, PyObject*) { return cv4py::api()->StringFromString(cv4replays::folder().c_str()); }
inline PyObject* __cdecl py_replay_paint(PyObject*, PyObject* args)
{
    const std::string s = argStr(args, 0);
    std::string& to = cv4replays::pixels();
    if (s.size() == to.size() * 2)
        for (size_t i = 0; i < to.size(); ++i) {
            const char a = s[2 * i], b = s[2 * i + 1];
            to[i] = (char)((a <= '9' ? a - '0' : a - 'a' + 10) << 4 | (b <= '9' ? b - '0' : b - 'a' + 10));
        }
    return cv4shim::retNone();
}
inline PyObject* __cdecl py_replay_save(PyObject*, PyObject* args)
{
    long who; cv4shim::argLong(args, 0, &who, 0);
    return cv4shim::retLong(dll().ok && cv4replays::save(dll().game, (int)who, argStr(args, 1)));
}
inline PyObject* __cdecl py_replays(PyObject*, PyObject*)
{
    std::string s; char b[64];
    const std::vector<cv4replays::Known>& k = cv4replays::known();
    for (size_t i = 0; i < k.size(); ++i) {
        _snprintf(b, sizeof b, "\t%d\t%d\t%d\n", k[i].messages, k[i].turn, k[i].score);
        s += k[i].path + b;
    }
    return cv4py::api()->StringFromString(s.c_str());
}
/* ── The layers of the far view (the original's globe layers) ────────────────
 * The EXE asks the DLL which layers there are (CvGame::getGlobeLayers), what an
 * option is called (CvGameTextMgr::getGlobeLayerName) and what a layer paints for
 * the active player (CvPlayer::getGlobeLayerColors): colours for the plots and
 * signs standing on plots (CvPlotIndicatorData). cv4_globe.py is the caller. */
struct GlobeDll
{
    void (__thiscall *layers)(const void*, std::vector<CvGlobeLayerData>&);
    void (__thiscall *colors)(const void*, int, int, std::vector<NiColorA>&, std::vector<CvPlotIndicatorData>&);
    void (__thiscall *name)(void*, int, int, CvWString&);
    int  (__thiscall *numPlots)(const void*);
    int  (__thiscall *width)(const void*);
    int  (__thiscall *pointX)(void*, float);
    int  (__thiscall *pointY)(void*, float);
    int  (__thiscall *plotX)(const CvPlot*);
    int  (__thiscall *plotY)(const CvPlot*);
    bool ok;
};
inline GlobeDll& globeDll()
{
    static GlobeDll g; static bool bound = false;
    if (!bound) {
        bound = true; g.ok = true;
        HMODULE h = GetModuleHandleA("CvGameCoreDLL.dll");
#define CV4_GLOBE(field, name) \
    do { *(void**)&g.field = (void*)cv4::proc(h, name); \
         if (!g.field) { g.ok = false; fprintf(stderr, "[ui] DLL export missing: %s\n", name); } } while (0)
        CV4_GLOBE(layers,   "?getGlobeLayers@CvGame@@QBEXAAV?$vector@UCvGlobeLayerData@@V?$allocator@UCvGlobeLayerData@@@std@@@std@@@Z");
        CV4_GLOBE(colors,   "?getGlobeLayerColors@CvPlayer@@QBEXW4GlobeLayerTypes@@HAAV?$vector@VNiColorA@@V?$allocator@VNiColorA@@@std@@@std@@AAV?$vector@UCvPlotIndicatorData@@V?$allocator@UCvPlotIndicatorData@@@std@@@4@@Z");
        CV4_GLOBE(name,     "?getGlobeLayerName@CvGameTextMgr@@QAEXW4GlobeLayerTypes@@HAAVCvWString@@@Z");
        CV4_GLOBE(numPlots, "?numPlots@CvMap@@QBEHXZ");
        CV4_GLOBE(width,    "?getGridWidth@CvMap@@QBEHXZ");
        CV4_GLOBE(pointX,   "?pointXToPlotX@CvMap@@QAEHM@Z");
        CV4_GLOBE(pointY,   "?pointYToPlotY@CvMap@@QAEHM@Z");
        CV4_GLOBE(plotX,    "?getX@CvPlot@@QBEHXZ");
        CV4_GLOBE(plotY,    "?getY@CvPlot@@QBEHXZ");
#undef CV4_GLOBE
    }
    return g;
}
inline bool globeLayersRaw(std::vector<CvGlobeLayerData>* v)
{
    __try { globeDll().layers(dll().game, *v); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(stderr, "[ui] globe layers RAISED 0x%08lx\n", GetExceptionCode()); }
    return false;
}
inline bool globeNameRaw(int type, int option, CvWString* s)
{
    __try { globeDll().name(dll().textMgr(), type, option, *s); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(stderr, "[ui] globe layer %d option %d RAISED 0x%08lx\n", type, option, GetExceptionCode()); }
    return false;
}
/* 1 done, 0 no player. `where` gets x, y, owner and id (-1: no unit) for each sign. */
inline int globeColorsRaw(int type, int option, std::vector<NiColorA>* c, std::vector<CvPlotIndicatorData>* s, std::vector<int>* where, int* plots, int* width)
{
    __try {
        Dll& d = dll(); GlobeDll& g = globeDll();
        const int me = d.activePlayer(d.game);
        if (me < 0) return 0;
        void* map = d.getMap(d.globals);
        *plots = g.numPlots(map); *width = g.width(map);
        g.colors(d.player(me), type, option, *c, *s);
        for (size_t i = 0; i < s->size(); ++i) {
            const CvPlotIndicatorData& k = (*s)[i];
            int at[4] = { -1, -1, -1, -1 };
            if (k.m_pUnit) {
                if (const CvPlot* p = d.unitPlot(k.m_pUnit)) { at[0] = g.plotX(p); at[1] = g.plotY(p); }
                at[2] = d.unitOwner(k.m_pUnit); at[3] = d.unitId(k.m_pUnit);
            } else { at[0] = g.pointX(map, k.m_Target.x); at[1] = g.pointY(map, k.m_Target.y); }
            where->insert(where->end(), at, at + 4);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(stderr, "[ui] globe layer %d option %d colours RAISED 0x%08lx\n", type, option, GetExceptionCode()); }
    return -1;
}
inline std::vector<std::wstring>& globeHelps() { static std::vector<std::wstring> v; return v; }
inline std::wstring ascii(const std::string& s) { std::wstring w; for (size_t i = 0; i < s.size(); ++i) w += (wchar_t)(unsigned char)s[i]; return w; }
/* globe_layers(): "type 3 name 3 help key 3 button style 3 options 3 needs the far view 3 cities zoom",
 * one for each layer of the DLL, split by the character 2. */
inline PyObject* __cdecl py_globe_layers(PyObject*, PyObject*)
{
    std::wstring s;
    std::vector<CvGlobeLayerData> v;
    if (dll().ok && globeDll().ok && globeLayersRaw(&v))
        for (size_t i = 0; i < v.size(); ++i) {
            wchar_t b[64];
            _snwprintf(b, 64, L"%d\x3", (int)v[i].m_eType); s += b;
            s += ascii(v[i].m_strName); s += L'\x3'; s += ascii(v[i].m_strButtonHelpTag); s += L'\x3'; s += ascii(v[i].m_strButtonStyle);
            _snwprintf(b, 64, L"\x3%d\x3%d\x3%d\x2", v[i].m_iNumOptions, (int)v[i].m_bGlobeViewRequired, (int)v[i].m_bShouldCitiesZoom); s += b;
        }
    return retText(s);
}
/* globe_option(type, option) -> what the option is called. */
inline PyObject* __cdecl py_globe_option(PyObject*, PyObject* args)
{
    long type, option;
    cv4shim::argLong(args, 0, &type, 0); cv4shim::argLong(args, 1, &option, 0);
    CvWString s;
    if (dll().ok && globeDll().ok) globeNameRaw((int)type, (int)option, &s);
    return retText(s);
}
/* globe_layer(type, option) -> what the layer paints, as lines:
 *   C per width palette cells    colours: `per` for each plot (1, or 4: a square of two by
 *                                two), the palette as rrggbbaa for each colour of an entry,
 *                                the cells as "entry" or "entry*count" split by commas, entry 0:
 *                                nothing. Absent when nothing is coloured.
 *   I x y rrggbb visibility flags owner unit icon      a sign: flags 1 flashing, 2 only an
 *                                enemy that is in sight (m_bTestEnemyVisibility), 4 only when
 *                                selected; owner and unit of the unit it stands for or -1.
 * The signs' help texts stay here for globe_help(number of the sign). */
inline PyObject* __cdecl py_globe_layer(PyObject*, PyObject* args)
{
    long type, option;
    cv4shim::argLong(args, 0, &type, 0); cv4shim::argLong(args, 1, &option, 0);
    std::string s;
    std::vector<NiColorA> c; std::vector<CvPlotIndicatorData> signs; std::vector<int> where;
    int plots = 0, width = 0;
    globeHelps().clear();
    if (dll().ok && globeDll().ok && globeColorsRaw((int)type, (int)option, &c, &signs, &where, &plots, &width) == 1) {
        char b[96];
        const int per = plots > 0 ? (int)(c.size() / plots) : 0;
        if (per > 0 && per <= 4) {
            std::map<std::string, int> entries; std::string palette, cells;
            int last = -1, run = 0; bool any = false;
            for (int i = 0; i <= plots; ++i) {
                int e = -1;
                if (i < plots) {
                    std::string key; bool on = false;
                    for (int j = 0; j < per; ++j) {
                        const NiColorA& k = c[(size_t)i * per + j];
                        int q[4]; const float f[4] = { k.r, k.g, k.b, k.a };
                        for (int n = 0; n < 4; ++n) q[n] = f[n] > 0 ? (f[n] < 1 ? (int)(f[n] * 255 + 0.5f) : 255) : 0;      /* not a number: 0 */
                        q[3] &= ~3;
                        if (q[3]) on = true; else q[0] = q[1] = q[2] = 0;
                        _snprintf(b, 96, "%02x%02x%02x%02x", q[0], q[1], q[2], q[3]); key += b;
                    }
                    if (!on) e = 0;
                    else {
                        std::map<std::string, int>::iterator it = entries.find(key);
                        if (it == entries.end()) { e = (int)entries.size() + 1; entries[key] = e; palette += key; any = true; }
                        else e = it->second;
                    }
                }
                if (e == last) { ++run; continue; }
                if (last >= 0) {
                    if (run > 1) _snprintf(b, 96, "%d*%d,", last, run); else _snprintf(b, 96, "%d,", last);
                    cells += b;
                }
                last = e; run = 1;
            }
            if (any) { _snprintf(b, 96, "C\t%d\t%d\t", per, width); s += b; s += palette; s += '\t'; s += cells; s += '\n'; }
        }
        for (size_t i = 0; i < signs.size(); ++i) {
            const CvPlotIndicatorData& k = signs[i];
            globeHelps().push_back(k.m_strHelpText);
            int q[3]; const float f[3] = { k.m_kColor.r, k.m_kColor.g, k.m_kColor.b };
            for (int n = 0; n < 3; ++n) q[n] = f[n] > 0 ? (f[n] < 1 ? (int)(f[n] * 255 + 0.5f) : 255) : 0;
            _snprintf(b, 96, "I\t%d\t%d\t%02x%02x%02x\t%d\t%d\t%d\t%d\t", where[i * 4], where[i * 4 + 1], q[0], q[1], q[2], (int)k.m_eVisibility,
                      (k.m_bFlashing ? 1 : 0) | (k.m_bTestEnemyVisibility ? 2 : 0) | (k.m_bVisibleOnlyIfSelected ? 4 : 0), where[i * 4 + 2], where[i * 4 + 3]);
            s += b; s += k.m_strIcon; s += '\n';
        }
    }
    return retText(ascii(s));
}
/* globe_help(n) -> the help text of the n-th sign of the last globe_layer(). */
inline PyObject* __cdecl py_globe_help(PyObject*, PyObject* args)
{
    long n; cv4shim::argLong(args, 0, &n, -1);
    return retText(n >= 0 && (size_t)n < globeHelps().size() ? globeHelps()[(size_t)n] : std::wstring());
}
/* wall(x, y): a Great Wall round the land of the city there. */
inline PyObject* __cdecl py_wall(PyObject*, PyObject* args)
{
    long x, y;
    cv4shim::argLong(args, 0, &x, -1); cv4shim::argLong(args, 1, &y, -1);
    const std::pair<int, int> at((int)x, (int)y);
    std::vector<std::pair<int, int> >& w = Cv4EngineLocal::walls();
    for (size_t i = 0; i < w.size(); ++i) if (w[i] == at) return cv4shim::retNone();
    if (x >= 0 && y >= 0) w.push_back(at);
    return cv4shim::retNone();
}
/* signs([text]): get or set, one per line: kind, x, y, player, text. */
inline PyObject* __cdecl py_signs(PyObject*, PyObject* args)
{
    std::vector<cv4::MapSign>& v = cv4::map_signs();
    if (cv4shim::argCount(args) > 0) {
        v.clear();
        std::wstring s = wide(argStr(args, 0)); s += L'\n';
        for (size_t a = 0, b; (b = s.find(L'\n', a)) != std::wstring::npos; a = b + 1) {
            const std::wstring l = s.substr(a, b - a);
            cv4::MapSign m; int n = 0; size_t at = 0; int f[4];
            for (; n < 4; ++n) { size_t t = l.find(L'\t', at); if (t == std::wstring::npos) break; f[n] = _wtoi(l.c_str() + at); at = t + 1; }
            if (n < 4) continue;
            m.kind = f[0]; m.x = f[1]; m.y = f[2]; m.player = f[3]; m.text = l.substr(at);
            v.push_back(m);
        }
        return cv4shim::retNone();
    }
    std::wstring s;
    for (size_t i = 0; i < v.size(); ++i) {
        wchar_t b[80]; _snwprintf(b, 80, L"%d\t%d\t%d\t%d\t", v[i].kind, v[i].x, v[i].y, v[i].player);
        s += b; s += v[i].text; s += L'\n';
    }
    return cv4py::api()->UnicodeFromWideChar(s.c_str(), (int)s.size());
}
/* dirty(): a script changed what is on screen; draw it soon. */
inline PyObject* __cdecl py_dirty(PyObject*, PyObject*)
{
    if (iface()) iface()->makeInterfaceDirty();
    return cv4shim::retNone();
}
/* The messages since last time: "seconds \x03 color \x03 text" split by \x02. */
inline PyObject* __cdecl py_messages(PyObject*, PyObject*)
{
    std::wstring s;
    if (iface()) {
        std::vector<Cv4LiveInterface::Message>& m = iface()->messages();
        for (size_t i = 0; i < m.size(); ++i) {
            wchar_t b[48];
            _snwprintf(b, 48, L"%ls%d\x3%d\x3", i ? L"\x2" : L"", m[i].seconds, m[i].color);
            s += b; s += m[i].text;
        }
        m.clear();
    }
    return cv4py::api()->UnicodeFromWideChar(s.c_str(), (int)s.size());
}
/* stat(what, player, index): the DLL's own count of what a player built, killed and lost
 * (CvStatistics, kept inside its CvEventReporter); the EXE's CyStatistics read the same.
 * what: 0 cities built, 1 cities razed, 2 units built, 3 units killed, 4 units lost,
 * 5 buildings built, 6 religion founded, 7 golden ages. */
inline PyObject* __cdecl py_stat(PyObject*, PyObject* args)
{
    long what, player, index;
    cv4shim::argLong(args, 0, &what, -1);
    cv4shim::argLong(args, 1, &player, -1);
    cv4shim::argLong(args, 2, &index, 0);
    typedef void* (__cdecl    *GetFn)();
    typedef void* (__thiscall *RecFn)(void*, int);
    typedef int   (__thiscall *IntFn)(void*);
    typedef int   (__thiscall *IntAtFn)(void*, int);
    typedef bool  (__thiscall *BoolAtFn)(void*, int);
    static HMODULE h = 0;
    static GetFn reporter; static RecFn record; static IntFn plain[2], ages; static IntAtFn counted[4]; static BoolAtFn founded;
    if (!h) {
        h = GetModuleHandleA("CvGameCoreDLL.dll");
        reporter   = (GetFn)cv4::proc(h, "?getInstance@CvEventReporter@@SAAAV1@XZ");
        record     = (RecFn)cv4::proc(h, "?getPlayerRecord@CvStatistics@@QAEPAVCvPlayerRecord@@H@Z");
        plain[0]   = (IntFn)cv4::proc(h, "?getNumCitiesBuilt@CvPlayerRecord@@QBEHXZ");
        plain[1]   = (IntFn)cv4::proc(h, "?getNumCitiesRazed@CvPlayerRecord@@QBEHXZ");
        ages       = (IntFn)cv4::proc(h, "?getNumGoldenAges@CvPlayerRecord@@QBEHXZ");
        counted[0] = (IntAtFn)cv4::proc(h, "?getNumUnitsBuilt@CvPlayerRecord@@QBEHH@Z");
        counted[1] = (IntAtFn)cv4::proc(h, "?getNumUnitsKilled@CvPlayerRecord@@QBEHH@Z");
        counted[2] = (IntAtFn)cv4::proc(h, "?getNumUnitsWasKilled@CvPlayerRecord@@QBEHH@Z");
        counted[3] = (IntAtFn)cv4::proc(h, "?getNumBuildingsBuilt@CvPlayerRecord@@QBEHW4BuildingTypes@@@Z");
        founded    = (BoolAtFn)cv4::proc(h, "?getReligionFounded@CvPlayerRecord@@QBE_NW4ReligionTypes@@@Z");
    }
    if (!dll().ok || !h || !reporter || !record || player < 0 || player >= 64 || index < 0) return cv4shim::retLong(0);
    /* CvEventReporter is { CvDllPythonEvents (no data); CvStatistics (has virtuals) }: the
     * statistics start at the first word that points into the DLL (their table of virtuals). */
    char* rep = (char*)reporter();
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((char*)h + ((const IMAGE_DOS_HEADER*)h)->e_lfanew);
    const char* lo = (const char*)h; const char* hi = lo + nt->OptionalHeader.SizeOfImage;
    void* stats = 0;
    for (int off = 0; rep && off <= 8 && !stats; off += 4) {
        const char* v = *(const char**)(rep + off);
        if (v >= lo && v < hi) stats = rep + off;
    }
    void* r = stats ? record(stats, (int)player) : 0;
    if (!r) return cv4shim::retLong(0);
    long n = 0;
    if (what >= 0 && what <= 1 && plain[what]) n = plain[what](r);
    else if (what >= 2 && what <= 5 && counted[what - 2]) n = counted[what - 2](r, (int)index);
    else if (what == 6 && founded) n = founded(r, (int)index) ? 1 : 0;
    else if (what == 7 && ages) n = ages(r);
    return cv4shim::retLong(n);
}
inline PyObject* __cdecl py_plot_offset(PyObject*, PyObject* args)
{ long n; cv4shim::argLong(args, 0, &n, 0); if (iface()) iface()->setPlotListOffset((int)n); return cv4shim::retNone(); }
inline PyObject* __cdecl py_turn_log(PyObject*, PyObject*) { return cv4shim::retLong(iface() && iface()->takeTurnLog() ? 1 : 0); }
inline PyObject* __cdecl py_effect(PyObject*, PyObject* args)
{
    long effect, x, y;
    cv4shim::argLong(args, 0, &effect, -1);
    cv4shim::argLong(args, 1, &x, 0);
    cv4shim::argLong(args, 2, &y, 0);
    NiPoint3 at; at.x = (float)x; at.y = (float)y; at.z = 0;
    if (Cv4EngineLocal::self()) Cv4EngineLocal::self()->TriggerEffect((int)effect, at, 0.0f);
    return cv4shim::retNone();
}
inline PyObject* __cdecl py_sound(PyObject*, PyObject* args)
{ cv4sound::line(argStr(args, 0).c_str()); return cv4shim::retNone(); }
/* diplo(verb, a, b, c) -> text: see cv4diplo::run. */
inline PyObject* __cdecl py_diplo(PyObject*, PyObject* args)
{
    cv4diplo::Call c;
    long n[3];
    c.verb = argStr(args, 0);
    for (int i = 0; i < 3; ++i) cv4shim::argLong(args, i + 1, &n[i], -1);
    c.a = (int)n[0]; c.b = (int)n[1]; c.c = (int)n[2];
    if (c.verb == "music") cv4sound::talk(c.a >= 0 ? cv4sound::name(c.a, AUDIOTAG_2DSCRIPT) : "", dll().game, dll().globals);
    else if (!cv4diplo::guarded(c.verb.c_str(), cv4diplo::run, c)) c.out = L"";
    return retText(c.out);
}
inline PyObject* __cdecl py_popup_click(PyObject*, PyObject* args)
{
    long serial, item;
    cv4shim::argLong(args, 0, &serial, -1);
    cv4shim::argLong(args, 1, &item, -1);
    if (iface() && dll().ok) iface()->answerPopup((int)serial, (int)item);
    return cv4shim::retNone();
}
inline PyObject* __cdecl py_hud(PyObject*, PyObject* args)
{
    cv4py::Api* a = cv4py::api();
    if (cv4shim::argCount(args) > 0)
        if (PyObject* o = a->SequenceGetItem(args, 0)) {
            const char* c = a->StringAsString(o);
            if (c) hudText() = c; else a->ErrClear();
            a->DecRef(o);
        }
    return cv4shim::retNone();
}

inline PyObject* __cdecl py_dirty_bits(PyObject*, PyObject*)
{
    wchar_t s[32];
    _snwprintf(s, 32, L"%I64u", iface() ? iface()->takeBits() : 0);
    return cv4py::api()->UnicodeFromWideChar(s, (int)wcslen(s));
}

inline PyObject* __cdecl py_done(PyObject*, PyObject*)
{
    return cv4py::api()->UnicodeFromWideChar(L"1", Cv4UtilityFacade::done() ? 1 : 0);
}

inline bool installPython(Cv4LiveInterface* live)
{
    iface() = live;
    HMODULE hpy = GetModuleHandleA("python24.dll");
    typedef PyObject* (__cdecl *InitModule4Fn)(const char*, cv4shim::MethodDef*,
                                               const char*, PyObject*, int);
    InitModule4Fn init = hpy ? (InitModule4Fn)cv4::proc(hpy, "Py_InitModule4") : 0;
    static cv4shim::MethodDef methods[] = {
        { "selection",  py_selection,  cv4shim::kMethVarargs, "'owner:unit,...' of the selected units" },
        { "plot_units", py_plot_units, cv4shim::kMethVarargs, "units on the selected plot, in list order" },
        { "mirrors",    py_mirrors,    cv4shim::kMethVarargs, "is exactly one whole group selected" },
        { "mode",       py_mode,       cv4shim::kMethVarargs, "get or set the interface mode" },
        { "select",     py_select,     cv4shim::kMethVarargs, "select(owner, unit); unknown unit clears" },
        { "ready",      py_ready,      cv4shim::kMethVarargs, "is a unit still waiting for orders" },
        { "can",        py_can,        cv4shim::kMethVarargs, "can(action, testVisible)" },
        { "can_list",   py_can_list,   cv4shim::kMethVarargs, "can_list(ids, testVisible): the possible ones of the actions named" },
        { "execute",    py_execute,    cv4shim::kMethVarargs, "execute(widgetType, data1, data2)" },
        { "help",       py_help,       cv4shim::kMethVarargs, "help(widgetType, data1, data2[, option]) -> text" },
        { "cities",     py_cities,     cv4shim::kMethVarargs, "selected cities; '+' first: city screen" },
        { "select_city",py_select_city,cv4shim::kMethVarargs, "select_city(owner, id[, add]); -1 clears" },
        { "city_plot",  py_city_plot,  cv4shim::kMethVarargs, "city_plot(x, y, right): a click in the city screen" },
        { "order",      py_order,      cv4shim::kMethVarargs, "order(i) of the head city: 'type data1 data2 repeat'" },
        { "hotkey",     py_hotkey,     cv4shim::kMethVarargs, "hotkey(key, x, y): the action a key stands for now, or -1" },
        { "keys",       py_keys,       cv4shim::kMethVarargs, "keys([mask]): 1 shift, 2 ctrl, 4 alt" },
        { "city_tab",   py_city_tab,   cv4shim::kMethVarargs, "chosen production tab" },
        { "look",       py_look,       cv4shim::kMethVarargs, "'count city' of camera requests" },
        { "advanced",   py_advanced,   cv4shim::kMethVarargs, "is the advanced start going on" },
        { "look_plot",  py_look_plot,  cv4shim::kMethVarargs, "look_plot(x, y): turn the camera there" },
        { "shop",       py_shop,       cv4shim::kMethVarargs, "shop(tab): what the advanced start offers" },
        { "film_open",  py_film_open,  cv4shim::kMethVarargs, "film_open(flag): hold back pop-ups" },
        { "look_city",  py_look_city,  cv4shim::kMethVarargs, "look_city(id): turn the camera there" },
        { "plot_help",  py_plot_help,  cv4shim::kMethVarargs, "plot_help(x, y) -> text" },
        { "marks",      py_marks,      cv4shim::kMethVarargs, "marks() -> 'PLOTS style layer rrggbbaa x y ...' lines: plots the rules mark for the selection" },
        { "path",       py_path,       cv4shim::kMethVarargs, "path(fromX, fromY, toX, toY, mode) -> 'x y turns ...' of the selection's route" },
        { "popup",      py_popup,      cv4shim::kMethVarargs, "the open pop-up, '' if none" },
        { "popup_click",py_popup_click,cv4shim::kMethVarargs, "popup_click(serial, item); item -1 = OK" },
        { "popup_edit", py_popup_edit, cv4shim::kMethVarargs, "popup_edit(serial, item, utf8)" },
        { "add_popup",  py_add_popup,  cv4shim::kMethVarargs, "what CyPopupInfo.addPopup does" },
        { "save",       py_save,       cv4shim::kMethVarargs, "save(path): write it when the game allows" },
        { "restart",    py_restart,    cv4shim::kMethVarargs, "restart(path): load that save; '' = main menu" },
        { "setting",    py_setting,    cv4shim::kMethVarargs, "setting(key, preset) from CivilizationIV.ini" },
        { "cheats",     py_cheats,     cv4shim::kMethVarargs, "cheats(): the testing keys are on" },
        { "editing",    py_editing,    cv4shim::kMethVarargs, "editing(): the WorldBuilder is open" },
        { "edit_mode",  py_edit_mode,  cv4shim::kMethVarargs, "edit_mode(on): opens or leaves the WorldBuilder" },
        { "map_script", py_map_script, cv4shim::kMethVarargs, "map_script(name): what the loaded game's map was made with" },
        { "regenerate", py_regenerate, cv4shim::kMethVarargs, "regenerate(): a new map for this game" },
        { "save_dir",   py_save_dir,   cv4shim::kMethVarargs, "the original's folder for saves" },
        { "mod_name",   py_mod_name,   cv4shim::kMethVarargs, "the mod as saves name it" },
        { "replay_dir", py_replay_dir, cv4shim::kMethVarargs, "the original's folder for replays" },
        { "replay_paint",py_replay_paint,cv4shim::kMethVarargs, "replay_paint(hex): the map's picture, 512 x 512 DXT1" },
        { "replay_save",py_replay_save,cv4shim::kMethVarargs, "replay_save(player, path)" },
        { "replays",    py_replays,    cv4shim::kMethVarargs, "'path messages turn score' of the known ones" },
        { "wall",       py_wall,       cv4shim::kMethVarargs, "wall(x, y): a Great Wall round this city's land" },
        { "signs",      py_signs,      cv4shim::kMethVarargs, "signs([text]): names on the map" },
        { "globe_layers",py_globe_layers,cv4shim::kMethVarargs, "the DLL's layers of the far view" },
        { "globe_option",py_globe_option,cv4shim::kMethVarargs, "globe_option(type, option) -> its name" },
        { "globe_layer",py_globe_layer,cv4shim::kMethVarargs, "globe_layer(type, option) -> plot colours and signs, as lines" },
        { "globe_help", py_globe_help, cv4shim::kMethVarargs, "globe_help(n) -> help text of a sign of the last globe_layer()" },
        { "dirty_bits", py_dirty_bits, cv4shim::kMethVarargs, "InterfaceDirtyBits set since the last call, as a mask" },
        { "dirty",      py_dirty,      cv4shim::kMethVarargs, "show script changes soon" },
        { "effect",     py_effect,     cv4shim::kMethVarargs, "effect(type, x, y): play it at that point" },
        { "sound",      py_sound,      cv4shim::kMethVarargs, "sound(line) for the engine: 'P AS2D_X', 'P AS3D_X x y', 'VOL ...'" },
        { "diplo",      py_diplo,      cv4shim::kMethVarargs, "diplo(verb, a, b, c) -> text: the talk with a leader" },
        { "messages",   py_messages,   cv4shim::kMethVarargs, "take the new messages to the player" },
        { "stat",       py_stat,       cv4shim::kMethVarargs, "stat(what, player, index): the DLL's statistics of a player" },
        { "plot_offset", py_plot_offset, cv4shim::kMethVarargs, "plot_offset(n): slot of the first unit in the plot's unit list" },
        { "turn_log",   py_turn_log,   cv4shim::kMethVarargs, "turn_log(): the event log was asked for (once)" },
        { "done",       py_done,       cv4shim::kMethVarargs, "has the game been told to close" },
        { "hud",        py_hud,        cv4shim::kMethVarargs, "hand the finished HUD to the host" },
        { 0, 0, 0, 0 }
    };
    if (!init || !init("_cv4ui", methods, "live interface state", 0, cv4shim::kPythonApiVersion)) {
        fprintf(stderr, "[ui] could not register _cv4ui\n");
        return false;
    }
    return true;
}

} /* namespace cv4live */
#endif
